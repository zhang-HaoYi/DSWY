// test_frontend_onnx_parity.cpp - T3 质量门 1/2/3a/5：
//   ① 官方 yolov8n-office.onnx 与手写 JSON 产出**同一 IR**（节点集合 / typed
//      params / 权重逐项 / ir_hash / plan_hash）；
//   ② CBS 7 组折叠：两前端 + 注册表融合规则 ⇒ 37→23、conv_bn_silu×7、计划同 hash；
//   ③a 单输出拼接形态：官方 ONNX output0 通道 84 = 4 + nc（3 尺度 anchor 拼接）；
//   ⑤ 导出→导入权重逐位对拍：recognized_network → save_recognized_onnx（临时目录）
//      → DAGBuilder + CheckpointIO 读回 → 权重逐位 memcmp。
//
// 资产（res/ 被 .gitignore 忽略；缺失 ⇒ main 返回 77）：
//   examples/yolov8_demo/res/models/yolov8n-office/yolov8n-office.onnx（官方）
//   examples/yolov8_demo/res/models/yolov8n-office-old/yolov8n-office-old_config.json
//   examples/yolov8_demo/res/models/yolov8n-office-old/yolov8n-office-old.onnx
//
// 口径：权重逐位 memcmp（C2，无任何容差）；权重按名字 + 形状配对（不按下标）。

#include "debug/test.hpp"
#include "../asset_skip.h"

#include "AI/neural_network/config/config_parser.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/versioning/checkpoint_io.h"
#include "AI/neural_network/versioning/onnx/ultralytics_recognizer.h"

#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/composite_operator.h"

#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/exec_plan.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/frontend/frontend.h"
#include "AI/neural_network/v3/frontend/json/frontend_json.h"
#include "AI/neural_network/v3/frontend/onnx/frontend_onnx.h"
#include "AI/neural_network/v3/frontend/weight_bind.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/ir/serialize.h"
#include "AI/neural_network/v3/registry/builtin_rules.h"
#include "AI/neural_network/v3/registry/registry.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace AI::neural_network;
namespace v3c = AI::neural_network::v3::compile;
namespace v3f = AI::neural_network::v3::frontend;
namespace v3r = AI::neural_network::v3::registry;
namespace v3ns = AI::neural_network::v3;
namespace v1rt = AI::neural_network::runtime;
namespace v1onnx = AI::neural_network::versioning::onnx;

namespace {

const char* kOfficialDir = "examples/yolov8_demo/res/models/yolov8n-office";
const char* kOldDir = "examples/yolov8_demo/res/models/yolov8n-office-old";

std::string source_path(const std::string& rel) {
    return std::string(SOURCE_DIR) + "/" + rel;
}
std::string official_onnx_path() {
    return source_path(std::string(kOfficialDir) + "/yolov8n-office.onnx");
}
std::string office_cfg_path() {
    return source_path(std::string(kOldDir) + "/yolov8n-office-old_config.json");
}
std::string old_onnx_path() {
    return source_path(std::string(kOldDir) + "/yolov8n-office-old.onnx");
}
std::vector<std::string> asset_paths() {
    return {official_onnx_path(), office_cfg_path(), old_onnx_path()};
}

std::string native_path(const std::string& utf8_path) {
    return std::filesystem::path(test_assets::fs_path_utf8(utf8_path)).string();
}

mylib::result<NetworkConfig> parse_office_config() {
    std::ifstream f(test_assets::fs_path_utf8(office_cfg_path()), std::ios::binary);
    if (!f) {
        return mylib::result<NetworkConfig>::failure(
            mylib::error_code::io_error, "无法打开配置文件(宽路径): " + office_cfg_path());
    }
    const std::string text((std::istreambuf_iterator<char>(f)),
                           std::istreambuf_iterator<char>());
    return ConfigParser::parse_json(text);
}

void collect_bns(OperatorBase* op,
                 std::vector<operators::BatchNormOperator*>& out) {
    if (!op) return;
    if (auto* bn = dynamic_cast<operators::BatchNormOperator*>(op)) {
        out.push_back(bn);
        return;
    }
    if (auto* comp = dynamic_cast<operators::CompositeOperator*>(op)) {
        for (auto& sub : comp->sub_operators()) collect_bns(sub.get(), out);
    }
}

v3f::WeightTensor tensor_of(const Tensor& t) {
    v3f::WeightTensor w;
    w.shape.assign(t.shape().begin(), t.shape().end());
    w.values.assign(t.values().begin(), t.values().end());
    return w;
}

// 本地参照算子表 → WeightBundle（canonical 名；与 ONNX 前端产物同结构）
v3f::WeightBundle bundle_from_dag(
    const v1rt::DAGBuildResult& dag,
    const v3f::CanonicalMap& naming,
    bool names_already_canonical) {
    v3f::WeightBundle bundle;
    bundle.nodes.reserve(dag.operators.size());
    for (std::size_t i = 0; i < dag.operators.size(); ++i) {
        v3f::NodeWeights nw;
        if (names_already_canonical) {
            nw.node = dag.operator_names[i];
        } else {
            auto it = naming.source_node.find(dag.operator_names[i]);
            if (it == naming.source_node.end()) {
                std::cout << "[bundle] 无 canonical 映射: " << dag.operator_names[i]
                          << std::endl;
                continue;
            }
            nw.node = it->second;
        }
        auto params = dag.operators[i]->parameters();
        for (auto* p : params) nw.params.push_back(tensor_of(p->value()));
        std::vector<operators::BatchNormOperator*> bns;
        collect_bns(dag.operators[i].get(), bns);
        for (auto* bn : bns) {
            v3f::WeightTensor m;
            m.shape = {bn->running_mean().size()};
            m.values.assign(bn->running_mean().begin(), bn->running_mean().end());
            nw.running_mean.push_back(std::move(m));
            v3f::WeightTensor v;
            v.shape = {bn->running_var().size()};
            v.values.assign(bn->running_var().begin(), bn->running_var().end());
            nw.running_var.push_back(std::move(v));
        }
        bundle.nodes.push_back(std::move(nw));
    }
    std::sort(bundle.nodes.begin(), bundle.nodes.end(),
              [](const v3f::NodeWeights& a, const v3f::NodeWeights& b) {
                  return a.node < b.node;
              });
    return bundle;
}

struct CompareReport {
    std::size_t nodes = 0;
    std::size_t tensors = 0;
    std::size_t elements = 0;
    std::size_t memcmp_fail = 0;
    std::size_t shape_fail = 0;
    std::size_t count_fail = 0;
};

CompareReport compare_bundles(const v3f::WeightBundle& a, const v3f::WeightBundle& b,
                              const char* tag) {
    CompareReport r;
    r.nodes = a.nodes.size();
    if (a.nodes.size() != b.nodes.size()) {
        ++r.count_fail;
        std::cout << "[" << tag << "] bundle 节点数不等 " << a.nodes.size() << " vs "
                  << b.nodes.size() << std::endl;
        return r;
    }
    std::size_t printed = 0;
    for (std::size_t i = 0; i < a.nodes.size(); ++i) {
        const auto& na = a.nodes[i];
        const auto& nb = b.nodes[i];
        if (na.node != nb.node) {
            ++r.count_fail;
            if (printed++ < 8) {
                std::cout << "[" << tag << "] 节点名不等 " << na.node << " vs "
                          << nb.node << std::endl;
            }
            continue;
        }
        auto cmp = [&](const std::vector<v3f::WeightTensor>& ta,
                       const std::vector<v3f::WeightTensor>& tb,
                       const char* kind) {
            if (ta.size() != tb.size()) {
                ++r.count_fail;
                if (printed++ < 8) {
                    std::cout << "[" << tag << "] " << na.node << " " << kind
                              << " 张量数不等 " << ta.size() << " vs " << tb.size()
                              << std::endl;
                }
                return;
            }
            for (std::size_t j = 0; j < ta.size(); ++j) {
                ++r.tensors;
                if (ta[j].shape != tb[j].shape) {
                    ++r.shape_fail;
                    if (printed++ < 8) {
                        std::cout << "[" << tag << "] " << na.node << " " << kind << "["
                                  << j << "] 形状不等" << std::endl;
                    }
                    continue;
                }
                if (ta[j].values.size() != tb[j].values.size()) {
                    ++r.shape_fail;
                    continue;
                }
                r.elements += ta[j].values.size();
                if (!ta[j].values.empty() &&
                    std::memcmp(ta[j].values.data(), tb[j].values.data(),
                                ta[j].values.size() * sizeof(float)) != 0) {
                    ++r.memcmp_fail;
                    if (printed++ < 8) {
                        std::cout << "[" << tag << "] " << na.node << " " << kind << "["
                                  << j << "] 位级不等（"
                                  << ta[j].values.size() << " 元素）" << std::endl;
                    }
                }
            }
        };
        cmp(na.params, nb.params, "params");
        cmp(na.running_mean, nb.running_mean, "running_mean");
        cmp(na.running_var, nb.running_var, "running_var");
    }
    return r;
}

// IR 逐字段比对（节点按 canonical 名、value 按名），返回差异数并打印前 8 条
std::size_t compare_ir(const v3ns::Ir& a, const v3ns::Ir& b, const char* tag) {
    std::size_t diffs = 0;
    std::size_t printed = 0;
    auto note = [&](const std::string& msg) {
        ++diffs;
        if (printed++ < 8) std::cout << "[" << tag << "] " << msg << std::endl;
    };
    if (a.schema_version != b.schema_version) note("schema_version 不等");
    if (a.nodes.size() != b.nodes.size()) note("节点数不等");
    std::map<std::string, const v3ns::Node*> na;
    for (const auto& n : a.nodes) na[n.name] = &n;
    std::map<std::string, const v3ns::Node*> nb;
    for (const auto& n : b.nodes) nb[n.name] = &n;
    for (const auto& [name, n] : na) {
        auto it = nb.find(name);
        if (it == nb.end()) { note("节点缺失: " + name); continue; }
        const v3ns::Node& m = *it->second;
        if (n->op_key != m.op_key) note("op_key 不等: " + name);
        if (n->version != m.version) note("version 不等: " + name);
        if (n->inputs != m.inputs) note("inputs 不等: " + name);
        if (n->outputs != m.outputs) note("outputs 不等: " + name);
        if (n->params != m.params) note("params 不等: " + name);
    }
    std::map<std::string, const v3ns::Value*> va;
    for (const auto& v : a.values) va[v.name] = &v;
    std::map<std::string, const v3ns::Value*> vb;
    for (const auto& v : b.values) vb[v.name] = &v;
    if (va.size() != vb.size()) note("value 数不等");
    for (const auto& [name, v] : va) {
        auto it = vb.find(name);
        if (it == vb.end()) { note("value 缺失: " + name); continue; }
        const v3ns::Value& w = *it->second;
        if (v->kind != w.kind) note("value kind 不等: " + name);
        if (v->dtype != w.dtype) note("value dtype 不等: " + name);
        if (v->shape != w.shape) note("value shape 不等: " + name);
        if (v->layout != w.layout) note("value layout 不等: " + name);
        if (v->bitmap_space != w.bitmap_space) note("value bitmap_space 不等: " + name);
        if (v->producer != w.producer) note("value producer 不等: " + name);
        if (v->consumers != w.consumers) note("value consumers 不等: " + name);
    }
    if (a.outputs != b.outputs) note("outputs 声明序不等");
    return diffs;
}

}  // namespace

class onnx_parity_fixture : public debug::test::test_fixture {
protected:
    void set_up() override { ensure_built_in_registered(); }
};

// ── 1) 官方 ONNX 与手写 JSON 产出同一 IR + 同 plan_hash + 单输出拼接通道形态 ──
DEBUG_TEST_F(onnx_parity_fixture, office_onnx_vs_json_same_ir) {
    if (!test_assets::missing_assets(asset_paths(), false).empty()) return;

    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3r::ensure_builtin_onnx_rules(reg);

    v3f::FrontendDiagnostics jdiag;
    auto jr = v3f::lower_json_file(test_assets::fs_path_utf8(office_cfg_path()), &jdiag);
    DEBUG_ASSERT_TRUE(jr.ok());
    if (!jr.ok()) {
        std::cout << "[json] 失败: " << jr.message() << std::endl;
        return;
    }
    // 成功路径的「无落盘中间 ONNX」取证：官方模型目录文件清单前后不变
    const std::filesystem::path model_dir =
        test_assets::fs_path_utf8(std::string(SOURCE_DIR) + "/" + kOfficialDir);
    std::set<std::string> files_before;
    {
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator(model_dir, ec)) {
            if (e.is_regular_file(ec)) files_before.insert(e.path().filename().string());
        }
    }

    v3f::FrontendDiagnostics odiag;
    auto orr = v3f::lower_onnx_file(test_assets::fs_path_utf8(official_onnx_path()), &reg,
                                    &odiag);
    if (!orr.ok()) {
        std::cout << "[onnx] 失败: " << orr.message() << std::endl;
        std::cout << "[onnx] diag detail=" << odiag.detail
                  << " source_nodes=" << odiag.source_nodes
                  << " unrecognized=" << odiag.unrecognized.size() << std::endl;
        for (const auto& u : odiag.unrecognized) {
            std::cout << "  unresolved " << u.name << " (" << u.op_type << "): "
                      << u.reason << std::endl;
        }
    }
    DEBUG_ASSERT_TRUE(orr.ok());
    if (!orr.ok()) {
        std::cout << "[onnx] 失败: " << orr.message() << std::endl;
        for (const auto& u : odiag.unrecognized) {
            std::cout << "  unresolved " << u.name << " (" << u.op_type << "): "
                      << u.reason << std::endl;
        }
        return;
    }
    const v3ns::Ir& jir = jr.value().ir;
    const v3ns::Ir& oir = orr.value().ir;
    std::cout << "[ir] json nodes=" << jir.nodes.size() << " values=" << jir.values.size()
              << " hash=" << v3ns::ir_hash(jir) << std::endl;
    std::cout << "[ir] onnx nodes=" << oir.nodes.size() << " values=" << oir.values.size()
              << " hash=" << v3ns::ir_hash(oir) << std::endl;
    std::cout << "[ir] onnx source_nodes=" << odiag.source_nodes
              << " consumed=" << odiag.consumed_nodes
              << " unrecognized=" << odiag.unrecognized.size() << std::endl;

    DEBUG_EXPECT_EQ(jir.nodes.size(), static_cast<size_t>(37));
    DEBUG_EXPECT_EQ(oir.nodes.size(), static_cast<size_t>(37));
    const std::size_t ir_diffs = compare_ir(jir, oir, "parity");
    DEBUG_EXPECT_EQ(ir_diffs, static_cast<size_t>(0));
    DEBUG_EXPECT_STREQ(v3ns::ir_hash(jir).c_str(), v3ns::ir_hash(oir).c_str());

    v3c::CompileOptions opts;
    opts.thread_budget = 4;
    v3r::Registry creg;
    v3c::ensure_builtin_registered(creg);
    v3r::ensure_builtin_onnx_rules(creg);
    auto jp = v3c::compile(jir, creg, opts);
    auto op = v3c::compile(oir, creg, opts);
    DEBUG_ASSERT_TRUE(jp.ok() && op.ok());
    if (jp.ok() && op.ok()) {
        std::cout << "[plan] json_hash=" << jp.value().plan_hash()
                  << " onnx_hash=" << op.value().plan_hash()
                  << " json_nodes=" << jp.value().nodes.size()
                  << " onnx_nodes=" << op.value().nodes.size() << std::endl;
        DEBUG_EXPECT_STREQ(jp.value().plan_hash().c_str(),
                           op.value().plan_hash().c_str());
        DEBUG_EXPECT_STREQ(jp.value().ir_hash.c_str(), op.value().ir_hash.c_str());
    }

    // 无落盘中间 ONNX：成功 lowering 前后官方模型目录文件清单不变
    {
        std::set<std::string> files_after;
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator(model_dir, ec)) {
            if (e.is_regular_file(ec)) files_after.insert(e.path().filename().string());
        }
        std::size_t added = 0;
        for (const auto& f : files_after) {
            if (!files_before.count(f)) ++added;
        }
        std::cout << "[no-write] model_dir files before=" << files_before.size()
                  << " after=" << files_after.size() << " added=" << added << std::endl;
        DEBUG_EXPECT_TRUE(files_before == files_after);
        DEBUG_EXPECT_EQ(added, static_cast<size_t>(0));
    }

    // 规则闸门是功能性的：注册表未登记 onnx_expand 规则 ⇒ V3C1022（不是装饰文档）
    {
        v3r::Registry no_rules;
        auto nr = v3f::lower_onnx_file(
            test_assets::fs_path_utf8(official_onnx_path()), &no_rules);
        DEBUG_EXPECT_FALSE(nr.ok());
        if (!nr.ok()) {
            std::cout << "[rule-gate] " << nr.message() << std::endl;
            DEBUG_EXPECT_TRUE(nr.message().find("V3C1022") != std::string::npos);
        }
    }

    // 单输出拼接形态：官方 output0 = [1, 84, 8400]，84 = 4 + nc
    {
        const v3ns::Node* det = nullptr;
        for (const auto& n : oir.nodes) {
            if (n.op_key == "detect_head") det = &n;
        }
        DEBUG_ASSERT_TRUE(det != nullptr);
        std::cout << "[concat] outputs=" << oir.outputs.size();
        if (det && det->params.count("num_classes")) {
            const auto* nc = std::get_if<std::int64_t>(&det->params.at("num_classes"));
            std::cout << " nc=" << (nc ? *nc : -1)
                      << " expect_channels=" << (nc ? 4 + *nc : -1);
        }
        std::cout << std::endl;
        DEBUG_EXPECT_EQ(oir.outputs.size(), static_cast<size_t>(1));
        DEBUG_ASSERT_TRUE(!odiag.source_outputs.empty());
        if (!odiag.source_outputs.empty()) {
            const auto& dims = odiag.source_outputs.front().dims;
            DEBUG_ASSERT_TRUE(dims.size() == 3);
            if (dims.size() == 3) {
                DEBUG_EXPECT_EQ(dims[0], static_cast<std::int64_t>(1));
                DEBUG_EXPECT_EQ(dims[2], static_cast<std::int64_t>(8400));
                if (det && det->params.count("num_classes")) {
                    const auto* nc =
                        std::get_if<std::int64_t>(&det->params.at("num_classes"));
                    DEBUG_ASSERT_TRUE(nc != nullptr);
                    if (nc) {
                        // 3 尺度拼接后每 anchor 的通道 = 4 box + nc
                        DEBUG_EXPECT_EQ(dims[1], 4 + *nc);
                    }
                }
            }
        }
    }
}

// ── 2) 两前端权重逐项一致（官方 ONNX 识别 vs 手写 JSON+checkpoint）───────────
DEBUG_TEST_F(onnx_parity_fixture, weights_onnx_vs_json_checkpoint) {
    if (!test_assets::missing_assets(asset_paths(), false).empty()) return;

    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3r::ensure_builtin_onnx_rules(reg);
    auto jr = v3f::lower_json_file(test_assets::fs_path_utf8(office_cfg_path()));
    auto orr = v3f::lower_onnx_file(test_assets::fs_path_utf8(official_onnx_path()), &reg);
    DEBUG_ASSERT_TRUE(jr.ok() && orr.ok());
    if (!jr.ok() || !orr.ok()) return;

    auto cfg_r = parse_office_config();
    DEBUG_ASSERT_TRUE(cfg_r.ok());
    if (!cfg_r.ok()) return;

    // JSON 臂权重：v1 DAG + CheckpointIO（老 onnx 是库内融合格式导出件）
    auto dag_r = v1rt::DAGBuilder::build(cfg_r.value());
    DEBUG_ASSERT_TRUE(dag_r.ok());
    if (!dag_r.ok()) return;
    auto dag = std::move(dag_r).value();
    auto load_r = CheckpointIO::load_into(native_path(old_onnx_path()), dag->operators);
    DEBUG_ASSERT_TRUE(load_r.ok());
    if (!load_r.ok()) {
        std::cout << "[json] checkpoint 装载失败: " << load_r.message() << std::endl;
        return;
    }

    const v3f::WeightBundle jb =
        bundle_from_dag(*dag, jr.value().naming, /*names_already_canonical=*/false);
    const v3f::WeightBundle& ob = orr.value().weights;
    std::cout << "[weights] json bundle nodes=" << jb.nodes.size()
              << " tensors=" << jb.tensor_count() << " elems=" << jb.element_count()
              << " | onnx bundle nodes=" << ob.nodes.size()
              << " tensors=" << ob.tensor_count() << " elems=" << ob.element_count()
              << std::endl;
    const CompareReport rep = compare_bundles(jb, ob, "weights");
    std::cout << "[weights] nodes=" << rep.nodes << " tensors=" << rep.tensors
              << " elements=" << rep.elements << " memcmp_fail=" << rep.memcmp_fail
              << " shape_fail=" << rep.shape_fail << " count_fail=" << rep.count_fail
              << std::endl;
    DEBUG_EXPECT_EQ(rep.nodes, static_cast<size_t>(37));
    DEBUG_EXPECT_EQ(rep.memcmp_fail, static_cast<size_t>(0));
    DEBUG_EXPECT_EQ(rep.shape_fail, static_cast<size_t>(0));
    DEBUG_EXPECT_EQ(rep.count_fail, static_cast<size_t>(0));
    DEBUG_EXPECT_GT(rep.tensors, static_cast<size_t>(0));
    DEBUG_EXPECT_GT(rep.elements, static_cast<size_t>(0));

    // 两前端 IR 各自 bind 后，计划算子权重逐位一致（按名字配对，不按下标）
    v3c::CompileOptions opts;
    opts.thread_budget = 4;
    auto jp = v3c::compile(jr.value().ir, reg, opts);
    auto op = v3c::compile(orr.value().ir, reg, opts);
    DEBUG_ASSERT_TRUE(jp.ok() && op.ok());
    if (!jp.ok() || !op.ok()) return;
    auto jbind = v3f::bind_frontend_weights(jp.value(), jb);
    auto obind = v3f::bind_frontend_weights(op.value(), ob);
    DEBUG_ASSERT_TRUE(jbind.ok() && obind.ok());
    if (!jbind.ok() || !obind.ok()) {
        std::cout << "[bind] json=" << jbind.message() << " onnx=" << obind.message()
                  << std::endl;
        return;
    }
    std::cout << "[bind] json tensors=" << jbind.value().tensors_copied
              << " elems=" << jbind.value().elements_copied
              << " bn_running=" << jbind.value().bn_running_sets
              << " | onnx tensors=" << obind.value().tensors_copied
              << " elems=" << obind.value().elements_copied
              << " bn_running=" << obind.value().bn_running_sets << std::endl;

    std::size_t plan_memcmp_fail = 0;
    std::size_t plan_tensors = 0;
    std::size_t plan_elems = 0;
    std::size_t bn_compared = 0;
    DEBUG_EXPECT_EQ(jp.value().nodes.size(), op.value().nodes.size());
    for (std::size_t i = 0; i < jp.value().nodes.size(); ++i) {
        auto a = jp.value().operators[i]->parameters();
        auto b = op.value().operators[i]->parameters();
        DEBUG_EXPECT_EQ(a.size(), b.size());
        for (std::size_t k = 0; k < a.size() && k < b.size(); ++k) {
            const Tensor& x = a[k]->value();
            const Tensor& y = b[k]->value();
            ++plan_tensors;
            plan_elems += x.size();
            if (x.size() != y.size() ||
                (x.size() > 0 &&
                 std::memcmp(x.data(), y.data(), x.size() * sizeof(float)) != 0)) {
                ++plan_memcmp_fail;
            }
        }
        std::vector<operators::BatchNormOperator*> bna, bnb;
        collect_bns(jp.value().operators[i].get(), bna);
        collect_bns(op.value().operators[i].get(), bnb);
        DEBUG_EXPECT_EQ(bna.size(), bnb.size());
        for (std::size_t k = 0; k < bna.size() && k < bnb.size(); ++k) {
            ++bn_compared;
            const auto& ma = bna[k]->running_mean();
            const auto& mb = bnb[k]->running_mean();
            const auto& va = bna[k]->running_var();
            const auto& vb = bnb[k]->running_var();
            if (ma.size() != mb.size() || va.size() != vb.size() ||
                (ma.size() > 0 &&
                 std::memcmp(ma.data(), mb.data(), ma.size() * sizeof(float)) != 0) ||
                (va.size() > 0 &&
                 std::memcmp(va.data(), vb.data(), va.size() * sizeof(float)) != 0)) {
                ++plan_memcmp_fail;
            }
        }
    }
    std::cout << "[bind] plan tensors=" << plan_tensors << " elems=" << plan_elems
              << " bn_compared=" << bn_compared
              << " memcmp_fail=" << plan_memcmp_fail << std::endl;
    DEBUG_EXPECT_EQ(plan_memcmp_fail, static_cast<size_t>(0));
    DEBUG_EXPECT_GT(plan_tensors, static_cast<size_t>(0));
}

// ── 3) 两条前端各自 + 注册表 CBS 融合规则 ⇒ 37→23、7 组 conv_bn_silu 同 hash ──
DEBUG_TEST_F(onnx_parity_fixture, cbs_fold_both_frontends) {
    if (!test_assets::missing_assets(asset_paths(), false).empty()) return;

    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3r::ensure_builtin_onnx_rules(reg);
    v3r::ensure_builtin_fusion_rules(reg);

    auto jr = v3f::lower_json_file(test_assets::fs_path_utf8(office_cfg_path()));
    auto orr = v3f::lower_onnx_file(test_assets::fs_path_utf8(official_onnx_path()), &reg);
    DEBUG_ASSERT_TRUE(jr.ok() && orr.ok());
    if (!jr.ok() || !orr.ok()) return;

    v3c::CompileOptions opts;
    opts.thread_budget = 4;
    v3r::Registry plain;
    v3c::ensure_builtin_registered(plain);
    auto j0 = v3c::compile(jr.value().ir, plain, opts);
    auto o0 = v3c::compile(orr.value().ir, plain, opts);
    // T9 前置 D：融合必须显式启用（缺省 false，未融合 plan 形态/hash 不变）
    v3c::CompileOptions fused_opts = opts;
    fused_opts.enable_fusion = true;
    auto j1 = v3c::compile(jr.value().ir, reg, fused_opts);
    auto o1 = v3c::compile(orr.value().ir, reg, fused_opts);
    DEBUG_ASSERT_TRUE(j0.ok() && o0.ok() && j1.ok() && o1.ok());
    if (!j0.ok() || !o0.ok() || !j1.ok() || !o1.ok()) return;

    auto fused_count = [](const v3ns::ExecPlan& p) {
        std::size_t c = 0;
        for (const auto& n : p.nodes) {
            if (n.op_key == "conv_bn_silu") ++c;
        }
        return c;
    };
    std::cout << "[fold] json " << j0.value().nodes.size() << " -> "
              << j1.value().nodes.size() << " (conv_bn_silu="
              << fused_count(j1.value()) << ") | onnx " << o0.value().nodes.size()
              << " -> " << o1.value().nodes.size() << " (conv_bn_silu="
              << fused_count(o1.value()) << ")" << std::endl;
    std::cout << "[fold] plan_hash nofuse=" << j0.value().plan_hash()
              << " fused_json=" << j1.value().plan_hash()
              << " fused_onnx=" << o1.value().plan_hash() << std::endl;

    DEBUG_EXPECT_EQ(j0.value().nodes.size(), static_cast<size_t>(37));
    DEBUG_EXPECT_EQ(o0.value().nodes.size(), static_cast<size_t>(37));
    DEBUG_EXPECT_EQ(j1.value().nodes.size(), static_cast<size_t>(23));
    DEBUG_EXPECT_EQ(o1.value().nodes.size(), static_cast<size_t>(23));
    DEBUG_EXPECT_EQ(fused_count(j1.value()), static_cast<size_t>(7));
    DEBUG_EXPECT_EQ(fused_count(o1.value()), static_cast<size_t>(7));
    DEBUG_EXPECT_STREQ(j0.value().plan_hash().c_str(), o0.value().plan_hash().c_str());
    DEBUG_EXPECT_STREQ(j1.value().plan_hash().c_str(), o1.value().plan_hash().c_str());
    DEBUG_EXPECT_TRUE(j0.value().plan_hash() != j1.value().plan_hash());
}

// ── 4) 导出→导入权重逐位对拍（质量门 5）─────────────────────────────────────
DEBUG_TEST_F(onnx_parity_fixture, export_import_weight_roundtrip_bitwise) {
    if (!test_assets::missing_assets(asset_paths(), false).empty()) return;

    // 识别器内部 parse_from_file 接受 UTF-8 路径（不是 ANSI）⇒ 直接传 UTF-8
    auto rec = v1onnx::load_ultralytics_onnx(official_onnx_path());
    DEBUG_ASSERT_TRUE(rec.ok());
    if (!rec.ok()) {
        std::cout << "[roundtrip] 识别失败: " << rec.message() << std::endl;
        return;
    }
    const v1onnx::recognized_network& net = rec.value();

    const auto stamp = static_cast<unsigned long long>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::filesystem::path tmp =
        std::filesystem::temp_directory_path() /
        ("t3_onnx_roundtrip_" + std::to_string(stamp) + ".onnx");
    auto saved = v1onnx::save_recognized_onnx(net, tmp.string());
    DEBUG_ASSERT_TRUE(saved.ok());
    if (!saved.ok()) {
        std::cout << "[roundtrip] 导出失败: " << saved.message() << std::endl;
        return;
    }
    DEBUG_ASSERT_TRUE(std::filesystem::exists(tmp));

    // 读回：按写出的 config 建 DAG，再 CheckpointIO 装载写出的权重
    auto dag_r = v1rt::DAGBuilder::build(net.config);
    DEBUG_ASSERT_TRUE(dag_r.ok());
    mylib::result<void> loaded = mylib::result<void>::failure(
        mylib::error_code::internal_error, "roundtrip dag 未构建");
    if (dag_r.ok()) {
        loaded = CheckpointIO::load_into(tmp.string(), dag_r.value()->operators);
    }
    DEBUG_ASSERT_TRUE(dag_r.ok() && loaded.ok());
    if (dag_r.ok() && loaded.ok()) {
        // 期望侧：识别权重（与导出前同源）
        v3f::WeightBundle expected;
        for (const auto& ro : net.operators) {
            v3f::NodeWeights nw;
            nw.node = ro.name;
            for (const auto& t : ro.params) {
                v3f::WeightTensor w;
                w.shape = t.shape;
                w.values = t.values;
                nw.params.push_back(std::move(w));
            }
            for (const auto& t : ro.running_mean) {
                v3f::WeightTensor w;
                w.shape = t.shape;
                w.values = t.values;
                nw.running_mean.push_back(std::move(w));
            }
            for (const auto& t : ro.running_var) {
                v3f::WeightTensor w;
                w.shape = t.shape;
                w.values = t.values;
                nw.running_var.push_back(std::move(w));
            }
            expected.nodes.push_back(std::move(nw));
        }
        std::sort(expected.nodes.begin(), expected.nodes.end(),
                  [](const v3f::NodeWeights& a, const v3f::NodeWeights& b) {
                      return a.node < b.node;
                  });
        const v3f::WeightBundle actual =
            bundle_from_dag(*dag_r.value(), v3f::CanonicalMap{}, true);
        const CompareReport rep = compare_bundles(expected, actual, "roundtrip");
        std::cout << "[roundtrip] nodes=" << rep.nodes << " tensors=" << rep.tensors
                  << " elements=" << rep.elements
                  << " memcmp_fail=" << rep.memcmp_fail
                  << " shape_fail=" << rep.shape_fail
                  << " count_fail=" << rep.count_fail << std::endl;
        DEBUG_EXPECT_EQ(rep.nodes, static_cast<size_t>(37));
        DEBUG_EXPECT_EQ(rep.memcmp_fail, static_cast<size_t>(0));
        DEBUG_EXPECT_EQ(rep.shape_fail, static_cast<size_t>(0));
        DEBUG_EXPECT_EQ(rep.count_fail, static_cast<size_t>(0));
        DEBUG_EXPECT_GT(rep.tensors, static_cast<size_t>(0));
    }
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    std::cout << "[roundtrip] temp_file_removed=" << (ec ? "with-error" : "yes")
              << std::endl;
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    const int rc = debug::test::run_all_tests();
    if (rc != 0) return rc;
    return test_assets::missing_assets_exit_code(
        test_assets::missing_assets(asset_paths(), /*verbose=*/false));
}
