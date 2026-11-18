// test_onnx_roundtrip.cpp - V3 T5 门 5 v3 版：IR → ONNX → IR（图同构 + 权重逐位）
//
// 覆盖两种形态（方案 §6 T5 门 3）：
//   A) 单输出拼接：conv→bn→silu × 两分支 → Concat → 1 个输出；
//   B) 多输出：同一 backbone 的两个 silu 分支各为 graph.output（2 个输出）。
// 每种形态：
//   1) 造 IR + WeightBundle（非恒等 BN，避免识别侧恒等归一化）；
//   2) compile + bind_frontend_weights + 解释器执行（可执行性）；
//   3) export_ir_to_onnx（标准 ONNX：opset/initializer/I-O dims/metadata）；
//   4) 自家 parser 读回 → v3 matcher 导入（多输出导入路径）；
//   5) 图同构（节点/算子/参数/端口/outputs/ir_hash 全等）+ 权重逐位 memcmp==0；
//   6) 同一注册表重编译 plan_hash 相同。
//
// 资产无关（自造图，不依赖 res/）。导出件外部可加载性由独立脚本验证（非门禁，见 t5_v3_logs）。

#include "debug/test.hpp"

#include "AI/neural_network/registry/builtin_registry.h"

#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/exec_plan.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/frontend/frontend.h"
#include "AI/neural_network/v3/frontend/onnx/export_ir.h"
#include "AI/neural_network/v3/frontend/onnx/frontend_onnx.h"
#include "AI/neural_network/v3/frontend/weight_bind.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/ir/serialize.h"
#include "AI/neural_network/v3/registry/builtin_rules.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "AI/neural_network/v3/run/interpreter.h"
#include "parser/onnx/onnx_parser.h"

#include <algorithm>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <map>
#include <string>
#include <vector>

using namespace AI::neural_network;
namespace v3 = AI::neural_network::v3;
namespace v3c = AI::neural_network::v3::compile;
namespace v3f = AI::neural_network::v3::frontend;
namespace v3r = AI::neural_network::v3::registry;

namespace {

struct Edge {
    std::string in_port;
    std::string from;
};

void add_node(v3::Ir& ir, const std::string& name, const std::string& op,
              const std::vector<Edge>& ins, const std::string& out, const v3::Params& params) {
    v3::Node n;
    n.name = name;
    n.op_key = op;
    n.inputs.clear();
    for (const auto& e : ins) n.inputs[e.in_port] = e.from;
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

v3::Params conv_params(std::int64_t ic, std::int64_t oc, std::int64_t k) {
    v3::Params p;
    p["in_channels"] = ic;
    p["out_channels"] = oc;
    p["kernel_size"] = k;
    p["stride"] = std::int64_t{1};
    p["padding"] = std::int64_t{k == 1 ? 0 : 1};
    return p;
}

v3::Params bn_params(std::int64_t c) {
    v3::Params p;
    p["num_features"] = c;
    return p;
}

// 造 9 节点小图：conv1→bn1→silu1 后接两条 conv→bn→silu 分支。
// multi_output=false ⇒ 两分支 Concat（单输出拼接）；true ⇒ 两分支各自输出。
v3::Ir make_primitive_ir(bool multi_output) {
    v3::Ir ir;
    ir.name = multi_output ? "primitive_multi" : "primitive_concat";
    v3::Value in;
    in.name = "input";
    in.kind = v3::ValueKind::input;
    in.dtype = v3::DType::f32;
    in.layout = v3::Layout::nchw;
    ir.values.push_back(in);

    add_node(ir, "conv1", "conv2d", {{"input_00", "input"}}, "v_conv1", conv_params(3, 8, 3));
    add_node(ir, "bn1", "batch_norm", {{"input_00", "v_conv1"}}, "v_bn1", bn_params(8));
    add_node(ir, "silu1", "silu", {{"input_00", "v_bn1"}}, "v_silu1", {});
    add_node(ir, "conv2", "conv2d", {{"input_00", "v_silu1"}}, "v_conv2", conv_params(8, 4, 1));
    add_node(ir, "bn2", "batch_norm", {{"input_00", "v_conv2"}}, "v_bn2", bn_params(4));
    add_node(ir, "silu2", "silu", {{"input_00", "v_bn2"}}, "v_silu2", {});
    add_node(ir, "conv3", "conv2d", {{"input_00", "v_silu1"}}, "v_conv3", conv_params(8, 6, 1));
    add_node(ir, "bn3", "batch_norm", {{"input_00", "v_conv3"}}, "v_bn3", bn_params(6));
    add_node(ir, "silu3", "silu", {{"input_00", "v_bn3"}}, "v_silu3", {});
    if (multi_output) {
        ir.outputs = {"v_silu2", "v_silu3"};
    } else {
        v3::Params cat;
        cat["dim"] = std::int64_t{1};
        add_node(ir, "concat", "concat",
                 {{"input_00", "v_silu2"}, {"input_01", "v_silu3"}}, "v_concat", cat);
        ir.outputs = {"v_concat"};
    }
    ir.rebuild_connectivity();
    return ir;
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

v3f::WeightBundle make_bundle() {
    v3f::WeightBundle b;
    auto add = [&b](const std::string& node,
                    std::vector<v3f::WeightTensor> params,
                    std::vector<v3f::WeightTensor> mean = {},
                    std::vector<v3f::WeightTensor> var = {}) {
        v3f::NodeWeights nw;
        nw.node = node;
        nw.params = std::move(params);
        nw.running_mean = std::move(mean);
        nw.running_var = std::move(var);
        b.nodes.push_back(std::move(nw));
    };
    add("conv1", {make_w({8, 3 * 3 * 3}, 1, 0.02f), make_w({8}, 2, 0.01f)});
    add("bn1", {make_w({8}, 3, 0.5f), make_w({8}, 4, 0.4f)}, {make_w({8}, 5, 0.3f)},
        {make_w({8}, 6, 0.6f)});
    add("silu1", {});
    add("conv2", {make_w({4, 8}, 7, 0.02f), make_w({4}, 8, 0.01f)});
    add("bn2", {make_w({4}, 9, 0.5f), make_w({4}, 10, 0.4f)}, {make_w({4}, 11, 0.3f)},
        {make_w({4}, 12, 0.6f)});
    add("silu2", {});
    add("conv3", {make_w({6, 8}, 13, 0.02f), make_w({6}, 14, 0.01f)});
    add("bn3", {make_w({6}, 15, 0.5f), make_w({6}, 16, 0.4f)}, {make_w({6}, 17, 0.3f)},
        {make_w({6}, 18, 0.6f)});
    add("silu3", {});
    add("concat", {});  // 单输出拼接形态的 concat 节点无权重
    return b;
}

v3r::Registry make_registry() {
    ::AI::neural_network::ensure_built_in_registered();
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3r::ensure_builtin_onnx_rules(reg);
    return reg;
}

bool params_equal(const v3::Params& a, const v3::Params& b) {
    return a == b;
}

std::size_t count_weight_mismatch(const v3f::WeightBundle& a, const v3f::WeightBundle& b) {
    std::size_t fail = 0;
    if (a.nodes.size() != b.nodes.size()) return 1;
    for (std::size_t i = 0; i < a.nodes.size(); ++i) {
        const auto& x = a.nodes[i];
        const auto& y = b.nodes[i];
        if (x.node != y.node || x.params.size() != y.params.size() ||
            x.running_mean.size() != y.running_mean.size() ||
            x.running_var.size() != y.running_var.size()) {
            ++fail;
            continue;
        }
        auto cmp = [&fail](const std::vector<v3f::WeightTensor>& p,
                           const std::vector<v3f::WeightTensor>& q) {
            for (std::size_t k = 0; k < p.size(); ++k) {
                if (p[k].shape != q[k].shape || p[k].values.size() != q[k].values.size()) {
                    ++fail;
                    continue;
                }
                if (!p[k].values.empty() &&
                    std::memcmp(p[k].values.data(), q[k].values.data(),
                                p[k].values.size() * sizeof(float)) != 0) {
                    ++fail;
                }
            }
        };
        cmp(x.params, y.params);
        cmp(x.running_mean, y.running_mean);
        cmp(x.running_var, y.running_var);
    }
    return fail;
}

// 按 canonical 名重排 WeightBundle（导出包以 IR 原始节点名为键；比较用 canonical 名）
v3f::WeightBundle rebind_bundle(const v3f::WeightBundle& src,
                                const v3f::CanonicalMap& cm) {
    v3f::WeightBundle out;
    for (const auto& nw : src.nodes) {
        auto it = cm.source_node.find(nw.node);
        if (it == cm.source_node.end()) continue;
        v3f::NodeWeights n = nw;
        n.node = it->second;
        out.nodes.push_back(std::move(n));
    }
    std::sort(out.nodes.begin(), out.nodes.end(),
              [](const auto& a, const auto& b) { return a.node < b.node; });
    return out;
}

}  // namespace

// ── A) 单输出拼接形态：IR→ONNX→IR 同构 + 权重逐位 + 可执行 + plan 同 hash ────
DEBUG_TEST(roundtrip, single_output_concat_form) {
    const v3r::Registry reg = make_registry();
    v3::Ir ir = make_primitive_ir(false);
    const v3f::WeightBundle bundle = make_bundle();

    // 规范形（导出前的 IR 与导入后的 IR 都以 canonical 名比较）
    v3::Ir canonical = ir;
    auto cm = v3f::canonicalize_ir(canonical);
    DEBUG_ASSERT_TRUE(cm.ok());

    // 可执行性：compile（canonical IR ⇒ plan_hash 与导入后可比）+ bind + 解释器
    auto plan_r = v3c::compile(canonical, reg, {});
    DEBUG_ASSERT_TRUE(plan_r.ok());
    v3::ExecPlan plan = std::move(plan_r).value();
    const v3f::WeightBundle want = rebind_bundle(bundle, cm.value());
    auto bind = v3f::bind_frontend_weights(plan, want);
    if (!bind.ok()) std::cout << "[roundtrip-concat] bind-fail: " << bind.message() << std::endl;
    DEBUG_ASSERT_TRUE(bind.ok());
    v3::run::Interpreter interp(plan);
    Tensor input({1, 3, 8, 8});
    for (std::size_t i = 0; i < input.size(); ++i) {
        input.values()[i] = 0.03f * static_cast<float>(i % 17) - 0.25f;
    }
    auto exec = interp.forward({input});
    DEBUG_ASSERT_TRUE(exec.ok());
    std::cout << "[roundtrip-concat] exec outputs=" << exec.value().size()
              << " dims=" << exec.value()[0].shape()[1] << "x" << exec.value()[0].shape()[2]
              << std::endl;

    const std::filesystem::path tmp =
        std::filesystem::temp_directory_path() / "mylib_v3_roundtrip_concat.onnx";
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    v3f::OnnxExportOptions opts;
    opts.input_dims = {1, 3, 8, 8};
    opts.rule_set_version = reg.rule_set_version();
    v3f::OnnxExportReport rep;
    auto ex = v3f::export_ir_to_onnx(ir, bundle, tmp, opts, &rep);
    DEBUG_ASSERT_TRUE(ex.ok());
    std::cout << "[roundtrip-concat] export nodes=" << rep.nodes
              << " init=" << rep.initializers << " elems=" << rep.elements
              << " outputs=" << rep.outputs << std::endl;
    DEBUG_EXPECT_EQ(rep.outputs, static_cast<std::size_t>(1));

    // 自家 parser 读回 → v3 matcher 导入
    const std::u8string u8 = tmp.u8string();
    const std::string utf8(reinterpret_cast<const char*>(u8.data()), u8.size());
    auto parsed = parser::onnx::parse_from_file(utf8);
    DEBUG_ASSERT_TRUE(parsed.ok());
    DEBUG_EXPECT_TRUE(parsed.value().get_metadata("mylib_ir_hash") != nullptr);
    auto back = v3f::lower_onnx_model(parsed.value(), &reg);
    DEBUG_ASSERT_TRUE(back.ok());
    const v3::Ir& ir2 = back.value().ir;

    // P2 metadata 口径：mylib_ir_hash == **导入后 canonical IR hash**（消费方可直接校验），
    // mylib_source_ir_hash == 调用方传入 IR（这里未 canonicalize）的哈希，用于溯源。
    {
        const std::string* meta_ir = parsed.value().get_metadata("mylib_ir_hash");
        const std::string* meta_src = parsed.value().get_metadata("mylib_source_ir_hash");
        DEBUG_ASSERT_TRUE(meta_ir != nullptr);
        DEBUG_ASSERT_TRUE(meta_src != nullptr);
        std::cout << "[roundtrip-concat] meta_ir_hash=" << (meta_ir ? *meta_ir : "<null>")
                  << " imported_ir_hash=" << v3::ir_hash(ir2)
                  << " meta_source_ir_hash=" << (meta_src ? *meta_src : "<null>")
                  << " source_ir_hash=" << v3::ir_hash(ir) << std::endl;
        if (meta_ir) DEBUG_EXPECT_STREQ(meta_ir->c_str(), v3::ir_hash(ir2).c_str());
        if (meta_src) DEBUG_EXPECT_STREQ(meta_src->c_str(), v3::ir_hash(ir).c_str());
        DEBUG_EXPECT_STREQ(rep.ir_hash.c_str(), v3::ir_hash(ir2).c_str());
    }

    // 图同构：节点数/算子/参数/端口/outputs/ir_hash
    DEBUG_EXPECT_EQ(ir2.nodes.size(), canonical.nodes.size());
    DEBUG_EXPECT_EQ(ir2.outputs.size(), canonical.outputs.size());
    std::size_t diff = 0;
    for (std::size_t i = 0; i < std::min(ir2.nodes.size(), canonical.nodes.size()); ++i) {
        const auto& a = canonical.nodes[i];
        const auto& b = ir2.nodes[i];
        if (a.name != b.name || a.op_key != b.op_key || a.inputs != b.inputs ||
            a.outputs != b.outputs || !params_equal(a.params, b.params)) {
            ++diff;
            std::cout << "[roundtrip-concat] node diff " << a.name << " vs " << b.name
                      << std::endl;
        }
    }
    std::cout << "[roundtrip-concat] graph_diff=" << diff
              << " ir_hash_a=" << v3::ir_hash(canonical)
              << " ir_hash_b=" << v3::ir_hash(ir2) << std::endl;
    DEBUG_EXPECT_EQ(diff, static_cast<std::size_t>(0));
    DEBUG_EXPECT_STREQ(v3::ir_hash(canonical).c_str(), v3::ir_hash(ir2).c_str());

    // 权重逐位：原始包按 canonical 名重绑 vs 导入包
    const std::size_t wdiff = count_weight_mismatch(want, back.value().weights);
    std::cout << "[roundtrip-concat] weight tensors=" << want.tensor_count()
              << " elems=" << want.element_count() << " mismatch=" << wdiff << std::endl;
    DEBUG_EXPECT_EQ(wdiff, static_cast<std::size_t>(0));

    // 同一注册表重编译：plan_hash 相同
    auto plan2 = v3c::compile(ir2, reg, {});
    DEBUG_ASSERT_TRUE(plan2.ok());
    DEBUG_EXPECT_STREQ(plan2.value().plan_hash().c_str(), plan.plan_hash().c_str());

    if (std::getenv("MYLIB_T5_KEEP_EXPORT") != nullptr) {
        std::error_code cec;
        std::filesystem::create_directories("t5_v3_logs", cec);
        std::filesystem::copy_file(tmp, "t5_v3_logs/export_concat.onnx",
                                   std::filesystem::copy_options::overwrite_existing, cec);
    }
    // T12 收口：把当前二进制的导出件重导到新证据目录（T5 的 export_*.onnx 是
    // schema=1 时代文件，metadata 口径已过期，见 t12_v3_logs/evidence_summary.md）。
    if (const char* dir = std::getenv("MYLIB_T12_EXPORT_DIR")) {
        std::error_code cec;
        std::filesystem::create_directories(dir, cec);
        std::filesystem::copy_file(tmp, std::filesystem::path(dir) / "roundtrip_concat.onnx",
                                   std::filesystem::copy_options::overwrite_existing, cec);
    }
    std::filesystem::remove(tmp, ec);
}

// ── B) 多输出形态：两个输出张量，round-trip 同构 + 权重逐位 ────────────────────
DEBUG_TEST(roundtrip, multi_output_form) {
    const v3r::Registry reg = make_registry();
    v3::Ir ir = make_primitive_ir(true);
    const v3f::WeightBundle bundle = make_bundle();

    v3::Ir canonical = ir;
    auto cm = v3f::canonicalize_ir(canonical);
    DEBUG_ASSERT_TRUE(cm.ok());
    DEBUG_EXPECT_EQ(canonical.outputs.size(), static_cast<std::size_t>(2));

    const std::filesystem::path tmp =
        std::filesystem::temp_directory_path() / "mylib_v3_roundtrip_multi.onnx";
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    v3f::OnnxExportOptions opts;
    opts.input_dims = {1, 3, 8, 8};
    opts.rule_set_version = reg.rule_set_version();
    v3f::OnnxExportReport rep;
    auto ex = v3f::export_ir_to_onnx(ir, bundle, tmp, opts, &rep);
    DEBUG_ASSERT_TRUE(ex.ok());
    std::cout << "[roundtrip-multi] export outputs=" << rep.outputs
              << " nodes=" << rep.nodes << std::endl;
    DEBUG_EXPECT_EQ(rep.outputs, static_cast<std::size_t>(2));

    const std::u8string u8 = tmp.u8string();
    const std::string utf8(reinterpret_cast<const char*>(u8.data()), u8.size());
    auto parsed = parser::onnx::parse_from_file(utf8);
    DEBUG_ASSERT_TRUE(parsed.ok());
    DEBUG_EXPECT_EQ(parsed.value().graph->output.size(), static_cast<std::size_t>(2));
    auto back = v3f::lower_onnx_model(parsed.value(), &reg);
    DEBUG_ASSERT_TRUE(back.ok());
    const v3::Ir& ir2 = back.value().ir;
    DEBUG_EXPECT_EQ(ir2.outputs.size(), static_cast<std::size_t>(2));
    // P2 metadata 口径（多输出形态同断言）
    {
        const std::string* meta_ir = parsed.value().get_metadata("mylib_ir_hash");
        const std::string* meta_src = parsed.value().get_metadata("mylib_source_ir_hash");
        DEBUG_ASSERT_TRUE(meta_ir != nullptr);
        DEBUG_ASSERT_TRUE(meta_src != nullptr);
        std::cout << "[roundtrip-multi] meta_ir_hash=" << (meta_ir ? *meta_ir : "<null>")
                  << " imported_ir_hash=" << v3::ir_hash(ir2) << std::endl;
        if (meta_ir) DEBUG_EXPECT_STREQ(meta_ir->c_str(), v3::ir_hash(ir2).c_str());
        if (meta_src) DEBUG_EXPECT_STREQ(meta_src->c_str(), v3::ir_hash(ir).c_str());
    }
    DEBUG_EXPECT_EQ(ir2.nodes.size(), canonical.nodes.size());
    std::size_t diff = 0;
    for (std::size_t i = 0; i < std::min(ir2.nodes.size(), canonical.nodes.size()); ++i) {
        const auto& a = canonical.nodes[i];
        const auto& b = ir2.nodes[i];
        if (a.name != b.name || a.op_key != b.op_key || a.inputs != b.inputs ||
            a.outputs != b.outputs || !params_equal(a.params, b.params)) {
            ++diff;
        }
    }
    std::cout << "[roundtrip-multi] graph_diff=" << diff
              << " ir_hash_a=" << v3::ir_hash(canonical)
              << " ir_hash_b=" << v3::ir_hash(ir2) << std::endl;
    DEBUG_EXPECT_EQ(diff, static_cast<std::size_t>(0));
    DEBUG_EXPECT_STREQ(v3::ir_hash(canonical).c_str(), v3::ir_hash(ir2).c_str());

    const v3f::WeightBundle want = rebind_bundle(bundle, cm.value());
    const std::size_t wdiff = count_weight_mismatch(want, back.value().weights);
    std::cout << "[roundtrip-multi] weight tensors=" << want.tensor_count()
              << " elems=" << want.element_count() << " mismatch=" << wdiff << std::endl;
    DEBUG_EXPECT_EQ(wdiff, static_cast<std::size_t>(0));

    auto plan = v3c::compile(canonical, reg, {});
    auto plan2 = v3c::compile(ir2, reg, {});
    DEBUG_ASSERT_TRUE(plan.ok() && plan2.ok());
    DEBUG_EXPECT_STREQ(plan.value().plan_hash().c_str(), plan2.value().plan_hash().c_str());

    if (std::getenv("MYLIB_T5_KEEP_EXPORT") != nullptr) {
        std::error_code cec;
        std::filesystem::create_directories("t5_v3_logs", cec);
        std::filesystem::copy_file(tmp, "t5_v3_logs/export_multi.onnx",
                                   std::filesystem::copy_options::overwrite_existing, cec);
    }
    if (const char* dir = std::getenv("MYLIB_T12_EXPORT_DIR")) {
        std::error_code cec;
        std::filesystem::create_directories(dir, cec);
        std::filesystem::copy_file(tmp, std::filesystem::path(dir) / "roundtrip_multi.onnx",
                                   std::filesystem::copy_options::overwrite_existing, cec);
    }
    std::filesystem::remove(tmp, ec);
}

// ── C) 导出支持面正反例（P2；T12 契约对齐）：本原语导出成功；支持面外算子/多输入
//      确定性拒绝 V3C1030。T12 起复合算子（c2f/sppf/detect_head）改为自定义域节点
//      导出（正向取证见 test_onnx_export_multitask），故 V3C1030 负控改用支持面外算子
//      `nms`（导出侧与 matcher 允许集合同一「不猜」口径）。 ─────────────────────
DEBUG_TEST(roundtrip, export_surface_rejections_v3c1030) {
    const v3r::Registry reg = make_registry();
    const v3f::WeightBundle bundle = make_bundle();

    // 正例：本原语集合（conv2d/batch_norm/silu/concat）可导出（门 5 的导出半程）
    {
        v3::Ir ir = make_primitive_ir(false);
        const std::filesystem::path tmp =
            std::filesystem::temp_directory_path() / "mylib_v3_export_positive.onnx";
        std::error_code ec;
        std::filesystem::remove(tmp, ec);
        v3f::OnnxExportOptions opts;
        opts.input_dims = {1, 3, 8, 8};
        opts.rule_set_version = reg.rule_set_version();
        v3f::OnnxExportReport rep;
        auto ex = v3f::export_ir_to_onnx(ir, bundle, tmp, opts, &rep);
        if (!ex.ok()) std::cout << "[export-positive] " << ex.message() << std::endl;
        DEBUG_ASSERT_TRUE(ex.ok());
        DEBUG_EXPECT_EQ(rep.outputs, static_cast<std::size_t>(1));
        DEBUG_EXPECT_TRUE(rep.nodes > 0);
        DEBUG_EXPECT_TRUE(std::filesystem::exists(tmp));
        std::filesystem::remove(tmp, ec);
    }

    // 反例 1：支持面外算子（nms；复合算子自 T12 起以自定义域节点导出）⇒
    //         V3C1030 + 未支持节点清单
    {
        v3::Ir ir;
        ir.name = "unsupported_op";
        v3::Value in;
        in.name = "input";
        in.kind = v3::ValueKind::input;
        ir.values.push_back(in);
        v3::Params nms;
        nms["iou_threshold"] = 0.45;
        add_node(ir, "nms_1", "nms", {{"input_00", "input"}}, "v_nms", nms);
        ir.outputs = {"v_nms"};

        const std::filesystem::path tmp =
            std::filesystem::temp_directory_path() / "mylib_v3_export_unsupported.onnx";
        std::error_code ec;
        std::filesystem::remove(tmp, ec);
        v3f::OnnxExportOptions opts;
        v3f::OnnxExportReport rep;
        auto ex = v3f::export_ir_to_onnx(ir, bundle, tmp, opts, &rep);
        std::cout << "[export-unsupported] ok=" << (ex.ok() ? 1 : 0)
                  << " msg=" << ex.message() << std::endl;
        DEBUG_EXPECT_FALSE(ex.ok());
        if (!ex.ok()) {
            DEBUG_EXPECT_TRUE(ex.message().find("V3C1030") != std::string::npos);
            DEBUG_EXPECT_TRUE(ex.message().find("nms_1(nms)") != std::string::npos);
        }
        DEBUG_EXPECT_FALSE(std::filesystem::exists(tmp));
        std::filesystem::remove(tmp, ec);
    }

    // 反例 2：多图输入 ⇒ V3C1030（导出侧仍是单输入支持面；导入侧多输入见 matcher 用例）
    {
        v3::Ir ir = make_primitive_ir(false);
        v3::Value second;
        second.name = "input_1";
        second.kind = v3::ValueKind::input;
        ir.values.push_back(second);
        const std::filesystem::path tmp =
            std::filesystem::temp_directory_path() / "mylib_v3_export_two_inputs.onnx";
        std::error_code ec;
        std::filesystem::remove(tmp, ec);
        v3f::OnnxExportOptions opts;
        v3f::OnnxExportReport rep;
        auto ex = v3f::export_ir_to_onnx(ir, bundle, tmp, opts, &rep);
        std::cout << "[export-two-inputs] msg=" << ex.message() << std::endl;
        DEBUG_EXPECT_FALSE(ex.ok());
        if (!ex.ok()) {
            DEBUG_EXPECT_TRUE(ex.message().find("V3C1030") != std::string::npos);
            DEBUG_EXPECT_TRUE(ex.message().find("图输入数 2") != std::string::npos);
        }
        std::filesystem::remove(tmp, ec);
    }
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
