// test_onnx_export_multitask.cpp - T12 收口前置：多任务模型 → 单 ONNX + 外部可解析
//
// 覆盖（方案 §7 2026-11-15 单 ONNX 主路径裁定 (c) / §6 T12 收口前置）：
//   1) office 真实资产（examples/yolov8_demo/res/models/yolov8n-office/yolov8n-office.onnx）
//      ONNX → IR + WeightBundle → 编译取位图版本 → 导出单个标准 ONNX：
//        - IR 37 节点（T3/T5 基线）；
//        - 复合算子导出形态：c2f（T4-A）/ sppf（T4-B1）/ detect_head（T4-B2）全部
//          展开为标准算子子图（custom_nodes == 0，导出件里没有任何 com.mylib.v3 节点）；
//        - initializer 元素数 == 权重元素总数 + Resize scales（每 upsample 4 个）
//          + 每个 detect_head 的 DFL anchor（arange(reg_max)；整型形状常量不计入该口径）；
//        - metadata 标注协议键齐全且值可解析、位图 version/hash == 编译结果；
//        - graph.output dims = {1, 84, 8400}（4+nc × 三尺度 anchors）。
//   2) 合成多任务 nc=4 det+kpt IR（canonical 形）→ 导出：
//        - tasks[] 全字段 / head spec（nc、物种表、slot 映射、KPT_SHAPE、
//          det_channels/reg_channels）可被读回并与 IR 逐字段相等；
//        - 位图标注可读、图输出声明序保留、自定义域节点数 == 0；
//        - 两次导出字节一致（确定性）。
//   3) 外部 python onnx（onnx.load + checker.check）由独立脚本执行（非门禁，
//      t12_v3_logs/external_parse_check.py）；用例把导出件落到
//      `MYLIB_T12_EXPORT_DIR`（未置位时只写临时目录）。
//
// 资产缺失 ⇒ main 返回 77（与既有资产型 v3 用例同款；文件夹具仍会跑）。
// 断言一律显式相等 / 逐字节，无容差。

#include "debug/test.hpp"
#include "../asset_skip.h"

#include "AI/neural_network/registry/builtin_registry.h"

#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/exec_plan.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/frontend/frontend.h"
#include "AI/neural_network/v3/frontend/json/task_config.h"
#include "AI/neural_network/v3/frontend/onnx/export_ir.h"
#include "AI/neural_network/v3/frontend/onnx/frontend_onnx.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/ir/multitask.h"
#include "AI/neural_network/v3/ir/serialize.h"
#include "AI/neural_network/v3/registry/builtin_rules.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "AI/neural_network/v3/run/processors/builtin_processors.h"
#include "parser/onnx/onnx_parser.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

using namespace AI::neural_network;
namespace v3 = AI::neural_network::v3;
namespace v3c = AI::neural_network::v3::compile;
namespace v3f = AI::neural_network::v3::frontend;
namespace v3r = AI::neural_network::v3::registry;
namespace pnn = parser::onnx;

namespace {

const char* kOfficialRel =
    "examples/yolov8_demo/res/models/yolov8n-office/yolov8n-office.onnx";
const char* kCustomDomain = "com.mylib.v3";
const char* kAnnotationProtocol = "v3-single-onnx-1";

std::string source_path(const std::string& rel) {
    return std::string(SOURCE_DIR) + "/" + rel;
}

v3r::Registry make_registry(bool with_processors = false) {
    ::AI::neural_network::ensure_built_in_registered();
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3r::ensure_builtin_onnx_rules(reg);
    // 多任务用例的 IR 声明了 post_processor（标注协议要序列化处理器链），
    // 编译前置校验要求处理器已登记 ⇒ 仅该用例的注册表带内置处理器。
    if (with_processors) v3::run::processors::ensure_builtin_processors(reg);
    return reg;
}

std::string export_dir() {
    const char* d = std::getenv("MYLIB_T12_EXPORT_DIR");
    return d ? std::string(d) : std::string();
}

void keep_export(const std::filesystem::path& tmp, const std::string& name) {
    const std::string dir = export_dir();
    if (dir.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    std::filesystem::copy_file(tmp, std::filesystem::path(dir) / name,
                               std::filesystem::copy_options::overwrite_existing, ec);
}

std::string read_bytes(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)),
                       std::istreambuf_iterator<char>());
}

std::string utf8_of(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

// ── 合成多任务 IR（canonical 形：节点 n00… 按图输出 DFS 序编号）──────────────
// 为什么直接造 canonical 名：attach_task_config 引用节点名，而 canonicalize_ir 不重命名
// task 字段；前端产出的 IR 本就是 canonical 名，故这里按同一形态构造（canonicalize 幂等）。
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

v3::Params conv_params(std::int64_t ic, std::int64_t oc, std::int64_t k,
                       std::int64_t s = 1, std::int64_t p = 0) {
    v3::Params p_;
    p_["in_channels"] = ic;
    p_["out_channels"] = oc;
    p_["kernel_size"] = k;
    p_["stride"] = s;
    p_["padding"] = p;
    return p_;
}

v3::Params pool_params(std::int64_t k, std::int64_t s, std::int64_t p) {
    v3::Params p_;
    p_["kernel_size"] = k;
    p_["stride"] = s;
    p_["padding"] = p;
    return p_;
}

// ── 合成位图空间正向 IR：conv2d → max_pool2d → conv2d，value 显式声明 space ────
// 为什么需要这个夹具（T12 质量轮 M1）：生产 lowering（lower.cpp:342/358）把前端 value
// 的 bitmap_space 一律置 none，内置注册表也未声明 required_out_space ⇒ 真实前端/内置
// 计划里 space 就是 none（不是协议缺失）。本夹具刻意在 IR 里显式声明
// channel / spatial / gemm，证明：
//   · 编译位图（derive_bitmap）按 IR value 的 space 派生；
//   · 导出标注协议能承载非 none space（外部消费者可读出）；
//   · max_pool2d 本原语导出路径（MaxPool 节点 + kernel_shape/strides/pads）。
// 不改生产 lowering 语义；validate 只按注册表 required_out_space 校验（builtin 未声明
// ⇒ 不会拒绝本夹具），也未放宽任何生产校验。
v3::Ir make_space_pool_ir() {
    v3::Ir ir;
    ir.name = "space_pool";
    v3::Value in;
    in.name = "input";
    in.kind = v3::ValueKind::input;
    in.dtype = v3::DType::f32;
    in.layout = v3::Layout::nchw;
    in.shape = {1, 3, 32, 32};
    ir.values.push_back(in);

    add_node(ir, "n00", "conv2d", {{"input_00", "input"}}, "v_n00", conv_params(3, 8, 3, 1, 1));
    add_node(ir, "n01", "max_pool2d", {{"input_00", "v_n00"}}, "v_n01", pool_params(2, 2, 0));
    add_node(ir, "n02", "conv2d", {{"input_00", "v_n01"}}, "v_n02", conv_params(8, 4, 1, 1, 0));
    ir.outputs = {"v_n02"};
    ir.rebuild_connectivity();

    // 形状 + 位图空间显式声明（三类空间各一：channel / spatial / gemm）
    for (auto& v : ir.values) {
        if (v.name == "v_n00") {
            v.shape = {1, 8, 32, 32};
            v.bitmap_space = v3::BitmapSpace::channel;
        } else if (v.name == "v_n01") {
            v.shape = {1, 8, 16, 16};
            v.bitmap_space = v3::BitmapSpace::spatial;
        } else if (v.name == "v_n02") {
            v.shape = {1, 4, 16, 16};
            v.bitmap_space = v3::BitmapSpace::gemm;
        }
    }
    return ir;
}

v3::Ir make_multitask_ir() {
    v3::Ir ir;
    ir.name = "network";
    v3::Value in;
    in.name = "input";
    in.kind = v3::ValueKind::input;
    in.dtype = v3::DType::f32;
    in.layout = v3::Layout::nchw;
    ir.values.push_back(in);

    add_node(ir, "n00", "conv2d", {{"input_00", "input"}}, "v_n00", conv_params(3, 8, 3, 1, 1));
    add_node(ir, "n01", "conv2d", {{"input_00", "v_n00"}}, "v_n01", conv_params(8, 8, 3, 1, 1));
    add_node(ir, "n02", "conv2d", {{"input_00", "v_n00"}}, "v_n02", conv_params(8, 8, 3, 1, 1));
    add_node(ir, "n03", "conv2d", {{"input_00", "v_n00"}}, "v_n03", conv_params(8, 8, 3, 1, 1));

    v3::Params det;
    det["in_channels_list"] = std::vector<std::int64_t>{8, 8, 8};
    det["num_classes"] = std::int64_t{4};
    det["reg_max"] = std::int64_t{16};
    det["branch_depth"] = std::int64_t{1};
    add_node(ir, "n04", "detect_head",
             {{"input_00", "v_n01"}, {"input_01", "v_n02"}, {"input_02", "v_n03"}},
             "v_n04", det);

    // kpt 分支：1×1 conv（out_channels 由草种表派生，attach 时覆盖为 18）
    add_node(ir, "n05", "conv2d", {{"input_00", "v_n00"}}, "v_n05", conv_params(8, 6, 1, 1, 0));

    ir.outputs = {"v_n04", "v_n05"};
    ir.rebuild_connectivity();
    return ir;
}

std::string multitask_config_json() {
    return R"({
  "species": [
    {"name": "asparagus", "keypoints": 0, "crop": true},
    {"name": "pepper",    "keypoints": 0, "crop": true},
    {"name": "weed_a",    "keypoints": 3, "crop": false},
    {"name": "weed_b",    "keypoints": 3, "crop": false}
  ],
  "class_species": [0, 1, 2, 3],
  "tasks": [
    {"name": "det", "kind": "det", "outputs": ["v_n04"],
     "head": {"branch_node": "n04", "num_classes": 4, "reg_max": 16,
              "branch_depth": 1, "strides": [8,16,32], "embed_dim": 8}},
    {"name": "kpt", "kind": "kpt", "outputs": ["v_n05"],
     "head": {"branch_node": "n05", "num_classes": 4, "reg_max": 16,
              "embed_dim": 8}}
  ]
})";
}

v3f::WeightTensor make_w(std::vector<std::size_t> shape, std::size_t seed, float scale) {
    v3f::WeightTensor t;
    t.shape = std::move(shape);
    std::size_t n = 1;
    for (auto d : t.shape) n *= d;
    t.values.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        t.values[i] = scale * static_cast<float>((seed + i * 7) % 101) - scale * 50.0f;
    }
    return t;
}

// WeightBundle：与 matcher 的承载口径一致（params 与 parameters() 同序；BN 统计进 running）
v3f::WeightBundle make_multitask_bundle() {
    v3f::WeightBundle b;
    auto add = [&b](const std::string& node, std::vector<v3f::WeightTensor> params,
                    std::vector<v3f::WeightTensor> mean = {},
                    std::vector<v3f::WeightTensor> var = {}) {
        v3f::NodeWeights nw;
        nw.node = node;
        nw.params = std::move(params);
        nw.running_mean = std::move(mean);
        nw.running_var = std::move(var);
        b.nodes.push_back(std::move(nw));
    };
    add("n00", {make_w({8, 3 * 3 * 3}, 1, 0.02f), make_w({8}, 2, 0.01f)});
    add("n01", {make_w({8, 8 * 3 * 3}, 3, 0.02f), make_w({8}, 4, 0.01f)});
    add("n02", {make_w({8, 8 * 3 * 3}, 5, 0.02f), make_w({8}, 6, 0.01f)});
    add("n03", {make_w({8, 8 * 3 * 3}, 7, 0.02f), make_w({8}, 8, 0.01f)});
    // detect_head：branch_depth=1 ⇒ 每尺度 cls/reg 各一个末端 1×1 conv（w,b）
    std::vector<v3f::WeightTensor> det;
    std::size_t seed = 9;
    for (int s = 0; s < 3; ++s) {
        det.push_back(make_w({4, 8 * 1 * 1}, seed++, 0.02f));   // cls w
        det.push_back(make_w({4}, seed++, 0.01f));             // cls b
        det.push_back(make_w({64, 8 * 1 * 1}, seed++, 0.02f));  // reg w（4*reg_max）
        det.push_back(make_w({64}, seed++, 0.01f));            // reg b
    }
    add("n04", std::move(det));
    add("n05", {make_w({18, 8 * 1 * 1}, seed++, 0.02f), make_w({18}, seed++, 0.01f)});
    return b;
}

// 位图空间正向夹具的权重（conv 2 个：3→8 k3 / 8→4 k1；max_pool2d 无权重）
v3f::WeightBundle make_space_pool_bundle() {
    v3f::WeightBundle b;
    auto add = [&b](const std::string& node, std::vector<v3f::WeightTensor> params) {
        v3f::NodeWeights nw;
        nw.node = node;
        nw.params = std::move(params);
        b.nodes.push_back(std::move(nw));
    };
    add("n00", {make_w({8, 3 * 3 * 3}, 1, 0.02f), make_w({8}, 2, 0.01f)});
    add("n01", {});  // max_pool2d 无权重（导出端仍要求权重包里有该节点条目）
    add("n02", {make_w({4, 8 * 1 * 1}, 3, 0.02f), make_w({4}, 4, 0.01f)});
    return b;
}

std::size_t tensor_count(const v3f::WeightBundle& b) {
    std::size_t n = 0;
    for (const auto& nw : b.nodes) {
        n += nw.params.size() + nw.running_mean.size() + nw.running_var.size();
    }
    return n;
}

std::size_t composite_ir_nodes(const v3::Ir& ir) {
    std::size_t n = 0;
    for (const auto& x : ir.nodes) {
        if (x.op_key == "c2f" || x.op_key == "sppf" || x.op_key == "detect_head") ++n;
    }
    return n;
}

// 仍以自定义域节点导出的复合算子数：T4-A（c2f）/ T4-B1（sppf）/ T4-B2（detect_head）
// 全部已标准域分解 ⇒ 恒为 0。保留本函数使「自定义域计数 == 该数」的断言继续可读。
std::size_t custom_ir_nodes(const v3::Ir& /*ir*/) {
    return 0;
}

// ── 导出件核对（自研 parser 读回）──────────────────────────────────────────
struct ExportFacts {
    std::size_t nodes = 0;
    std::size_t custom = 0;
    std::size_t init = 0;
    std::size_t init_elems = 0;
    std::size_t init_bad_dtype = 0;
    std::size_t init_int64 = 0;   // Reshape 目标形状这类整型形状常量（T4-B2 起出现）
    std::size_t outputs = 0;
    std::vector<std::string> custom_op_types;
    std::vector<std::string> output_names;
    std::vector<std::vector<std::int64_t>> output_dims;
    bool has_custom_opset = false;
};

ExportFacts inspect_export(const pnn::model& m) {
    ExportFacts f;
    f.nodes = m.graph->node.size();
    f.outputs = m.graph->output.size();
    for (const auto& os : m.opset_import) {
        if (os.domain == kCustomDomain && os.version_set && os.version == 1) {
            f.has_custom_opset = true;
        }
    }
    for (const auto& n : m.graph->node) {
        if (n->domain == kCustomDomain) {
            ++f.custom;
            f.custom_op_types.push_back(n->op_type);
            DEBUG_EXPECT_TRUE(n->find_attribute("mylib_op_key") != nullptr);
            DEBUG_EXPECT_TRUE(n->find_attribute("params_json") != nullptr);
        }
    }
    std::set<std::string> names;
    for (const auto& t : m.graph->initializer) {
        ++f.init;
        if (!names.insert(t.name).second) {
            std::cout << "[export] 重复 initializer 名: " << t.name << std::endl;
        }
        // T4-B2 起 detect_head 子图带整型形状常量（Reshape 目标形状）：计入 initializer
        // 条目，但不计入 float 载荷（elements 口径），也不算 dtype 违规。
        if (t.data_type == static_cast<std::int32_t>(pnn::data_type::int64)) {
            ++f.init_int64;
            continue;
        }
        if (t.data_type != static_cast<std::int32_t>(pnn::data_type::float_)) {
            ++f.init_bad_dtype;
        }
        std::size_t expect = 1;
        for (std::int64_t d : t.dims) expect *= static_cast<std::size_t>(d);
        f.init_elems += t.float_data.size();
        if (expect != t.float_data.size()) {
            std::cout << "[export] initializer 元素数不符: " << t.name << " dims=" << expect
                      << " vals=" << t.float_data.size() << std::endl;
            ++f.init_bad_dtype;
        }
    }
    for (const auto& o : m.graph->output) {
        f.output_names.push_back(o.name);
        std::vector<std::int64_t> dims;
        if (o.type && o.type->tensor) {
            for (const auto& d : o.type->tensor->shape.dim) {
                dims.push_back(d.dim_value_set ? d.dim_value : -1);
            }
        }
        f.output_dims.push_back(std::move(dims));
    }
    return f;
}

nlohmann::json metadata_json(const pnn::model& m, const char* key) {
    const std::string* s = m.get_metadata(key);
    DEBUG_ASSERT_TRUE(s != nullptr);
    if (!s) return nlohmann::json();
    auto j = nlohmann::json::parse(*s, nullptr, false);
    DEBUG_EXPECT_FALSE(j.is_discarded());
    return j;
}

}  // namespace

// ── 1) office 真实资产 → IR(+权重) → 编译 → 单 ONNX（全标准域 + 标注协议）─────
DEBUG_TEST(export_multitask, office_real_asset_single_onnx) {
    if (!test_assets::missing_assets({source_path(kOfficialRel)}, false).empty()) return;

    const v3r::Registry reg = make_registry();
    v3f::FrontendDiagnostics diag;
    auto fr = v3f::lower_onnx_file(test_assets::fs_path_utf8(source_path(kOfficialRel)),
                                   &reg, &diag);
    if (!fr.ok()) std::cout << "[export-office] ir-fail: " << fr.message() << std::endl;
    DEBUG_ASSERT_TRUE(fr.ok());
    if (!fr.ok()) return;
    const v3::Ir& ir = fr.value().ir;
    const v3f::WeightBundle& weights = fr.value().weights;

    DEBUG_EXPECT_EQ(ir.nodes.size(), static_cast<std::size_t>(37));
    std::cout << "[export-office] ir_nodes=" << ir.nodes.size()
              << " weights_tensors=" << tensor_count(weights)
              << " weights_elems=" << weights.element_count() << std::endl;

    // 编译取位图版本（thread_budget 显式固定 ⇒ 跨进程确定；与 C12 口径一致）
    v3c::CompileOptions copts;
    copts.thread_budget = 4;
    auto plan = v3c::compile(ir, reg, copts);
    if (!plan.ok()) std::cout << "[export-office] compile-fail: " << plan.message() << std::endl;
    DEBUG_ASSERT_TRUE(plan.ok());
    if (!plan.ok()) return;
    const std::string bitmap_version = plan.value().bitmap_version;
    std::cout << "[export-office] plan_hash=" << plan.value().plan_hash()
              << " bitmap=" << bitmap_version
              << " rule=" << plan.value().rule_set_version << std::endl;

    v3f::OnnxExportOptions opts;
    opts.input_dims = {1, 3, 640, 640};
    opts.rule_set_version = reg.rule_set_version();
    opts.bitmap_version = bitmap_version;
    opts.bitmap_hash = bitmap_version;  // 本库 bitmap.version 即 fnv1a64_hex
    v3f::OnnxExportReport rep;
    const std::filesystem::path tmp =
        std::filesystem::temp_directory_path() / "mylib_t12_office_export.onnx";
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    auto ex = v3f::export_ir_to_onnx(ir, weights, tmp, opts, &rep);
    if (!ex.ok()) std::cout << "[export-office] export-fail: " << ex.message() << std::endl;
    DEBUG_ASSERT_TRUE(ex.ok());
    if (!ex.ok()) return;
    std::cout << "[export-office] onnx_nodes=" << rep.nodes
              << " custom=" << rep.custom_nodes
              << " init=" << rep.initializers << " elems=" << rep.elements
              << " outputs=" << rep.outputs << " ir_hash=" << rep.ir_hash << std::endl;

    // 自定义域节点数 == 0（T4-A / T4-B1 / T4-B2 起复合算子全部标准域分解）；
    // 37 节点里含 C2f/Sppf/DetectHead。
    DEBUG_EXPECT_EQ(rep.custom_nodes, custom_ir_nodes(ir));
    DEBUG_EXPECT_EQ(rep.custom_nodes, static_cast<std::size_t>(0));
    DEBUG_EXPECT_GT(composite_ir_nodes(ir), static_cast<std::size_t>(0));
    DEBUG_EXPECT_EQ(rep.outputs, ir.outputs.size());
    DEBUG_EXPECT_EQ(rep.ir_hash, v3::ir_hash(ir));  // 前端产出的 IR 已是 canonical

    auto parsed = pnn::parse_from_file(utf8_of(tmp));
    if (!parsed.ok()) std::cout << "[export-office] parse-fail: " << parsed.error_string()
                                << std::endl;
    DEBUG_ASSERT_TRUE(parsed.ok());
    if (!parsed.ok()) return;
    const pnn::model& m = parsed.value();
    const ExportFacts f = inspect_export(m);
    std::cout << "[export-office] parsed_nodes=" << f.nodes << " custom=" << f.custom
              << " init=" << f.init << " init_elems=" << f.init_elems << std::endl;
    DEBUG_EXPECT_EQ(f.init_bad_dtype, static_cast<std::size_t>(0));
    DEBUG_EXPECT_FALSE(f.has_custom_opset);
    DEBUG_EXPECT_EQ(f.custom, rep.custom_nodes);
    DEBUG_EXPECT_EQ(f.init, rep.initializers);
    DEBUG_EXPECT_EQ(f.init_elems, rep.elements);

    // 自定义域算子集合：T4-B2 起为空（C2f / Sppf / DetectHead 都已展开为标准算子子图）
    DEBUG_EXPECT_EQ(f.custom_op_types.size(), static_cast<std::size_t>(0));
    std::cout << "[export-office] int64_shape_init=" << f.init_int64 << std::endl;

    // initializer 元素数 = 权重元素总数 + Resize scales（每 upsample 4 个）+ DFL anchor
    // （每个 detect_head 一份 arange(reg_max)，T4-B2；整型形状常量不进 elements 口径）
    std::size_t upsample = 0;
    std::size_t dfl_anchor_elems = 0;
    for (const auto& n : ir.nodes) {
        if (n.op_key == "upsample") ++upsample;
        if (n.op_key != "detect_head") continue;
        auto it = n.params.find("reg_max");
        if (it == n.params.end()) continue;
        if (const auto* v = std::get_if<std::int64_t>(&it->second)) {
            dfl_anchor_elems += static_cast<std::size_t>(*v);
        }
    }
    const std::size_t expect_elems =
        weights.element_count() + 4 * upsample + dfl_anchor_elems;
    std::cout << "[export-office] elems_check weights=" << weights.element_count()
              << " upsample=" << upsample << " dfl_anchor=" << dfl_anchor_elems
              << " expect=" << expect_elems << " actual=" << rep.elements << std::endl;
    DEBUG_EXPECT_EQ(rep.elements, expect_elems);

    // 标注协议：键齐全、协议名固定、schema=2、tasks=[]（office 无 task 声明）、
    // 位图 version/hash == 编译结果、space 覆盖全部 value
    const std::string* proto = m.get_metadata("mylib_annotation_protocol");
    const std::string* schema = m.get_metadata("mylib_export_schema");
    DEBUG_ASSERT_TRUE(proto != nullptr && schema != nullptr);
    if (proto) DEBUG_EXPECT_STREQ(proto->c_str(), kAnnotationProtocol);
    if (schema) DEBUG_EXPECT_STREQ(schema->c_str(), "2");
    const auto tasks = metadata_json(m, "mylib_tasks_json");
    DEBUG_EXPECT_TRUE(tasks.is_array());
    DEBUG_EXPECT_EQ(tasks.size(), static_cast<std::size_t>(0));
    const auto chains = metadata_json(m, "mylib_postprocess_chain_json");
    DEBUG_EXPECT_TRUE(chains.is_array());
    DEBUG_EXPECT_EQ(chains.size(), static_cast<std::size_t>(0));
    const auto bitmap = metadata_json(m, "mylib_bitmap_json");
    DEBUG_ASSERT_TRUE(bitmap.is_object());
    if (bitmap.is_object()) {
        DEBUG_EXPECT_EQ(bitmap["space"].size(), ir.values.size());
        DEBUG_EXPECT_EQ(bitmap["version"].get<std::string>(), bitmap_version);
        DEBUG_EXPECT_EQ(bitmap["hash"].get<std::string>(), bitmap_version);
        std::cout << "[export-office] bitmap_version=" << bitmap["version"].get<std::string>()
                  << " hash=" << bitmap["hash"].get<std::string>()
                  << " spaces=" << bitmap["spaces"].size() << std::endl;
    }

    // 图输出 dims 写全：office = [1, 84, 8400]
    DEBUG_ASSERT_TRUE(f.output_dims.size() == 1 && f.output_dims[0].size() == 3);
    if (f.output_dims.size() == 1 && f.output_dims[0].size() == 3) {
        std::cout << "[export-office] out_dims=" << f.output_dims[0][0] << "x"
                  << f.output_dims[0][1] << "x" << f.output_dims[0][2] << std::endl;
        DEBUG_EXPECT_EQ(f.output_dims[0][0], std::int64_t{1});
        DEBUG_EXPECT_EQ(f.output_dims[0][1], std::int64_t{84});   // 4 + nc(80)
        DEBUG_EXPECT_EQ(f.output_dims[0][2], std::int64_t{8400}); // 80²+40²+20²
    }

    keep_export(tmp, "office_export.onnx");
    std::filesystem::remove(tmp, ec);
}

// ── 2) 合成多任务 nc=4 det+kpt → 单 ONNX：tasks/head spec/位图可读 + 输出序 ────
DEBUG_TEST(export_multitask, synthetic_det_kpt_single_onnx) {
    const v3r::Registry reg = make_registry(/*with_processors=*/true);
    v3::Ir ir = make_multitask_ir();
    auto at = v3f::attach_task_config(ir, multitask_config_json());
    if (!at.ok()) std::cout << "[export-mt] attach-fail: " << at.message() << std::endl;
    DEBUG_ASSERT_TRUE(at.ok());
    if (!at.ok()) return;
    DEBUG_EXPECT_EQ(ir.tasks.size(), static_cast<std::size_t>(2));
    // 后处理链声明（IR 字段；导出只序列化声明，不解析执行）
    ir.tasks[0].post_processor = "v3.pp.nms";
    ir.tasks[1].post_processor = "v3.pp.allowed_offset";

    // canonical 幂等性（名字口径 = 导出件图里的名字）
    {
        v3::Ir canon = ir;
        auto cm = v3f::canonicalize_ir(canon);
        DEBUG_ASSERT_TRUE(cm.ok());
        DEBUG_EXPECT_STREQ(v3::ir_hash(canon).c_str(), v3::ir_hash(ir).c_str());
    }

    // 编译取位图版本（IR 已带 complete head spec / 分支参数）
    v3c::CompileOptions copts;
    copts.thread_budget = 4;
    auto plan = v3c::compile(ir, reg, copts);
    if (!plan.ok()) std::cout << "[export-mt] compile-fail: " << plan.message() << std::endl;
    DEBUG_ASSERT_TRUE(plan.ok());
    if (!plan.ok()) return;
    const std::string bitmap_version = plan.value().bitmap_version;
    std::cout << "[export-mt] plan_hash=" << plan.value().plan_hash()
              << " bitmap=" << bitmap_version << std::endl;

    const v3f::WeightBundle weights = make_multitask_bundle();
    v3f::OnnxExportOptions opts;
    opts.input_dims = {1, 3, 64, 64};
    opts.rule_set_version = reg.rule_set_version();
    opts.bitmap_version = bitmap_version;
    opts.bitmap_hash = bitmap_version;
    v3f::OnnxExportReport rep;
    const std::filesystem::path tmp =
        std::filesystem::temp_directory_path() / "mylib_t12_multitask_export.onnx";
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    auto ex = v3f::export_ir_to_onnx(ir, weights, tmp, opts, &rep);
    if (!ex.ok()) std::cout << "[export-mt] export-fail: " << ex.message() << std::endl;
    DEBUG_ASSERT_TRUE(ex.ok());
    if (!ex.ok()) return;
    std::cout << "[export-mt] onnx_nodes=" << rep.nodes << " custom=" << rep.custom_nodes
              << " init=" << rep.initializers << " elems=" << rep.elements
              << " outputs=" << rep.outputs << std::endl;
    DEBUG_EXPECT_EQ(rep.custom_nodes, custom_ir_nodes(ir));
    DEBUG_EXPECT_EQ(rep.custom_nodes, static_cast<std::size_t>(0));
    DEBUG_EXPECT_EQ(rep.outputs, static_cast<std::size_t>(2));
    // detect_head 标准子图额外带 4 个整型形状常量（regflat/clsflat/DFL 入口/DFL 出口）
    // 与 1 个 DFL anchor 权重（arange(reg_max)）；elements 只算 float 载荷 ⇒ +reg_max。
    DEBUG_EXPECT_EQ(rep.initializers, tensor_count(weights) + 4 + 1);
    DEBUG_EXPECT_EQ(rep.elements, weights.element_count() + 16);

    auto parsed = pnn::parse_from_file(utf8_of(tmp));
    DEBUG_ASSERT_TRUE(parsed.ok());
    if (!parsed.ok()) return;
    const pnn::model& m = parsed.value();
    const ExportFacts f = inspect_export(m);
    DEBUG_EXPECT_EQ(f.init_bad_dtype, static_cast<std::size_t>(0));
    DEBUG_EXPECT_FALSE(f.has_custom_opset);
    DEBUG_EXPECT_EQ(f.custom, static_cast<std::size_t>(0));
    DEBUG_EXPECT_EQ(f.init_int64, static_cast<std::size_t>(4));  // 4 个整型形状常量
    DEBUG_EXPECT_EQ(f.init_elems, weights.element_count() + 16);

    // 图输出声明序原样
    DEBUG_EXPECT_EQ(f.output_names.size(), ir.outputs.size());
    for (std::size_t i = 0; i < std::min(f.output_names.size(), ir.outputs.size()); ++i) {
        DEBUG_EXPECT_STREQ(f.output_names[i].c_str(), ir.outputs[i].c_str());
    }
    std::cout << "[export-mt] outputs=" << (f.output_names.empty() ? "" : f.output_names[0])
              << "," << (f.output_names.size() > 1 ? f.output_names[1] : "") << std::endl;
    DEBUG_EXPECT_EQ(f.output_dims.size(), static_cast<std::size_t>(2));
    if (f.output_dims.size() == 2) {
        // det = [1, 4+nc, Σ H·W]：合成图三尺度特征图均 64×64（stride 1）⇒ A=12288；
        // kpt = [1, 18, 64, 64]（1×1 conv 分支，Σ_species 3·K_s = 3×(3+3) = 18）
        DEBUG_EXPECT_EQ(f.output_dims[0].size(), static_cast<std::size_t>(3));
        DEBUG_EXPECT_EQ(f.output_dims[1].size(), static_cast<std::size_t>(4));
        if (f.output_dims[0].size() == 3) {
            DEBUG_EXPECT_EQ(f.output_dims[0][1], std::int64_t{8});
            DEBUG_EXPECT_EQ(f.output_dims[0][2], std::int64_t{12288});
        }
        if (f.output_dims[1].size() == 4) {
            DEBUG_EXPECT_EQ(f.output_dims[1][1], std::int64_t{18});
            DEBUG_EXPECT_EQ(f.output_dims[1][2], std::int64_t{64});
        }
        std::cout << "[export-mt] det_dims=" << f.output_dims[0][0] << "x"
                  << f.output_dims[0][1] << "x" << f.output_dims[0][2]
                  << " kpt_dims=" << f.output_dims[1][0] << "x" << f.output_dims[1][1]
                  << "x" << f.output_dims[1][2] << "x" << f.output_dims[1][3] << std::endl;
    }

    // tasks[] 全字段 + head spec（nc / 物种表 / slot 映射 / KPT_SHAPE / 通道口径）
    const auto tasks = metadata_json(m, "mylib_tasks_json");
    DEBUG_ASSERT_TRUE(tasks.is_array());
    DEBUG_EXPECT_EQ(tasks.size(), static_cast<std::size_t>(2));
    if (tasks.is_array() && tasks.size() == 2) {
        const auto& det = tasks[0];
        DEBUG_EXPECT_STREQ(det["name"].get<std::string>().c_str(), "det");
        DEBUG_EXPECT_STREQ(det["kind"].get<std::string>().c_str(), "det");
        DEBUG_EXPECT_STREQ(det["outputs"][0].get<std::string>().c_str(), "v_n04");
        DEBUG_EXPECT_STREQ(det["post_processor"].get<std::string>().c_str(), "v3.pp.nms");
        const auto& det_spec = det["head_spec"];
        DEBUG_EXPECT_EQ(det_spec["nc"].get<std::int64_t>(), std::int64_t{4});
        DEBUG_EXPECT_EQ(det_spec["num_classes"].get<std::int64_t>(), std::int64_t{4});
        DEBUG_EXPECT_EQ(det_spec["reg_max"].get<std::int64_t>(), std::int64_t{16});
        DEBUG_EXPECT_EQ(det_spec["det_channels"].get<std::int64_t>(), std::int64_t{8});
        DEBUG_EXPECT_EQ(det_spec["reg_channels"].get<std::int64_t>(), std::int64_t{64});
        DEBUG_EXPECT_EQ(det_spec["kpt_channels"].get<std::int64_t>(), std::int64_t{18});
        DEBUG_EXPECT_EQ(det_spec["species"].size(), static_cast<std::size_t>(4));
        DEBUG_EXPECT_STREQ(det_spec["species"][2]["name"].get<std::string>().c_str(), "weed_a");
        DEBUG_EXPECT_EQ(det_spec["species"][0]["crop"].get<bool>(), true);
        DEBUG_EXPECT_EQ(det_spec["class_species"].size(), static_cast<std::size_t>(4));
        DEBUG_EXPECT_EQ(det_spec["class_species"][3].get<std::int64_t>(), std::int64_t{3});
        // KPT_SHAPE = (max 草种关键点数, 3)
        DEBUG_EXPECT_EQ(det_spec["kpt_shape"].size(), static_cast<std::size_t>(2));
        DEBUG_EXPECT_EQ(det_spec["kpt_shape"][0].get<std::int64_t>(), std::int64_t{3});
        DEBUG_EXPECT_EQ(det_spec["kpt_shape"][1].get<std::int64_t>(), std::int64_t{3});
        // 原样参数：head_spec.params 保留 T5 task_config 口径字段
        DEBUG_EXPECT_EQ(det_spec["params"]["num_classes"].get<std::int64_t>(), std::int64_t{4});
        DEBUG_EXPECT_TRUE(det_spec["params"].contains("species_names"));
        DEBUG_EXPECT_TRUE(det_spec["params"].contains("class_species"));
        DEBUG_EXPECT_TRUE(det_spec["params"].contains("branch_node"));

        const auto& kpt = tasks[1];
        DEBUG_EXPECT_STREQ(kpt["name"].get<std::string>().c_str(), "kpt");
        DEBUG_EXPECT_STREQ(kpt["post_processor"].get<std::string>().c_str(),
                           "v3.pp.allowed_offset");
        const auto& kpt_spec = kpt["head_spec"];
        DEBUG_EXPECT_EQ(kpt_spec["branch_node"].get<std::string>(), "n05");
        DEBUG_EXPECT_EQ(kpt_spec["class_kpt_channels"].size(), static_cast<std::size_t>(4));
        DEBUG_EXPECT_EQ(kpt_spec["class_kpt_channels"][0].get<std::int64_t>(), std::int64_t{0});
        DEBUG_EXPECT_EQ(kpt_spec["class_kpt_channels"][2].get<std::int64_t>(), std::int64_t{9});
        DEBUG_EXPECT_EQ(kpt_spec["class_kpt_offset"][3].get<std::int64_t>(), std::int64_t{9});
        DEBUG_EXPECT_EQ(kpt_spec["loss_mask_shape"].size(), static_cast<std::size_t>(2));
        DEBUG_EXPECT_EQ(kpt_spec["loss_mask_shape"][1].get<std::int64_t>(), std::int64_t{9});
    }

    // 后处理链声明：每任务一条，key 与 IR 字段一致；无处理器的任务写空数组
    {
        const auto chains = metadata_json(m, "mylib_postprocess_chain_json");
        DEBUG_EXPECT_EQ(chains.size(), static_cast<std::size_t>(2));
        if (chains.size() == 2) {
            DEBUG_EXPECT_STREQ(chains[0]["task"].get<std::string>().c_str(), "det");
            DEBUG_EXPECT_EQ(chains[0]["processors"].size(), static_cast<std::size_t>(1));
            DEBUG_EXPECT_STREQ(chains[0]["processors"][0]["key"].get<std::string>().c_str(),
                               "v3.pp.nms");
            DEBUG_EXPECT_STREQ(chains[1]["processors"][0]["key"].get<std::string>().c_str(),
                               "v3.pp.allowed_offset");
        }
    }

    // head spec 的承载口径（T4-B2 变更）：detect_head 自本轮起展开为标准算子子图，
    // 导出件里不再有自定义域节点 ⇒ 原先挂在自定义节点上的 head_spec_json / mylib_op_key
    // 属性一并消失；head spec 的唯一载体是 metadata 的 mylib_tasks_json（上面已逐键断言）。
    // 等价性证据：源 IR 的 ir_hash 与 plan_hash 不因导出形态改变（见 [export-mt] 打印）。

    // 位图声明：version/hash 来自编译结果，space 覆盖全部 value，键名固定
    const auto bitmap = metadata_json(m, "mylib_bitmap_json");
    DEBUG_ASSERT_TRUE(bitmap.is_object());
    if (bitmap.is_object()) {
        DEBUG_EXPECT_EQ(bitmap["space"].size(), ir.values.size());
        DEBUG_EXPECT_EQ(bitmap["version"].get<std::string>(), bitmap_version);
        DEBUG_EXPECT_EQ(bitmap["hash"].get<std::string>(), bitmap_version);
        DEBUG_EXPECT_TRUE(bitmap.contains("spaces"));
        std::cout << "[export-mt] bitmap=" << bitmap["version"].get<std::string>()
                  << " spaces=" << bitmap["space"].size() << std::endl;
    }

    // 确定性：两次导出字节一致
    const std::filesystem::path tmp2 =
        std::filesystem::temp_directory_path() / "mylib_t12_multitask_export2.onnx";
    std::filesystem::remove(tmp2, ec);
    auto ex2 = v3f::export_ir_to_onnx(ir, weights, tmp2, opts, nullptr);
    DEBUG_ASSERT_TRUE(ex2.ok());
    if (ex2.ok()) {
        const std::string a = read_bytes(tmp);
        const std::string b = read_bytes(tmp2);
        DEBUG_EXPECT_EQ(a.size(), b.size());
        DEBUG_EXPECT_TRUE(!a.empty() && a == b);
        std::cout << "[export-mt] export_bytes=" << a.size()
                  << " deterministic=" << ((a == b) ? 1 : 0) << std::endl;
    }

    keep_export(tmp, "multitask_export.onnx");
    std::filesystem::remove(tmp, ec);
    std::filesystem::remove(tmp2, ec);
}

// ── 3) 位图空间正向 + max_pool2d 本原语：plan.bitmap ← IR space，导出可读 ──────
DEBUG_TEST(export_multitask, bitmap_space_and_max_pool2d_single_onnx) {
    const v3r::Registry reg = make_registry();
    const v3::Ir ir = make_space_pool_ir();

    v3c::CompileOptions copts;
    copts.thread_budget = 4;
    auto plan = v3c::compile(ir, reg, copts);
    if (!plan.ok()) std::cout << "[export-space] compile-fail: " << plan.message() << std::endl;
    DEBUG_ASSERT_TRUE(plan.ok());
    if (!plan.ok()) return;
    const v3::ExecPlan& p = plan.value();
    DEBUG_EXPECT_EQ(p.nodes.size(), static_cast<std::size_t>(3));
    DEBUG_EXPECT_EQ(p.bitmap.entries.size(), p.nodes.size());

    // plan 位图空间逐节点 == IR 声明（channel / spatial / gemm）
    const std::map<std::string, v3::BitmapSpace> want_space = {
        {"n00", v3::BitmapSpace::channel},
        {"n01", v3::BitmapSpace::spatial},
        {"n02", v3::BitmapSpace::gemm},
    };
    std::size_t matched = 0;
    for (const auto& e : p.bitmap.entries) {
        const auto it = want_space.find(e.node);
        DEBUG_EXPECT_TRUE(it != want_space.end());
        if (it == want_space.end()) continue;
        if (e.space != it->second) {
            std::cout << "[export-space] plan space 不符: " << e.node
                      << " actual=" << v3::bitmap_space_name(e.space)
                      << " want=" << v3::bitmap_space_name(it->second) << std::endl;
        }
        DEBUG_EXPECT_TRUE(e.space == it->second);
        ++matched;
    }
    DEBUG_EXPECT_EQ(matched, static_cast<std::size_t>(3));
    std::cout << "[export-space] plan bitmap=" << p.bitmap_version
              << " entries=" << p.bitmap.entries.size() << std::endl;

    // 导出标注：space 取编译位图（node → 输出 value → space 名），非手写常量
    v3f::OnnxExportOptions opts;
    opts.input_dims = {1, 3, 32, 32};
    opts.rule_set_version = reg.rule_set_version();
    opts.bitmap_version = p.bitmap_version;
    opts.bitmap_hash = p.bitmap_version;
    std::map<std::string, std::string> node_out;
    for (const auto& n : ir.nodes) {
        if (!n.outputs.empty()) node_out[n.name] = n.outputs.begin()->second;
    }
    for (const auto& e : p.bitmap.entries) {
        const auto it = node_out.find(e.node);
        if (it != node_out.end()) {
            opts.bitmap_space[it->second] = v3::bitmap_space_name(e.space);
        }
    }
    DEBUG_EXPECT_EQ(opts.bitmap_space.size(), static_cast<std::size_t>(3));

    v3f::OnnxExportReport rep;
    const std::filesystem::path tmp =
        std::filesystem::temp_directory_path() / "mylib_t12_space_pool_export.onnx";
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    auto ex = v3f::export_ir_to_onnx(ir, make_space_pool_bundle(), tmp, opts, &rep);
    if (!ex.ok()) std::cout << "[export-space] export-fail: " << ex.message() << std::endl;
    DEBUG_ASSERT_TRUE(ex.ok());
    if (!ex.ok()) return;
    DEBUG_EXPECT_EQ(rep.nodes, static_cast<std::size_t>(3));
    DEBUG_EXPECT_EQ(rep.custom_nodes, static_cast<std::size_t>(0));
    DEBUG_EXPECT_EQ(rep.initializers, static_cast<std::size_t>(4));
    DEBUG_EXPECT_EQ(rep.elements, static_cast<std::size_t>(260));  // 216+8+32+4
    DEBUG_EXPECT_EQ(rep.outputs, static_cast<std::size_t>(1));

    auto parsed = pnn::parse_from_file(utf8_of(tmp));
    DEBUG_ASSERT_TRUE(parsed.ok());
    if (!parsed.ok()) return;
    const pnn::model& m = parsed.value();
    const ExportFacts f = inspect_export(m);
    DEBUG_EXPECT_EQ(f.nodes, static_cast<std::size_t>(3));
    DEBUG_EXPECT_EQ(f.init, static_cast<std::size_t>(4));
    DEBUG_EXPECT_EQ(f.init_elems, static_cast<std::size_t>(260));
    DEBUG_EXPECT_EQ(f.init_bad_dtype, static_cast<std::size_t>(0));

    // max_pool2d 本原语导出：标准域 MaxPool 节点 + kernel_shape/strides/pads/ceil_mode
    const pnn::node* pool = nullptr;
    for (const auto& n : m.graph->node) {
        if (n->op_type == "MaxPool" && n->domain.empty()) pool = n.get();
    }
    DEBUG_ASSERT_TRUE(pool != nullptr);
    if (pool) {
        const pnn::attribute* ks = pool->find_attribute("kernel_shape");
        const pnn::attribute* st = pool->find_attribute("strides");
        const pnn::attribute* pd = pool->find_attribute("pads");
        const pnn::attribute* ce = pool->find_attribute("ceil_mode");
        DEBUG_ASSERT_TRUE(ks != nullptr && st != nullptr && pd != nullptr && ce != nullptr);
        const std::vector<std::int64_t> want_ks = {2, 2};
        const std::vector<std::int64_t> want_pads = {0, 0, 0, 0};
        if (ks) DEBUG_EXPECT_TRUE(ks->ints == want_ks);
        if (st) DEBUG_EXPECT_TRUE(st->ints == want_ks);
        if (pd) DEBUG_EXPECT_TRUE(pd->ints == want_pads);
        if (ce) DEBUG_EXPECT_EQ(ce->i, std::int64_t{0});
        std::cout << "[export-space] maxpool node=" << pool->name
                  << " in=" << pool->input[0] << " out=" << pool->output[0] << std::endl;
    }

    // 标注协议：space 非空且值逐 value == plan 位图；spaces 汇总三类空间
    const auto bitmap = metadata_json(m, "mylib_bitmap_json");
    DEBUG_ASSERT_TRUE(bitmap.is_object());
    if (bitmap.is_object()) {
        const auto& space = bitmap["space"];
        DEBUG_EXPECT_EQ(space.size(), ir.values.size());
        DEBUG_EXPECT_TRUE(space.contains("v_n00"));
        DEBUG_EXPECT_TRUE(space.contains("v_n01"));
        DEBUG_EXPECT_TRUE(space.contains("v_n02"));
        if (space.contains("v_n00")) DEBUG_EXPECT_STREQ(space["v_n00"].get<std::string>().c_str(), "channel");
        if (space.contains("v_n01")) DEBUG_EXPECT_STREQ(space["v_n01"].get<std::string>().c_str(), "spatial");
        if (space.contains("v_n02")) DEBUG_EXPECT_STREQ(space["v_n02"].get<std::string>().c_str(), "gemm");
        // 逐 value 与 plan.bitmap.entries 的 space 一致（按 node → 输出 value 映射）
        for (const auto& e : p.bitmap.entries) {
            const auto it = node_out.find(e.node);
            if (it == node_out.end() || !space.contains(it->second)) continue;
            DEBUG_EXPECT_STREQ(space[it->second].get<std::string>().c_str(),
                               v3::bitmap_space_name(e.space));
        }
        const auto names = bitmap["spaces"];
        DEBUG_EXPECT_EQ(names.size(), static_cast<std::size_t>(3));
        std::set<std::string> ss;
        for (const auto& x : names) ss.insert(x.get<std::string>());
        for (const char* want : {"channel", "spatial", "gemm"}) {
            DEBUG_EXPECT_TRUE(ss.count(want) != 0);
        }
        DEBUG_EXPECT_FALSE(bitmap["version"].get<std::string>().empty());
        DEBUG_EXPECT_FALSE(bitmap["hash"].get<std::string>().empty());
        DEBUG_EXPECT_EQ(bitmap["version"].get<std::string>(), p.bitmap_version);
        std::cout << "[export-space] bitmap=" << bitmap["version"].get<std::string>()
                  << " spaces=" << names.size() << std::endl;
    }

    DEBUG_EXPECT_EQ(f.output_dims.size(), static_cast<std::size_t>(1));
    if (f.output_dims.size() == 1) {
        const std::vector<std::int64_t> want_dims = {1, 4, 16, 16};
        DEBUG_EXPECT_TRUE(f.output_dims[0] == want_dims);
    }

    keep_export(tmp, "space_maxpool_export.onnx");
    std::filesystem::remove(tmp, ec);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    const auto missing =
        test_assets::missing_assets({source_path(kOfficialRel)}, false);
    const int code = debug::test::run_all_tests();
    if (code != 0) return code;
    return test_assets::missing_assets_exit_code(missing);
}
