// test_pose_head_export.cpp - T2 修复轮：pose_head 标准域导出 + 双输出回读 + 数值对拍
//
// 覆盖（T4 质量轮必修 2：v3 pose 训练产物必须可导出、可被 v3 推理消费）：
//   1) 合成 det+kpt 小图（K=2，非 3；branch_depth=3；in_channels=8/12/16；64x64 输入）：
//      IR → compile → 导出标准 ONNX（无自定义域）→ 自家 parser/前端回读 →
//      pose_head / detect_head 参数与节点同构、ir_hash / plan_hash 同值、
//      两个图输出的完整张量对拍（max_abs == 0）；
//   2) 同一合成图挂 det/kpt 任务声明：导出件 metadata mylib_tasks_json 的
//      tasks[] / head_spec / species_slots / 派生通道与 IR 逐项一致；
//   3) 仓内真实 pose 资产（640 输入）：ONNX → IR+权重 → 导出 → 回读 → 重编译 +
//      前向对拍（两个输出），并核对 pose_head 参数逐项相等；
//   4) 辣椒苗 DSWY 真实数据训练 1 轮 → Artifacts 每轮 _best 快照 + finalize 主产物 /
//      _final 均导出成功，导出件再经 v3 前端回读构造 plan 并前向成功。
//
// 资产缺失：3) 的 pose ONNX 或 4) 的辣椒苗数据集缺失时对应用例打印 SKIP 并继续，
// main 末尾返回 77 由 CTest 记 Skipped（STANDARDS 4.8；MYLIB_REQUIRE_ASSETS 严格模式失败）。
// 非资产用例 1)/2) 恒跑。

#include "debug/test.hpp"
#include "../asset_skip.h"

#include "AI/neural_network/basic/parameter.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/config/yolov8_pose_presets.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/data/dswy_dataset.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/composite_operator.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/exec_plan.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/frontend/frontend.h"
#include "AI/neural_network/v3/frontend/json/frontend_json.h"
#include "AI/neural_network/v3/frontend/onnx/export_ir.h"
#include "AI/neural_network/v3/frontend/onnx/frontend_onnx.h"
#include "AI/neural_network/v3/frontend/weight_bind.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/ir/multitask.h"
#include "AI/neural_network/v3/ir/serialize.h"
#include "AI/neural_network/v3/registry/builtin_rules.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "AI/neural_network/v3/run/interpreter.h"
#include "AI/neural_network/v3/train/artifacts.h"
#include "AI/neural_network/v3/train/trainer.h"
#include "parser/onnx/onnx_parser.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

using namespace AI::neural_network;
namespace v3 = AI::neural_network::v3;
namespace v3c = AI::neural_network::v3::compile;
namespace v3f = AI::neural_network::v3::frontend;
namespace v3r = AI::neural_network::v3::registry;
namespace v3train = AI::neural_network::v3::train;
namespace pnn = parser::onnx;
namespace u8 = std::filesystem;

namespace {

const char* kPoseAssetRel =
    "examples/yolov8_demo/res/models/yolov8n-pose-关键点-框选/"
    "yolov8n-pose-关键点-框选.onnx";

std::string source_path(const std::string& rel) {
    return std::string(SOURCE_DIR) + "/" + rel;
}

std::string utf8_str(const std::filesystem::path& p) {
    const std::u8string s = p.u8string();
    return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}

std::filesystem::path chili_annot_path() {
    return test_assets::fs_path_utf8(source_path(
        reinterpret_cast<const char*>(u8"/examples/model/res/datasets/辣椒苗/annotations/instances.json")));
}

std::filesystem::path chili_images_path() {
    return test_assets::fs_path_utf8(source_path(
        reinterpret_cast<const char*>(u8"/examples/model/res/datasets/辣椒苗/images")));
}

bool chili_available() {
    std::error_code ec;
    return std::filesystem::exists(chili_annot_path(), ec) &&
           std::filesystem::is_directory(chili_images_path(), ec);
}

v3r::Registry make_registry() {
    ::AI::neural_network::ensure_built_in_registered();
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3r::ensure_builtin_onnx_rules(reg);
    return reg;
}

void add_node(v3::Ir& ir, const std::string& name, const std::string& op,
              const std::vector<std::pair<std::string, std::string>>& ins,
              const std::string& out, const v3::Params& params) {
    v3::Node n;
    n.name = name;
    n.op_key = op;
    n.version = 1;
    for (const auto& [port, v] : ins) n.inputs[port] = v;
    n.outputs["output_00"] = out;
    n.params = params;
    ir.nodes.push_back(std::move(n));
    v3::Value v;
    v.name = out;
    v.kind = v3::ValueKind::activation;
    v.dtype = v3::DType::f32;
    v.layout = v3::Layout::nchw;
    v.producer = name;
    ir.values.push_back(std::move(v));
}

v3::Params conv_s_params(std::int64_t ic, std::int64_t oc, std::int64_t k,
                         std::int64_t stride, std::int64_t pad) {
    v3::Params p;
    p["in_channels"] = ic;
    p["out_channels"] = oc;
    p["kernel_size"] = k;
    p["stride"] = stride;
    p["padding"] = pad;
    return p;
}

v3::Params bn_params(std::int64_t c) {
    v3::Params p;
    p["num_features"] = c;
    return p;
}

// 合成 det+kpt 小图：K=2（证明不硬编码 K=3）、branch_depth=3、三尺度 8x8/4x4/2x2；
// 功能图卷积 stride=8/16/32 从 64x64 输入直接生成三尺度特征（形状推导走标准 conv2d）。
v3::Ir make_small_pose_ir() {
    v3::Ir ir;
    ir.name = "small_pose";
    v3::Value in;
    in.name = "input";
    in.kind = v3::ValueKind::input;
    in.dtype = v3::DType::f32;
    in.layout = v3::Layout::nchw;
    ir.values.push_back(in);
    const std::int64_t strides[3] = {8, 16, 32};
    // 三尺度通道必须互异（8/12/16）：执行器按通道数唯一匹配尺度（与真实模型
    // 64/128/256 同口径），全相同会在 PoseHeadOperator 前向被确定性拒绝。
    const std::int64_t scale_ch[3] = {8, 12, 16};
    for (int i = 0; i < 3; ++i) {
        const std::string tag = "f" + std::to_string(i);
        add_node(ir, tag + "c", "conv2d", {{"input_00", "input"}},
                 "v_" + tag + "c", conv_s_params(3, scale_ch[i], 3, strides[i], 1));
        add_node(ir, tag + "b", "batch_norm", {{"input_00", "v_" + tag + "c"}},
                 "v_" + tag + "b", bn_params(scale_ch[i]));
        add_node(ir, tag + "s", "silu", {{"input_00", "v_" + tag + "b"}},
                 "v_" + tag + "s", {});
    }
    v3::Params det;
    det["in_channels_list"] = std::vector<std::int64_t>{8, 12, 16};
    det["num_classes"] = std::int64_t{4};
    det["reg_max"] = std::int64_t{4};
    det["branch_depth"] = std::int64_t{1};
    det["cls_branch_channels"] = std::vector<std::int64_t>{4, 4, 4};
    det["reg_branch_channels"] = std::vector<std::int64_t>{16, 16, 16};
    add_node(ir, "det", "detect_head",
             {{"input_00", "v_f0s"}, {"input_01", "v_f1s"}, {"input_02", "v_f2s"}},
             "v_det", det);
    v3::Params pose;
    pose["kpt_channels"] = std::int64_t{6};
    pose["kpt_shape"] = std::vector<std::int64_t>{2, 3};
    pose["strides"] = std::vector<std::int64_t>{8, 16, 32};
    pose["in_channels_list"] = std::vector<std::int64_t>{8, 12, 16};
    pose["decode_folded"] = true;
    pose["branch_depth"] = std::int64_t{3};
    pose["cbs_channels"] = std::vector<std::int64_t>{4, 4, 6, 4, 4, 6, 4, 4, 6};
    add_node(ir, "pose", "pose_head",
             {{"input_00", "v_f0s"}, {"input_01", "v_f1s"}, {"input_02", "v_f2s"}},
             "v_pose", pose);
    ir.outputs = {"v_det", "v_pose"};
    ir.rebuild_connectivity();
    return ir;
}

// ── 计划权重确定性填充 / 权重包 / BN 收集（与 test_onnx_roundtrip 同口径）─────
void collect_bns(OperatorBase* op, std::vector<operators::BatchNormOperator*>& out) {
    if (!op) return;
    if (auto* bn = dynamic_cast<operators::BatchNormOperator*>(op)) {
        out.push_back(bn);
        return;
    }
    if (auto* comp = dynamic_cast<operators::CompositeOperator*>(op)) {
        for (auto& sub : comp->sub_operators()) collect_bns(sub.get(), out);
    }
}

void fill_plan_weights(v3::ExecPlan& plan, std::uint32_t seed) {
    for (std::size_t i = 0; i < plan.operators.size(); ++i) {
        OperatorBase* op = plan.operators[i].get();
        if (!op) continue;
        auto& params = op->parameters();
        for (std::size_t pi = 0; pi < params.size(); ++pi) {
            Parameter* p = params[pi];
            if (!p) continue;
            Tensor& t = p->value();
            float* d = t.data();
            for (std::size_t k = 0; k < t.size(); ++k) {
                const std::int64_t v = static_cast<std::int64_t>(k) +
                                       13 * static_cast<std::int64_t>(pi) +
                                       7 * static_cast<std::int64_t>(seed + i);
                d[k] = (static_cast<float>(v % 197) - 98.0f) / 400.0f;
            }
            p->touch();
        }
        std::vector<operators::BatchNormOperator*> bns;
        collect_bns(op, bns);
        for (std::size_t bi = 0; bi < bns.size(); ++bi) {
            const std::size_t C = bns[bi]->running_mean().size();
            core::aligned_vector<float> mean(C), var(C);
            for (std::size_t c = 0; c < C; ++c) {
                mean[c] = 0.05f * static_cast<float>((c + 1) % 5) - 0.10f;
                var[c] = 0.45f + 0.10f * static_cast<float>((c + bi + i) % 7);
            }
            (void)bns[bi]->set_running(mean, var);
        }
    }
}

v3f::WeightBundle bundle_of_plan(v3::ExecPlan& plan) {
    v3f::WeightBundle b;
    for (std::size_t i = 0; i < plan.operators.size(); ++i) {
        v3f::NodeWeights nw;
        nw.node = plan.nodes[i].name;
        OperatorBase* op = plan.operators[i].get();
        if (op) {
            for (Parameter* p : op->parameters()) {
                if (!p) continue;
                v3f::WeightTensor t;
                t.shape.assign(p->value().shape().begin(), p->value().shape().end());
                t.values.assign(p->value().values().begin(), p->value().values().end());
                nw.params.push_back(std::move(t));
            }
            std::vector<operators::BatchNormOperator*> bns;
            collect_bns(op, bns);
            for (auto* bn : bns) {
                const std::vector<std::size_t> stat_shape{bn->running_mean().size()};
                v3f::WeightTensor m;
                m.shape = stat_shape;
                m.values.assign(bn->running_mean().begin(), bn->running_mean().end());
                nw.running_mean.push_back(std::move(m));
                v3f::WeightTensor v;
                v.shape = stat_shape;
                v.values.assign(bn->running_var().begin(), bn->running_var().end());
                nw.running_var.push_back(std::move(v));
            }
        }
        b.nodes.push_back(std::move(nw));
    }
    return b;
}

float compare_tensors(const Tensor& a, const Tensor& b, std::size_t& la, std::size_t& lb) {
    la = a.size();
    lb = b.size();
    if (la != lb) return -1.0f;
    float m = 0.0f;
    for (std::size_t i = 0; i < la; ++i) {
        const float d = std::fabs(a.data()[i] - b.data()[i]);
        if (d > m) m = d;
    }
    return m;
}

bool same_tensor(const v3f::WeightTensor& a, const v3f::WeightTensor& b) {
    if (a.shape != b.shape || a.values.size() != b.values.size()) return false;
    if (a.values.empty()) return true;
    return std::memcmp(a.values.data(), b.values.data(),
                       a.values.size() * sizeof(float)) == 0;
}

bool same_bundle(const v3f::WeightBundle& a, const v3f::WeightBundle& b) {
    std::map<std::string, const v3f::NodeWeights*> by_name;
    for (const auto& n : b.nodes) by_name[n.node] = &n;
    if (a.nodes.size() != b.nodes.size()) return false;
    for (const auto& x : a.nodes) {
        auto it = by_name.find(x.node);
        if (it == by_name.end()) return false;
        const v3f::NodeWeights& y = *it->second;
        if (x.params.size() != y.params.size() ||
            x.running_mean.size() != y.running_mean.size() ||
            x.running_var.size() != y.running_var.size()) {
            return false;
        }
        for (std::size_t i = 0; i < x.params.size(); ++i) {
            if (!same_tensor(x.params[i], y.params[i])) return false;
        }
        for (std::size_t i = 0; i < x.running_mean.size(); ++i) {
            if (!same_tensor(x.running_mean[i], y.running_mean[i])) return false;
            if (!same_tensor(x.running_var[i], y.running_var[i])) return false;
        }
    }
    return true;
}

v3::Params* find_params(v3::Ir& ir, const std::string& op_key) {
    for (auto& n : ir.nodes) {
        if (n.op_key == op_key) return &n.params;
    }
    return nullptr;
}

nlohmann::json metadata_json(const pnn::model& m, const char* key) {
    const std::string* s = m.get_metadata(key);
    DEBUG_ASSERT_TRUE(s != nullptr);
    if (!s) return nlohmann::json();
    auto j = nlohmann::json::parse(*s, nullptr, false);
    DEBUG_EXPECT_FALSE(j.is_discarded());
    return j;
}

std::set<std::string> op_types_of(const pnn::model& m) {
    std::set<std::string> ops;
    for (const auto& n : m.graph->node) ops.insert(n->op_type);
    return ops;
}

std::size_t count_op(const pnn::model& m, const char* op) {
    std::size_t n = 0;
    for (const auto& x : m.graph->node) {
        if (x->op_type == op) ++n;
    }
    return n;
}

struct TaskPair {
    v3::HeadSpec det;
    v3::HeadSpec kpt;
};

TaskPair make_tasks(const v3::Ir& canonical) {
    const v3::Node* det_node = nullptr;
    const v3::Node* pose_node = nullptr;
    for (const auto& n : canonical.nodes) {
        if (n.op_key == "detect_head") det_node = &n;
        if (n.op_key == "pose_head") pose_node = &n;
    }
    DEBUG_ASSERT_TRUE(det_node != nullptr && pose_node != nullptr);
    TaskPair p;
    p.det.kind = "det";
    p.det.branch_node = det_node ? det_node->name : std::string();
    p.det.num_classes = 4;
    p.det.reg_max = 4;
    p.det.branch_depth = 1;
    p.det.strides = {8, 16, 32};
    if (det_node) p.det.outputs = {det_node->outputs.at("output_00")};
    for (int c = 0; c < 4; ++c) {
        v3::SpeciesKpt sp;
        sp.name = "cls_" + std::to_string(c);
        sp.keypoints = 0;
        sp.crop = true;
        p.det.species.push_back(sp);
        p.det.class_species.push_back(c);
    }
    p.kpt.kind = "kpt";
    p.kpt.branch_node = pose_node ? pose_node->name : std::string();
    p.kpt.num_classes = 4;
    p.kpt.reg_max = 4;
    p.kpt.branch_depth = 3;
    p.kpt.strides = {8, 16, 32};
    if (pose_node) p.kpt.outputs = {pose_node->outputs.at("output_00")};
    {
        v3::SpeciesKpt sp;
        sp.name = "asparagus";
        sp.keypoints = 0;
        sp.crop = true;
        sp.slot = -1;
        p.kpt.species.push_back(sp);
        sp = v3::SpeciesKpt{};
        sp.name = "pepper";
        sp.keypoints = 0;
        sp.crop = true;
        sp.slot = -1;
        p.kpt.species.push_back(sp);
        sp = v3::SpeciesKpt{};
        sp.name = "weed_a";
        sp.keypoints = 1;
        sp.crop = false;
        sp.slot = 0;
        p.kpt.species.push_back(sp);
        sp = v3::SpeciesKpt{};
        sp.name = "weed_b";
        sp.keypoints = 1;
        sp.crop = false;
        sp.slot = 1;
        p.kpt.species.push_back(sp);
    }
    p.kpt.class_species = {0, 1, 2, 3};
    return p;
}

}  // namespace

// ── 1) 合成 det+kpt 双输出：标准域导出 + 回读同构 + 两输出对拍 ────────────────
DEBUG_TEST(pose_head_export, synthetic_pose_two_output_roundtrip) {
    const v3r::Registry reg = make_registry();
    v3::Ir canonical = make_small_pose_ir();
    auto cm = v3f::canonicalize_ir(canonical);
    DEBUG_ASSERT_TRUE(cm.ok());
    const std::string hash_a = v3::ir_hash(canonical);

    auto plan1_r = v3c::compile(canonical, reg, {});
    if (!plan1_r.ok()) std::cout << "[pose-rt] compile-fail: " << plan1_r.message() << std::endl;
    DEBUG_ASSERT_TRUE(plan1_r.ok());
    if (!plan1_r.ok()) return;
    v3::ExecPlan plan1 = std::move(plan1_r).value();
    fill_plan_weights(plan1, 123);

    Tensor input({1, 3, 64, 64});
    for (std::size_t i = 0; i < input.size(); ++i) {
        input.values()[i] = 0.03f * static_cast<float>(i % 17) - 0.25f;
    }
    v3::run::Interpreter interp1(plan1);
    auto out1 = interp1.forward({input});
    if (!out1.ok()) std::cout << "[pose-rt] forward1-fail: " << out1.message() << std::endl;
    DEBUG_ASSERT_TRUE(out1.ok());
    if (!out1.ok()) return;
    DEBUG_EXPECT_EQ(out1.value().size(), static_cast<std::size_t>(2));
    std::cout << "[pose-rt] out0 len=" << out1.value()[0].size()
              << " out1 len=" << out1.value()[1].size() << std::endl;

    const v3f::WeightBundle bundle = bundle_of_plan(plan1);
    v3f::OnnxExportOptions opts;
    opts.input_dims = {1, 3, 64, 64};
    opts.rule_set_version = reg.rule_set_version();
    opts.bitmap_version = plan1.bitmap_version;
    opts.bitmap_hash = plan1.bitmap_version;
    v3f::OnnxExportReport rep;
    const std::filesystem::path tmp =
        std::filesystem::temp_directory_path() / "mylib_pose_head_export_rt.onnx";
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    auto ex = v3f::export_ir_to_onnx(canonical, bundle, tmp, opts, &rep);
    if (!ex.ok()) std::cout << "[pose-rt] export-fail: " << ex.message() << std::endl;
    DEBUG_ASSERT_TRUE(ex.ok());
    if (!ex.ok()) return;
    std::cout << "[pose-rt] export nodes=" << rep.nodes << " custom=" << rep.custom_nodes
              << " init=" << rep.initializers << " elems=" << rep.elements
              << " outputs=" << rep.outputs << std::endl;
    DEBUG_EXPECT_EQ(rep.custom_nodes, static_cast<std::size_t>(0));
    DEBUG_EXPECT_EQ(rep.outputs, static_cast<std::size_t>(2));
    DEBUG_EXPECT_STREQ(rep.ir_hash.c_str(), hash_a.c_str());
    if (hash_a != v3::ir_hash(canonical)) {
        std::cout << "[pose-rt] hash mismatch after export" << std::endl;
    }

    auto parsed = pnn::parse_from_file(utf8_str(tmp));
    if (!parsed.ok()) std::cout << "[pose-rt] parse-fail: " << parsed.error_string() << std::endl;
    DEBUG_ASSERT_TRUE(parsed.ok());
    if (!parsed.ok()) return;
    const pnn::model& m = parsed.value();
    for (const auto& n : m.graph->node) {
        DEBUG_EXPECT_TRUE(n->domain.empty());
    }
    const std::set<std::string> ops = op_types_of(m);
    for (const char* want : {"Conv", "BatchNormalization", "Sigmoid", "Mul", "Reshape",
                             "Concat", "Slice", "Add"}) {
        DEBUG_EXPECT_TRUE(ops.count(want) != 0);
    }
    // pose_head 解码段恰好两个 Slice（xy [0:2] 与 vis [2:3]）与一个 Add（anchor 网格）
    DEBUG_EXPECT_EQ(count_op(m, "Slice"), static_cast<std::size_t>(2));
    DEBUG_EXPECT_EQ(count_op(m, "Add"), static_cast<std::size_t>(1));
    DEBUG_EXPECT_EQ(m.graph->output.size(), static_cast<std::size_t>(2));
    {
        const auto* h = m.get_metadata("mylib_ir_hash");
        const auto* proto = m.get_metadata("mylib_annotation_protocol");
        DEBUG_ASSERT_TRUE(h != nullptr && proto != nullptr);
        if (h) DEBUG_EXPECT_STREQ(h->c_str(), hash_a.c_str());
        if (proto) DEBUG_EXPECT_STREQ(proto->c_str(), "v3-single-onnx-1");
        const auto tasks = metadata_json(m, "mylib_tasks_json");
        DEBUG_EXPECT_TRUE(tasks.is_array());
        if (tasks.is_array()) DEBUG_EXPECT_EQ(tasks.size(), static_cast<std::size_t>(0));
    }
    {
        // 输出 dims：det [1, 4+nc=8, 84]，kpt [1, 3K=6, 84]（64 输入：8^2+4^2+2^2 = 84）
        DEBUG_ASSERT_TRUE(m.graph->output.size() == 2);
        auto dims_of = [](const pnn::value_info& o) {
            std::vector<std::int64_t> d;
            if (o.type && o.type->tensor) {
                for (const auto& x : o.type->tensor->shape.dim) {
                    d.push_back(x.dim_value_set ? x.dim_value : -1);
                }
            }
            return d;
        };
        const std::vector<std::int64_t> want_det = {1, 8, 84};
        const std::vector<std::int64_t> want_kpt = {1, 6, 84};
        DEBUG_EXPECT_TRUE(dims_of(m.graph->output[0]) == want_det);
        DEBUG_EXPECT_TRUE(dims_of(m.graph->output[1]) == want_kpt);
    }

    // 回读：导出件重新 lower 成 IR
    v3f::FrontendDiagnostics diag;
    auto fr = v3f::lower_onnx_model(m, &reg, &diag);
    if (!fr.ok()) {
        std::cout << "[pose-rt] reimport-fail: " << fr.message() << " diag=" << diag.detail
                  << std::endl;
    }
    DEBUG_ASSERT_TRUE(fr.ok());
    if (!fr.ok()) return;
    const v3::Ir& ir2 = fr.value().ir;
    const std::string hash_b = v3::ir_hash(ir2);
    std::cout << "[pose-rt] reimport nodes=" << ir2.nodes.size()
              << " outputs=" << ir2.outputs.size() << " hash_eq=" << (hash_a == hash_b ? 1 : 0)
              << std::endl;
    DEBUG_EXPECT_STREQ(hash_b.c_str(), hash_a.c_str());
    DEBUG_EXPECT_EQ(ir2.nodes.size(), canonical.nodes.size());
    DEBUG_EXPECT_EQ(ir2.outputs.size(), canonical.outputs.size());
    for (std::size_t i = 0; i < std::min(ir2.outputs.size(), canonical.outputs.size()); ++i) {
        DEBUG_EXPECT_STREQ(ir2.outputs[i].c_str(), canonical.outputs[i].c_str());
    }
    {
        const v3::Params* p1 = find_params(canonical, "pose_head");
        DEBUG_ASSERT_TRUE(p1 != nullptr);
        auto ir2_copy = ir2;
        const v3::Params* p2 = find_params(ir2_copy, "pose_head");
        DEBUG_ASSERT_TRUE(p2 != nullptr);
        if (p1 && p2) DEBUG_EXPECT_TRUE(*p1 == *p2);
        std::cout << "[pose-rt] pose params kpt_channels="
                  << (p2 ? std::to_string(std::get<std::int64_t>(p2->at("kpt_channels"))) : "?")
                  << " hash_a=" << hash_a << " hash_b=" << hash_b << std::endl;
    }
    const bool weights_eq = same_bundle(fr.value().weights, bundle);
    DEBUG_EXPECT_TRUE(weights_eq);
    std::cout << "[pose-rt] weights_bitwise_equal=" << (weights_eq ? 1 : 0) << std::endl;

    // 重编译 + 权重绑定 + 前向对拍（两个输出全张量）
    auto plan2_r = v3c::compile(ir2, reg, {});
    if (!plan2_r.ok()) std::cout << "[pose-rt] compile2-fail: " << plan2_r.message() << std::endl;
    DEBUG_ASSERT_TRUE(plan2_r.ok());
    if (!plan2_r.ok()) return;
    v3::ExecPlan plan2 = std::move(plan2_r).value();
    DEBUG_EXPECT_STREQ(plan2.plan_hash().c_str(), plan1.plan_hash().c_str());
    auto bind2 = v3f::bind_frontend_weights(plan2, fr.value().weights);
    if (!bind2.ok()) std::cout << "[pose-rt] bind2-fail: " << bind2.message() << std::endl;
    DEBUG_ASSERT_TRUE(bind2.ok());
    if (!bind2.ok()) return;
    v3::run::Interpreter interp2(plan2);
    auto out2 = interp2.forward({input});
    if (!out2.ok()) std::cout << "[pose-rt] forward2-fail: " << out2.message() << std::endl;
    DEBUG_ASSERT_TRUE(out2.ok());
    if (!out2.ok()) return;
    DEBUG_EXPECT_EQ(out2.value().size(), out1.value().size());
    for (std::size_t i = 0; i < std::min(out1.value().size(), out2.value().size()); ++i) {
        std::size_t la = 0, lb = 0;
        const float m_abs = compare_tensors(out1.value()[i], out2.value()[i], la, lb);
        std::cout << "[pose-rt] out[" << i << "] len1=" << la << " len2=" << lb
                  << " max_abs=" << m_abs << std::endl;
        DEBUG_EXPECT_EQ(la, lb);
        DEBUG_EXPECT_TRUE(m_abs == 0.0f);
    }
    std::filesystem::remove(tmp, ec);
}

// ── 2) 任务声明 / species_slots / head spec 进 metadata 且与 IR 一致 ───────────
DEBUG_TEST(pose_head_export, metadata_tasks_and_species_slots) {
    const v3r::Registry reg = make_registry();
    v3::Ir canonical = make_small_pose_ir();
    auto cm = v3f::canonicalize_ir(canonical);
    DEBUG_ASSERT_TRUE(cm.ok());

    auto plan_r = v3c::compile(canonical, reg, {});
    DEBUG_ASSERT_TRUE(plan_r.ok());
    if (!plan_r.ok()) return;
    v3::ExecPlan plan = std::move(plan_r).value();
    fill_plan_weights(plan, 456);
    const v3f::WeightBundle bundle = bundle_of_plan(plan);

    const TaskPair pair = make_tasks(canonical);
    auto dp = v3::head_spec_to_params(pair.det);
    auto kp = v3::head_spec_to_params(pair.kpt);
    DEBUG_ASSERT_TRUE(dp.ok() && kp.ok());
    if (!dp.ok() || !kp.ok()) return;
    v3::Task dt;
    dt.name = "det";
    dt.kind = "det";
    dt.outputs = pair.det.outputs;
    dt.head_spec = std::move(dp).value();
    dt.post_processor = "v3.pp.nms";
    dt.loss = "det";
    v3::Task kt;
    kt.name = "kpt";
    kt.kind = "kpt";
    kt.outputs = pair.kpt.outputs;
    kt.head_spec = std::move(kp).value();
    kt.post_processor = "v3.pp.allowed_offset";
    kt.loss = "kpt";
    canonical.tasks = {dt, kt};

    // 任务名/输出/槽位在 IR 中的权威值
    const std::string want_slot_key = "species_slots";
    bool ir_has_slots = false;
    for (const auto& [k, v] : canonical.tasks[1].head_spec) {
        if (k == want_slot_key) {
            if (const auto* l = std::get_if<std::vector<std::int64_t>>(&v)) {
                ir_has_slots =
                    (l->size() == 4 && (*l)[2] == 0 && (*l)[3] == 1 && (*l)[0] == -1);
            }
        }
    }
    DEBUG_EXPECT_TRUE(ir_has_slots);

    v3f::OnnxExportOptions opts;
    opts.input_dims = {1, 3, 64, 64};
    opts.rule_set_version = reg.rule_set_version();
    opts.bitmap_version = plan.bitmap_version;
    opts.bitmap_hash = plan.bitmap_version;
    v3f::OnnxExportReport rep;
    const std::filesystem::path tmp =
        std::filesystem::temp_directory_path() / "mylib_pose_head_export_meta.onnx";
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    auto ex = v3f::export_ir_to_onnx(canonical, bundle, tmp, opts, &rep);
    if (!ex.ok()) std::cout << "[pose-meta] export-fail: " << ex.message() << std::endl;
    DEBUG_ASSERT_TRUE(ex.ok());
    if (!ex.ok()) return;
    DEBUG_EXPECT_STREQ(rep.ir_hash.c_str(), v3::ir_hash(canonical).c_str());

    auto parsed = pnn::parse_from_file(utf8_str(tmp));
    DEBUG_ASSERT_TRUE(parsed.ok());
    if (!parsed.ok()) return;
    const pnn::model& m = parsed.value();
    const auto tasks = metadata_json(m, "mylib_tasks_json");
    DEBUG_ASSERT_TRUE(tasks.is_array());
    if (!tasks.is_array() || tasks.size() != 2) return;
    DEBUG_EXPECT_EQ(tasks.size(), static_cast<std::size_t>(2));
    {
        const auto& d = tasks[0];
        DEBUG_EXPECT_STREQ(d["name"].get<std::string>().c_str(), "det");
        DEBUG_EXPECT_STREQ(d["kind"].get<std::string>().c_str(), "det");
        DEBUG_EXPECT_EQ(d["outputs"].size(), static_cast<std::size_t>(1));
        if (d["outputs"].size() == 1) {
            DEBUG_EXPECT_STREQ(d["outputs"][0].get<std::string>().c_str(),
                               canonical.tasks[0].outputs[0].c_str());
        }
        DEBUG_EXPECT_STREQ(d["post_processor"].get<std::string>().c_str(), "v3.pp.nms");
        DEBUG_EXPECT_STREQ(d["loss"].get<std::string>().c_str(), "det");
        const std::string want_det_bn =
            std::get<std::string>(canonical.tasks[0].head_spec.at("branch_node"));
        DEBUG_EXPECT_STREQ(d["head_spec"]["params"]["branch_node"].get<std::string>().c_str(),
                           want_det_bn.c_str());
    }
    {
        const auto& k = tasks[1];
        DEBUG_EXPECT_STREQ(k["name"].get<std::string>().c_str(), "kpt");
        DEBUG_EXPECT_STREQ(k["kind"].get<std::string>().c_str(), "kpt");
        DEBUG_EXPECT_STREQ(k["post_processor"].get<std::string>().c_str(),
                           "v3.pp.allowed_offset");
        DEBUG_EXPECT_STREQ(k["outputs"][0].get<std::string>().c_str(),
                           canonical.tasks[1].outputs[0].c_str());
        const auto& spec = k["head_spec"];
        const std::string want_pose_bn =
            std::get<std::string>(canonical.tasks[1].head_spec.at("branch_node"));
        DEBUG_EXPECT_STREQ(spec["params"]["branch_node"].get<std::string>().c_str(),
                           want_pose_bn.c_str());
        const auto& slots = spec["params"]["species_slots"];
        DEBUG_ASSERT_TRUE(slots.is_array());
        if (slots.is_array()) {
            DEBUG_EXPECT_EQ(slots.size(), static_cast<std::size_t>(4));
            if (slots.size() == 4) {
                DEBUG_EXPECT_EQ(slots[0].get<std::int64_t>(), std::int64_t{-1});
                DEBUG_EXPECT_EQ(slots[1].get<std::int64_t>(), std::int64_t{-1});
                DEBUG_EXPECT_EQ(slots[2].get<std::int64_t>(), std::int64_t{0});
                DEBUG_EXPECT_EQ(slots[3].get<std::int64_t>(), std::int64_t{1});
            }
        }
        // 派生口径：显式 slot 物种每 slot 1 点 ⇒ kpt_shape=[max_k,3]=[1,3]；
        // kpt_channels=6（slot 0/1 各 3 通道），class 2/3 分别占 slot 0/1。
        DEBUG_ASSERT_TRUE(spec.contains("derived"));
        DEBUG_EXPECT_TRUE(spec["derived"].get<bool>());
        if (spec.contains("kpt_shape")) {
            DEBUG_EXPECT_EQ(spec["kpt_shape"].size(), static_cast<std::size_t>(2));
            if (spec["kpt_shape"].size() == 2) {
                DEBUG_EXPECT_EQ(spec["kpt_shape"][0].get<std::int64_t>(), std::int64_t{1});
                DEBUG_EXPECT_EQ(spec["kpt_shape"][1].get<std::int64_t>(), std::int64_t{3});
            }
        }
        if (spec.contains("kpt_channels")) {
            DEBUG_EXPECT_EQ(spec["kpt_channels"].get<std::int64_t>(), std::int64_t{6});
        }
        if (spec.contains("class_kpt_offset") && spec["class_kpt_offset"].size() == 4) {
            DEBUG_EXPECT_EQ(spec["class_kpt_offset"][2].get<std::int64_t>(), std::int64_t{0});
            DEBUG_EXPECT_EQ(spec["class_kpt_offset"][3].get<std::int64_t>(), std::int64_t{3});
        }
        if (spec.contains("class_kpt_channels") && spec["class_kpt_channels"].size() == 4) {
            DEBUG_EXPECT_EQ(spec["class_kpt_channels"][2].get<std::int64_t>(), std::int64_t{3});
            DEBUG_EXPECT_EQ(spec["class_kpt_channels"][3].get<std::int64_t>(), std::int64_t{3});
        }
        // 原样参数逐键进 params（不丢字段）
        DEBUG_EXPECT_EQ(spec["params"]["species_keypoints"].size(),
                        static_cast<std::size_t>(4));
        if (spec["params"]["species_keypoints"].size() == 4) {
            DEBUG_EXPECT_EQ(spec["params"]["species_keypoints"][2].get<std::int64_t>(),
                            std::int64_t{1});
        }
        if (spec["params"]["class_species"].size() == 4) {
            DEBUG_EXPECT_EQ(spec["params"]["class_species"][3].get<std::int64_t>(),
                            std::int64_t{3});
        }
        DEBUG_EXPECT_FALSE(spec["params"]["task_outputs"].get<std::string>().empty());
    }
    std::cout << "[pose-meta] tasks=2 slots=[-1,-1,0,1] kpt_channels=6 kpt_shape=[1,3]"
              << std::endl;
    std::filesystem::remove(tmp, ec);
}

// ── 3) 真实 pose 资产：ONNX→IR+权重→导出→回读→前向对拍 ───────────────────────
DEBUG_TEST(pose_head_export, real_pose_asset_export_and_reimport) {
    const std::string asset = source_path(kPoseAssetRel);
    if (!test_assets::exists(asset)) {
        std::cout << "[SKIP] 真实 pose 资产缺失，用例未执行" << std::endl;
        return;
    }
    const v3r::Registry reg = make_registry();
    v3f::FrontendDiagnostics diag;
    auto fr = v3f::lower_onnx_file(test_assets::fs_path_utf8(asset), &reg, &diag);
    if (!fr.ok()) std::cout << "[pose-asset] lower-fail: " << fr.message() << std::endl;
    DEBUG_ASSERT_TRUE(fr.ok());
    if (!fr.ok()) return;
    const v3::Ir& ir = fr.value().ir;
    const v3f::WeightBundle& weights = fr.value().weights;
    std::cout << "[pose-asset] ir nodes=" << ir.nodes.size()
              << " outputs=" << ir.outputs.size() << std::endl;
    DEBUG_EXPECT_EQ(ir.outputs.size(), static_cast<std::size_t>(2));

    auto plan1_r = v3c::compile(ir, reg, {});
    if (!plan1_r.ok()) std::cout << "[pose-asset] compile-fail: " << plan1_r.message() << std::endl;
    DEBUG_ASSERT_TRUE(plan1_r.ok());
    if (!plan1_r.ok()) return;
    v3::ExecPlan plan1 = std::move(plan1_r).value();
    auto bind1 = v3f::bind_frontend_weights(plan1, weights);
    DEBUG_ASSERT_TRUE(bind1.ok());

    v3f::OnnxExportOptions opts;
    opts.input_dims = {1, 3, 640, 640};
    opts.rule_set_version = reg.rule_set_version();
    opts.bitmap_version = plan1.bitmap_version;
    opts.bitmap_hash = plan1.bitmap_version;
    v3f::OnnxExportReport rep;
    const std::filesystem::path tmp =
        std::filesystem::temp_directory_path() / "mylib_pose_asset_export.onnx";
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    auto ex = v3f::export_ir_to_onnx(ir, weights, tmp, opts, &rep);
    if (!ex.ok()) std::cout << "[pose-asset] export-fail: " << ex.message() << std::endl;
    DEBUG_ASSERT_TRUE(ex.ok());
    if (!ex.ok()) return;
    std::cout << "[pose-asset] export nodes=" << rep.nodes << " custom=" << rep.custom_nodes
              << " init=" << rep.initializers << " elems=" << rep.elements
              << " outputs=" << rep.outputs << std::endl;
    DEBUG_EXPECT_EQ(rep.custom_nodes, static_cast<std::size_t>(0));
    DEBUG_EXPECT_EQ(rep.outputs, ir.outputs.size());
    DEBUG_EXPECT_STREQ(rep.ir_hash.c_str(), v3::ir_hash(ir).c_str());

    auto parsed = pnn::parse_from_file(utf8_str(tmp));
    DEBUG_ASSERT_TRUE(parsed.ok());
    if (!parsed.ok()) return;
    const std::set<std::string> ops = op_types_of(parsed.value());
    for (const char* want : {"Conv", "BatchNormalization", "Sigmoid", "Mul", "Reshape",
                             "Concat", "Slice", "Add", "Transpose", "Softmax"}) {
        if (ops.count(want) == 0) std::cout << "[pose-asset] missing op: " << want << std::endl;
        DEBUG_EXPECT_TRUE(ops.count(want) != 0);
    }
    for (const auto& n : parsed.value().graph->node) {
        DEBUG_EXPECT_TRUE(n->domain.empty());
    }
    DEBUG_EXPECT_EQ(parsed.value().graph->output.size(), static_cast<std::size_t>(2));

    v3f::FrontendDiagnostics diag2;
    auto fr2 = v3f::lower_onnx_file(tmp, &reg, &diag2);
    if (!fr2.ok()) {
        std::cout << "[pose-asset] reimport-fail: " << fr2.message() << " diag=" << diag2.detail
                  << std::endl;
    }
    DEBUG_ASSERT_TRUE(fr2.ok());
    if (!fr2.ok()) return;
    const v3::Ir& ir2 = fr2.value().ir;
    std::cout << "[pose-asset] reimport nodes=" << ir2.nodes.size()
              << " outputs=" << ir2.outputs.size() << std::endl;
    DEBUG_EXPECT_EQ(ir2.nodes.size(), ir.nodes.size());
    DEBUG_EXPECT_EQ(ir2.outputs.size(), ir.outputs.size());
    DEBUG_EXPECT_STREQ(v3::ir_hash(ir2).c_str(), v3::ir_hash(ir).c_str());
    {
        const v3::Params* p1 = find_params(const_cast<v3::Ir&>(ir), "pose_head");
        v3::Ir ir2_mut = ir2;
        const v3::Params* p2 = find_params(ir2_mut, "pose_head");
        DEBUG_ASSERT_TRUE(p1 != nullptr && p2 != nullptr);
        if (p1 && p2) DEBUG_EXPECT_TRUE(*p1 == *p2);
        const bool weights_eq = same_bundle(fr2.value().weights, weights);
        DEBUG_EXPECT_TRUE(weights_eq);
        std::cout << "[pose-asset] weights_bitwise_equal=" << (weights_eq ? 1 : 0) << std::endl;
    }

    // 数值对拍：原 plan 与 重导入 plan 在同一确定性 640 输入上的两个输出
    auto plan2_r = v3c::compile(ir2, reg, {});
    DEBUG_ASSERT_TRUE(plan2_r.ok());
    if (!plan2_r.ok()) return;
    v3::ExecPlan plan2 = std::move(plan2_r).value();
    auto bind2 = v3f::bind_frontend_weights(plan2, fr2.value().weights);
    DEBUG_ASSERT_TRUE(bind2.ok());
    Tensor input({1, 3, 640, 640});
    for (std::size_t i = 0; i < input.size(); ++i) {
        input.values()[i] = 0.01f * static_cast<float>(i % 13) - 0.06f;
    }
    v3::run::Interpreter interp1(plan1);
    auto out1 = interp1.forward({input});
    if (!out1.ok()) std::cout << "[pose-asset] forward1-fail: " << out1.message() << std::endl;
    DEBUG_ASSERT_TRUE(out1.ok());
    if (!out1.ok()) return;
    v3::run::Interpreter interp2(plan2);
    auto out2 = interp2.forward({input});
    if (!out2.ok()) std::cout << "[pose-asset] forward2-fail: " << out2.message() << std::endl;
    DEBUG_ASSERT_TRUE(out2.ok());
    if (!out2.ok()) return;
    DEBUG_EXPECT_EQ(out1.value().size(), static_cast<std::size_t>(2));
    DEBUG_EXPECT_EQ(out2.value().size(), static_cast<std::size_t>(2));
    for (std::size_t i = 0; i < std::min(out1.value().size(), out2.value().size()); ++i) {
        std::size_t la = 0, lb = 0;
        const float m_abs = compare_tensors(out1.value()[i], out2.value()[i], la, lb);
        std::cout << "[pose-asset] out[" << i << "] len1=" << la << " len2=" << lb
                  << " max_abs=" << m_abs << std::endl;
        DEBUG_EXPECT_EQ(la, lb);
        DEBUG_EXPECT_TRUE(m_abs == 0.0f);
    }
    std::filesystem::remove(tmp, ec);
}

// ── 4) 训练 1 轮 → _best 快照 + 主产物 + _final 导出成功，导出件可回读前向 ─────
DEBUG_TEST(pose_head_export, training_one_epoch_snapshot_export) {
    if (!chili_available()) {
        std::cout << "[SKIP] 辣椒苗 DSWY 数据集缺失，用例未执行" << std::endl;
        return;
    }
    auto cfg = ConfigParser::parse_json(yolov8::presets::YOLOV8N_POSE_KEYPOINT_JSON);
    DEBUG_ASSERT_TRUE(cfg.ok());
    if (!cfg.ok()) return;
    NetworkConfig net = std::move(cfg).value();
    net.operator_fusion = false;
    net.dataset.img_size = 64;
    auto ds_r = data::DswyDataset::load_file(chili_annot_path(), chili_images_path(), 64, 32);
    if (!ds_r.ok()) std::cout << "[pose-train] dataset-fail: " << ds_r.message() << std::endl;
    DEBUG_ASSERT_TRUE(ds_r.ok());
    if (!ds_r.ok()) return;
    data::DswyDataset dataset = std::move(ds_r).value();

    v3train::TrainOptions to;
    to.epochs = 1;
    to.batch_size = 2;
    to.optimizer = "sgd";
    to.momentum = 0.0f;
    to.weight_decay = 0.0f;
    to.lr = 0.0005f;
    to.lr_scheduler_type = "none";
    to.evaluate_val = false;
    to.log = false;
    to.device = compute::compute_device::CPU;
    v3train::TrainerOptions opts;
    opts.train = to;
    opts.img_size = 64;
    opts.train_split = "train";
    opts.shuffle = false;
    opts.max_train_samples = 2;
    auto tr_r = v3train::Trainer::create(net, dataset, opts.train, opts);
    if (!tr_r.ok()) std::cout << "[pose-train] trainer-fail: " << tr_r.message() << std::endl;
    DEBUG_ASSERT_TRUE(tr_r.ok());
    if (!tr_r.ok()) return;
    std::unique_ptr<v3train::Trainer> trainer = std::move(tr_r).value();

    v3train::ArtifactsOptions aopts;
    const std::filesystem::path out_dir =
        std::filesystem::temp_directory_path() / "mylib_pose_export_e2e_dir";
    std::error_code ec;
    std::filesystem::remove_all(out_dir, ec);
    std::filesystem::create_directories(out_dir, ec);
    aopts.out_dir = utf8_str(out_dir);
    aopts.model_name = "pose_e2e";
    aopts.write_validation = false;
    aopts.write_visualization = false;
    aopts.val_interval = 0;
    v3f::OnnxExportOptions eopts;
    eopts.input_dims = {1, 3, 64, 64};
    eopts.rule_set_version = make_registry().rule_set_version();
    if (const v3train::TrainPlan* tp = trainer->plan()) {
        eopts.bitmap_version = tp->plan.bitmap_version;
        eopts.bitmap_hash = tp->plan.bitmap_version;
    }
    DEBUG_EXPECT_FALSE(eopts.bitmap_version.empty());
    v3train::Artifacts artifacts(aopts, eopts);
    auto ep = trainer->train_epoch(0);
    if (!ep.ok()) std::cout << "[pose-train] epoch-fail: " << ep.message() << std::endl;
    DEBUG_ASSERT_TRUE(ep.ok());
    if (!ep.ok()) return;
    artifacts.on_epoch(*trainer, ep.value());
    const std::filesystem::path best_p = out_dir / "pose_e2e_best.onnx";
    const std::filesystem::path main_p = out_dir / "pose_e2e.onnx";
    const std::filesystem::path final_p = out_dir / "pose_e2e_final.onnx";
    const bool best_exists = std::filesystem::exists(best_p, ec);
    std::cout << "[pose-train] best_snapshot_exists=" << (best_exists ? 1 : 0)
              << " (path=" << utf8_str(best_p) << ")" << std::endl;
    DEBUG_EXPECT_TRUE(best_exists);
    v3f::OnnxExportReport rep;
    auto fin = artifacts.finalize(*trainer, &rep);
    if (!fin.ok()) std::cout << "[pose-train] finalize-fail: " << fin.message() << std::endl;
    DEBUG_ASSERT_TRUE(fin.ok());
    if (!fin.ok()) return;
    std::cout << "[pose-train] export nodes=" << rep.nodes << " custom=" << rep.custom_nodes
              << " outputs=" << rep.outputs << std::endl;
    DEBUG_EXPECT_EQ(rep.outputs, static_cast<std::size_t>(2));
    DEBUG_EXPECT_EQ(rep.custom_nodes, static_cast<std::size_t>(0));
    DEBUG_EXPECT_TRUE(std::filesystem::exists(main_p, ec));
    DEBUG_EXPECT_TRUE(std::filesystem::exists(final_p, ec));

    auto parsed = pnn::parse_from_file(utf8_str(main_p));
    if (!parsed.ok()) std::cout << "[pose-train] parse-fail: " << parsed.error_string() << std::endl;
    DEBUG_ASSERT_TRUE(parsed.ok());
    if (!parsed.ok()) return;
    const pnn::model& m = parsed.value();
    DEBUG_EXPECT_EQ(m.graph->output.size(), static_cast<std::size_t>(2));
    const auto tasks = metadata_json(m, "mylib_tasks_json");
    DEBUG_ASSERT_TRUE(tasks.is_array());
    if (tasks.is_array()) {
        DEBUG_EXPECT_EQ(tasks.size(), static_cast<std::size_t>(2));
        const bool has_kpt = tasks.size() == 2 && tasks[1].contains("head_spec");
        DEBUG_EXPECT_TRUE(has_kpt);
        if (has_kpt) {
            const auto& kspec = tasks[1]["head_spec"];
            const bool slots = kspec["params"].contains("species_slots");
            DEBUG_EXPECT_TRUE(slots);
            if (slots) {
                std::cout << "[pose-train] metadata species_slots="
                          << kspec["params"]["species_slots"].dump()
                          << " kpt_channels=" << kspec["kpt_channels"].dump() << std::endl;
            }
            DEBUG_EXPECT_EQ(kspec["kpt_channels"].get<std::int64_t>(), std::int64_t{9});
        }
    }

    // 导出件回读：const/pose 参数一致、可编译并前向
    const v3r::Registry reg = make_registry();
    v3f::FrontendDiagnostics diag;
    auto fr = v3f::lower_onnx_file(main_p, &reg, &diag);
    if (!fr.ok()) {
        std::cout << "[pose-train] reimport-fail: " << fr.message() << " diag=" << diag.detail
                  << std::endl;
    }
    DEBUG_ASSERT_TRUE(fr.ok());
    if (!fr.ok()) return;
    const v3::Node* pose_node = nullptr;
    for (const auto& n : fr.value().ir.nodes) {
        if (n.op_key == "pose_head") pose_node = &n;
    }
    DEBUG_ASSERT_TRUE(pose_node != nullptr);
    if (pose_node) {
        const auto& p = pose_node->params;
        DEBUG_EXPECT_EQ(std::get<std::int64_t>(p.at("kpt_channels")), std::int64_t{9});
        DEBUG_EXPECT_EQ(std::get<std::int64_t>(p.at("branch_depth")), std::int64_t{3});
        DEBUG_EXPECT_TRUE(std::get<bool>(p.at("decode_folded")));
        const auto& ks = std::get<std::vector<std::int64_t>>(p.at("kpt_shape"));
        DEBUG_EXPECT_EQ(ks.size(), static_cast<std::size_t>(2));
        if (ks.size() == 2) {
            DEBUG_EXPECT_EQ(ks[0], std::int64_t{3});
            DEBUG_EXPECT_EQ(ks[1], std::int64_t{3});
        }
        const auto& st = std::get<std::vector<std::int64_t>>(p.at("strides"));
        DEBUG_EXPECT_TRUE(st == (std::vector<std::int64_t>{8, 16, 32}));
        const auto& cbs = std::get<std::vector<std::int64_t>>(p.at("cbs_channels"));
        DEBUG_EXPECT_EQ(cbs.size(), static_cast<std::size_t>(9));
    }
    auto plan_r = v3c::compile(fr.value().ir, reg, {});
    if (!plan_r.ok()) std::cout << "[pose-train] compile-fail: " << plan_r.message() << std::endl;
    DEBUG_ASSERT_TRUE(plan_r.ok());
    if (!plan_r.ok()) return;
    v3::ExecPlan plan = std::move(plan_r).value();
    auto bind = v3f::bind_frontend_weights(plan, fr.value().weights);
    if (!bind.ok()) std::cout << "[pose-train] bind-fail: " << bind.message() << std::endl;
    DEBUG_ASSERT_TRUE(bind.ok());
    if (!bind.ok()) return;
    Tensor input({1, 3, 64, 64});
    for (std::size_t i = 0; i < input.size(); ++i) {
        input.values()[i] = 0.02f * static_cast<float>(i % 11) - 0.1f;
    }
    v3::run::Interpreter interp(plan);
    auto out = interp.forward({input});
    if (!out.ok()) std::cout << "[pose-train] forward-fail: " << out.message() << std::endl;
    DEBUG_ASSERT_TRUE(out.ok());
    if (!out.ok()) return;
    DEBUG_EXPECT_EQ(out.value().size(), static_cast<std::size_t>(2));
    for (std::size_t i = 0; i < out.value().size(); ++i) {
        std::cout << "[pose-train] out[" << i << "] len=" << out.value()[i].size() << std::endl;
    }
    std::filesystem::remove_all(out_dir, ec);
}

// ── 5) 标准 pose 预设（K=17 / 51 通道）导出回读 ──────────────────────────────
DEBUG_TEST(pose_head_export, standard_pose_preset_export_roundtrip) {
    auto cfg = ConfigParser::parse_json(yolov8::presets::YOLOV8N_POSE_JSON);
    DEBUG_ASSERT_TRUE(cfg.ok());
    if (!cfg.ok()) return;
    NetworkConfig net = std::move(cfg).value();
    net.operator_fusion = false;
    net.dataset.img_size = 64;
    for (auto& op : net.operators) {
        if (op.type == "detect_head") op.params["num_classes"] = 2;
    }
    v3f::FrontendDiagnostics diag;
    auto fr = v3f::lower_json_config(net, &diag);
    if (!fr.ok()) std::cout << "[pose-std] lower-fail: " << fr.message() << std::endl;
    DEBUG_ASSERT_TRUE(fr.ok());
    if (!fr.ok()) return;
    v3::Ir canonical = fr.value().ir;
    const v3r::Registry reg = make_registry();
    auto plan1_r = v3c::compile(canonical, reg, {});
    if (!plan1_r.ok()) std::cout << "[pose-std] compile-fail: " << plan1_r.message() << std::endl;
    DEBUG_ASSERT_TRUE(plan1_r.ok());
    if (!plan1_r.ok()) return;
    v3::ExecPlan plan1 = std::move(plan1_r).value();
    fill_plan_weights(plan1, 789);
    const std::string hash_a = v3::ir_hash(canonical);

    Tensor input({1, 3, 64, 64});
    for (std::size_t i = 0; i < input.size(); ++i) {
        input.values()[i] = 0.02f * static_cast<float>(i % 13) - 0.12f;
    }
    v3::run::Interpreter interp1(plan1);
    auto out1 = interp1.forward({input});
    DEBUG_ASSERT_TRUE(out1.ok());
    if (!out1.ok()) return;

    const v3f::WeightBundle bundle = bundle_of_plan(plan1);
    v3f::OnnxExportOptions opts;
    opts.input_dims = {1, 3, 64, 64};
    opts.rule_set_version = reg.rule_set_version();
    opts.bitmap_version = plan1.bitmap_version;
    opts.bitmap_hash = plan1.bitmap_version;
    v3f::OnnxExportReport rep;
    const std::filesystem::path tmp =
        std::filesystem::temp_directory_path() / "mylib_pose_std_export.onnx";
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    auto ex = v3f::export_ir_to_onnx(canonical, bundle, tmp, opts, &rep);
    if (!ex.ok()) std::cout << "[pose-std] export-fail: " << ex.message() << std::endl;
    DEBUG_ASSERT_TRUE(ex.ok());
    if (!ex.ok()) return;
    std::cout << "[pose-std] export nodes=" << rep.nodes << " custom=" << rep.custom_nodes
              << " init=" << rep.initializers << " outputs=" << rep.outputs << std::endl;
    DEBUG_EXPECT_EQ(rep.custom_nodes, static_cast<std::size_t>(0));
    DEBUG_EXPECT_EQ(rep.outputs, static_cast<std::size_t>(2));
    DEBUG_EXPECT_STREQ(rep.ir_hash.c_str(), hash_a.c_str());

    auto parsed = pnn::parse_from_file(utf8_str(tmp));
    DEBUG_ASSERT_TRUE(parsed.ok());
    if (!parsed.ok()) return;
    auto fr2 = v3f::lower_onnx_model(parsed.value(), &reg);
    if (!fr2.ok()) std::cout << "[pose-std] reimport-fail: " << fr2.message() << std::endl;
    DEBUG_ASSERT_TRUE(fr2.ok());
    if (!fr2.ok()) return;
    const v3::Ir& ir2 = fr2.value().ir;
    DEBUG_EXPECT_STREQ(v3::ir_hash(ir2).c_str(), hash_a.c_str());
    v3::Params* p1 = find_params(canonical, "pose_head");
    v3::Ir ir2_copy = ir2;
    v3::Params* p2 = find_params(ir2_copy, "pose_head");
    DEBUG_ASSERT_TRUE(p1 != nullptr && p2 != nullptr);
    if (p1 && p2) {
        DEBUG_EXPECT_TRUE(*p1 == *p2);
        const auto& ks = std::get<std::vector<std::int64_t>>(p2->at("kpt_shape"));
        DEBUG_EXPECT_TRUE(ks == (std::vector<std::int64_t>{17, 3}));
        DEBUG_EXPECT_EQ(std::get<std::int64_t>(p2->at("kpt_channels")), std::int64_t{51});
    }
    auto plan2_r = v3c::compile(ir2, reg, {});
    DEBUG_ASSERT_TRUE(plan2_r.ok());
    if (!plan2_r.ok()) return;
    v3::ExecPlan plan2 = std::move(plan2_r).value();
    DEBUG_EXPECT_STREQ(plan2.plan_hash().c_str(), plan1.plan_hash().c_str());
    auto bind2 = v3f::bind_frontend_weights(plan2, fr2.value().weights);
    DEBUG_ASSERT_TRUE(bind2.ok());
    if (!bind2.ok()) return;
    v3::run::Interpreter interp2(plan2);
    auto out2 = interp2.forward({input});
    DEBUG_ASSERT_TRUE(out2.ok());
    if (!out2.ok()) return;
    for (std::size_t i = 0; i < std::min(out1.value().size(), out2.value().size()); ++i) {
        std::size_t la = 0, lb = 0;
        const float m_abs = compare_tensors(out1.value()[i], out2.value()[i], la, lb);
        std::cout << "[pose-std] out[" << i << "] len1=" << la << " len2=" << lb
                  << " max_abs=" << m_abs << std::endl;
        DEBUG_EXPECT_EQ(la, lb);
        DEBUG_EXPECT_TRUE(m_abs == 0.0f);
    }
    std::filesystem::remove(tmp, ec);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    const auto missing = test_assets::missing_assets(
        {source_path(kPoseAssetRel), utf8_str(chili_annot_path()), utf8_str(chili_images_path())},
        false);
    const int code = debug::test::run_all_tests();
    if (code != 0) return code;
    return test_assets::missing_assets_exit_code(missing);
}
