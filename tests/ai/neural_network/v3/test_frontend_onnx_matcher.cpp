// test_frontend_onnx_matcher.cpp - V3 T5 A 项：v3 规则驱动 matcher（不委托 v1 识别器）
//
// 覆盖：
//   - 正例：官方 yolov8n-office.onnx 由 v3 matcher 独立识别（37 节点 / 262 源节点全消费），
//     与 T3 基线一致；前端源码不再引用 ultralytics_recognizer（grep 证据在 t5_v3_logs）；
//   - 规则参与匹配：把 c2f 规则 pattern 里的 "Split" 去掉后，同一官方模型确定性拒绝，
//     错误消息指出「pattern 缺少标准算子 Split」——pattern 不是存在性装饰；
//   - 规则快照含 matcher/expander 实现键 ⇒ RuleSetVersion 可区分；
//   - 缺规则 ⇒ V3C1022；识别失败 ⇒ V3C1021 + 未识别节点清单（沿用 T3 失败口径）；
//   - 多输入（T5 修复轮 P1）：两图输入各喂一个源节点 ⇒ IR 恰好两个图输入、名字（源名映射）
//     与顺序正确、边绑定正确、可执行；同一图输入喂两个源节点 ⇒ IR 恰好一个图输入（去重）
//     且执行结果与「直接构造的同构 IR」逐位一致；
//   - detect_head 多输出：整体形态识别不成立 ⇒ 确定性 V3C1021 + 清单（不静默拆张量）。
//
// 资产：examples/yolov8_demo/res/models/yolov8n-office/yolov8n-office.onnx（缺失 ⇒ 77）。

#include "debug/test.hpp"
#include "../asset_skip.h"

#include "AI/neural_network/core/config.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/exec_plan.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/frontend/onnx/frontend_onnx.h"
#include "AI/neural_network/v3/frontend/onnx/matcher.h"
#include "AI/neural_network/v3/frontend/weight_bind.h"
#include "AI/neural_network/v3/ir/serialize.h"
#include "AI/neural_network/v3/registry/builtin_rules.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "AI/neural_network/v3/run/interpreter.h"

#include "parser/onnx/onnx_parser.h"
#include "parser/onnx/onnx_writer.h"

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

using namespace AI::neural_network;
namespace v3 = AI::neural_network::v3;
namespace v3f = AI::neural_network::v3::frontend;
namespace v3r = AI::neural_network::v3::registry;
namespace v3c = AI::neural_network::v3::compile;
namespace pnn = parser::onnx;

namespace {

std::string official_onnx_path() {
    return std::string(SOURCE_DIR) +
           "/examples/yolov8_demo/res/models/yolov8n-office/yolov8n-office.onnx";
}

// 与 builtin_rules 同源的规则表，但 c2f 的 pattern 故意缺 "Split"
void register_rules_broken_c2f(v3r::Registry& reg) {
    auto add = [&reg](const char* name, const char* op,
                      std::vector<std::string> pattern, bool drop_split) {
        v3r::OnnxRuleDesc d;
        d.name = name;
        d.internal_op = op;
        if (drop_split) {
            std::vector<std::string> keep;
            for (const auto& p : pattern) {
                if (p != "Split") keep.push_back(p);
            }
            d.pattern = std::move(keep);
        } else {
            d.pattern = std::move(pattern);
        }
        d.matcher = std::string("v3.match.") + op;
        d.expander = std::string("v3.expand.") + op;
        (void)reg.register_onnx_rule(std::move(d));
    };
    add("onnx_conv2d", "conv2d", {"Conv"}, false);
    add("onnx_batch_norm", "batch_norm", {"BatchNormalization"}, false);
    add("onnx_silu", "silu", {"Sigmoid", "Mul"}, false);
    add("onnx_concat", "concat", {"Concat"}, false);
    add("onnx_upsample", "upsample", {"Resize"}, false);
    add("onnx_c2f", "c2f",
        {"Conv", "BatchNormalization", "Sigmoid", "Mul", "Split", "Concat", "Add"}, true);
    add("onnx_sppf", "sppf",
        {"Conv", "BatchNormalization", "Sigmoid", "Mul", "MaxPool", "Concat"}, false);
    add("onnx_detect_head", "detect_head",
        {"Conv", "Sigmoid", "Concat", "Reshape", "Transpose", "Softmax"}, false);
}

// ── 合成 ONNX 夹具（只测试侧落盘；前端只读）─────────────────────────────────
pnn::value_info synth_io(const std::string& name, std::vector<int64_t> dims) {
    pnn::value_info v;
    v.name = name;
    v.type = std::make_shared<pnn::type_proto>();
    v.type->tensor = std::make_shared<pnn::type_tensor>();
    v.type->tensor->elem_type = static_cast<int32_t>(pnn::data_type::float_);
    for (int64_t d : dims) {
        pnn::shape_dimension sd;
        sd.dim_value = d;
        sd.dim_value_set = true;
        v.type->tensor->shape.dim.push_back(std::move(sd));
    }
    return v;
}

pnn::model synth_model() {
    pnn::model m;
    m.ir_version = 7;
    m.ir_version_set = true;
    pnn::operator_set_id op;
    op.domain = "";
    op.version = 13;
    op.version_set = true;
    m.opset_import.push_back(op);
    m.graph = std::make_shared<pnn::graph>();
    m.graph->name = "synth_multi_input";
    return m;
}

std::shared_ptr<pnn::node> synth_node(const std::string& name, const std::string& op,
                                      std::vector<std::string> in,
                                      std::vector<std::string> out) {
    auto n = std::make_shared<pnn::node>();
    n->name = name;
    n->op_type = op;
    n->input = std::move(in);
    n->output = std::move(out);
    return n;
}

void synth_init(pnn::graph& g, const std::string& name, std::vector<int64_t> dims,
                std::vector<float> values) {
    pnn::tensor t;
    t.name = name;
    t.dims = std::move(dims);
    t.data_type = static_cast<int32_t>(pnn::data_type::float_);
    t.float_data = std::move(values);
    g.initializer.push_back(std::move(t));
}

std::vector<float> synth_values(std::size_t n, float base, std::size_t seed) {
    std::vector<float> v(n);
    for (std::size_t i = 0; i < n; ++i) {
        v[i] = base * static_cast<float>((seed + i * 3) % 17) - base * 8.0f;
    }
    return v;
}

// 一条 CBS 链：输入张量 → Conv(1×1) → BatchNormalization(恒等) → Sigmoid/Mul。
// 返回 SiLU 输出张量名（= CBS 输出）。
std::string synth_add_cbs(pnn::graph& g, const std::string& in, const std::string& tag,
                          int64_t ic, int64_t oc) {
    const std::string w = tag + ".w";
    const std::string b = tag + ".b";
    const std::string ga = tag + ".gamma";
    const std::string be = tag + ".beta";
    const std::string mu = tag + ".mean";
    const std::string va = tag + ".var";
    synth_init(g, w, {oc, ic, 1, 1}, synth_values(static_cast<std::size_t>(oc * ic), 0.02f, 3));
    synth_init(g, b, {oc}, synth_values(static_cast<std::size_t>(oc), 0.01f, 1));
    synth_init(g, ga, {oc}, std::vector<float>(static_cast<std::size_t>(oc), 1.0f));
    synth_init(g, be, {oc}, std::vector<float>(static_cast<std::size_t>(oc), 0.0f));
    synth_init(g, mu, {oc}, std::vector<float>(static_cast<std::size_t>(oc), 0.0f));
    synth_init(g, va, {oc}, std::vector<float>(static_cast<std::size_t>(oc), 1.0f));
    const std::string t_conv = tag + "/conv_out";
    const std::string t_bn = tag + "/bn_out";
    const std::string t_sig = tag + "/sig_out";
    const std::string t_mul = tag + "/silu_out";
    g.node.push_back(synth_node(tag + "/conv", "Conv", {in, w, b}, {t_conv}));
    g.node.push_back(synth_node(tag + "/bn", "BatchNormalization",
                                {t_conv, ga, be, mu, va}, {t_bn}));
    g.node.push_back(synth_node(tag + "/sigmoid", "Sigmoid", {t_bn}, {t_sig}));
    g.node.push_back(synth_node(tag + "/mul", "Mul", {t_bn, t_sig}, {t_mul}));
    return t_mul;
}

std::filesystem::path synth_write(const pnn::model& m, const char* tag) {
    const auto stamp = static_cast<unsigned long long>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() /
        ("t5_matcher_" + std::string(tag) + "_" + std::to_string(stamp) + ".onnx");
    auto w = pnn::to_file(m, path.string());
    DEBUG_ASSERT_TRUE(w.ok());
    return path;
}

// ── 手造同构 IR（与合成 ONNX 图同拓扑）：执行对拍的参照臂 ────────────────────
void ir_input(v3::Ir& ir, const std::string& name) {
    v3::Value v;
    v.name = name;
    v.kind = v3::ValueKind::input;
    v.dtype = v3::DType::f32;
    v.layout = v3::Layout::nchw;
    ir.values.push_back(std::move(v));
}

void ir_add_node(v3::Ir& ir, const std::string& name, const std::string& op,
                 const std::string& in_port_value, const std::string& out,
                 const v3::Params& params) {
    v3::Node n;
    n.name = name;
    n.op_key = op;
    n.version = 1;
    n.inputs["input_00"] = in_port_value;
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

v3::Params ir_conv_params(std::int64_t ic, std::int64_t oc) {
    v3::Params p;
    p["in_channels"] = ic;
    p["out_channels"] = oc;
    p["kernel_size"] = std::int64_t{1};
    p["stride"] = std::int64_t{1};
    p["padding"] = std::int64_t{0};
    return p;
}

std::string ir_add_cbs(v3::Ir& ir, const std::string& tag, std::int64_t ic,
                       std::int64_t oc, const std::string& in_value) {
    ir_add_node(ir, tag + "_conv", "conv2d", in_value, "v_" + tag + "_conv",
                ir_conv_params(ic, oc));
    v3::Params bn;
    bn["num_features"] = oc;
    ir_add_node(ir, tag + "_bn", "batch_norm", "v_" + tag + "_conv",
                "v_" + tag + "_bn", bn);
    ir_add_node(ir, tag + "_silu", "silu", "v_" + tag + "_bn", "v_" + tag + "_silu", {});
    return "v_" + tag + "_silu";
}

void ir_add_concat(v3::Ir& ir, const std::string& a, const std::string& b,
                   const std::string& out) {
    v3::Node n;
    n.name = "concat";
    n.op_key = "concat";
    n.version = 1;
    n.inputs["input_00"] = a;
    n.inputs["input_01"] = b;
    n.outputs["output_00"] = out;
    n.params["dim"] = std::int64_t{1};
    ir.nodes.push_back(std::move(n));
    v3::Value v;
    v.name = out;
    v.kind = v3::ValueKind::activation;
    v.producer = "concat";
    ir.values.push_back(std::move(v));
}

// 两图输入：in_a → CBS(8ch)，in_b → CBS(6ch)，Concat ⇒ [1,14,H,W]
v3::Ir make_ir_two_inputs() {
    v3::Ir ir;
    ir.name = "two_inputs";
    ir_input(ir, "in_a");
    ir_input(ir, "in_b");
    const std::string a = ir_add_cbs(ir, "a1", 3, 8, "in_a");
    const std::string b = ir_add_cbs(ir, "b1", 3, 6, "in_b");
    ir_add_concat(ir, a, b, "v_y");
    ir.outputs = {"v_y"};
    ir.rebuild_connectivity();
    return ir;
}

// 一个图输入喂两个源节点：in_x → CBS(8ch) 与 in_x → CBS(6ch)，Concat
v3::Ir make_ir_shared_input() {
    v3::Ir ir;
    ir.name = "shared_input";
    ir_input(ir, "in_x");
    const std::string a = ir_add_cbs(ir, "c1", 3, 8, "in_x");
    const std::string b = ir_add_cbs(ir, "c2", 3, 6, "in_x");
    ir_add_concat(ir, a, b, "v_y");
    ir.outputs = {"v_y"};
    ir.rebuild_connectivity();
    return ir;
}

v3r::Registry make_full_registry() {
    ::AI::neural_network::ensure_built_in_registered();   // v1 算子工厂（编译/执行用）
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3r::ensure_builtin_onnx_rules(reg);
    return reg;
}

pnn::attribute synth_attr_int(const std::string& name, int64_t v) {
    pnn::attribute a;
    a.name = name;
    a.type = static_cast<int32_t>(pnn::attribute_type::int_);
    a.i = v;
    return a;
}

// canonical IR 中「out_channels == oc 的 conv2d 节点」的 input_00 绑定（边绑定断言用）
std::string conv_input_value(const v3::Ir& ir, int64_t oc) {
    for (const auto& n : ir.nodes) {
        if (n.op_key != "conv2d") continue;
        auto it = n.params.find("out_channels");
        if (it == n.params.end()) continue;
        const auto* v = std::get_if<std::int64_t>(&it->second);
        if (!v || *v != oc) continue;
        auto pin = n.inputs.find("input_00");
        return pin == n.inputs.end() ? std::string() : pin->second;
    }
    return std::string();
}

// 编译 + 绑定导入权重 + 解释器执行（执行对拍臂）
mylib::result<std::vector<Tensor>> exec_with_weights(const v3::Ir& ir,
                                                     const v3r::Registry& reg,
                                                     const v3f::WeightBundle& weights,
                                                     const std::vector<Tensor>& inputs) {
    auto plan = v3c::compile(ir, reg, {});
    if (!plan.ok()) {
        return mylib::result<std::vector<Tensor>>::failure(plan.error(), plan.message());
    }
    auto bound = v3f::bind_frontend_weights(plan.value(), weights);
    if (!bound.ok()) {
        return mylib::result<std::vector<Tensor>>::failure(bound.error(), bound.message());
    }
    v3::run::Interpreter interp(plan.value());
    return interp.forward(inputs);
}

}  // namespace

// ── 1) 正例：v3 matcher 独立识别官方模型 + 规则快照含 matcher/expander 键 ──────
DEBUG_TEST(matcher, recognizes_official_model_via_rules) {
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3r::ensure_builtin_onnx_rules(reg);
    const std::string snap = reg.snapshot();
    DEBUG_EXPECT_TRUE(snap.find("v3.match.c2f") != std::string::npos);
    DEBUG_EXPECT_TRUE(snap.find("v3.expand.detect_head") != std::string::npos);

    v3f::FrontendDiagnostics diag;
    auto r = v3f::lower_onnx_file(
        test_assets::fs_path_utf8(official_onnx_path()), &reg, &diag);
    if (!r.ok()) {
        std::cout << "[matcher] official-fail: " << r.message() << std::endl;
    }
    DEBUG_ASSERT_TRUE(r.ok());
    std::cout << "[matcher] nodes=" << r.value().ir.nodes.size()
              << " source_nodes=" << diag.source_nodes
              << " consumed=" << diag.consumed_nodes
              << " unrecognized=" << diag.unrecognized.size() << std::endl;
    DEBUG_EXPECT_EQ(r.value().ir.nodes.size(), static_cast<std::size_t>(37));
    DEBUG_EXPECT_EQ(diag.consumed_nodes, diag.source_nodes);
    DEBUG_EXPECT_EQ(diag.unrecognized.size(), static_cast<std::size_t>(0));
}

// ── 2) 规则 pattern 参与匹配：c2f pattern 缺 Split ⇒ 确定性拒绝 ────────────────
DEBUG_TEST(matcher, broken_c2f_pattern_is_rejected) {
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    register_rules_broken_c2f(reg);
    v3f::FrontendDiagnostics diag;
    auto r = v3f::lower_onnx_file(
        test_assets::fs_path_utf8(official_onnx_path()), &reg, &diag);
    DEBUG_EXPECT_FALSE(r.ok());
    if (!r.ok()) {
        std::cout << "[matcher] broken-c2f: " << r.message() << std::endl;
        DEBUG_EXPECT_TRUE(r.message().find("V3C1022") != std::string::npos);
        DEBUG_EXPECT_TRUE(r.message().find("Split") != std::string::npos);
        DEBUG_EXPECT_TRUE(!diag.unrecognized.empty());
    }
}

// ── 3) 缺规则 ⇒ V3C1022（空注册表） ──────────────────────────────────────────
DEBUG_TEST(matcher, missing_rules_v3c1022) {
    v3r::Registry empty;
    auto r = v3f::lower_onnx_file(
        test_assets::fs_path_utf8(official_onnx_path()), &empty);
    DEBUG_EXPECT_FALSE(r.ok());
    if (!r.ok()) {
        std::cout << "[matcher] empty-registry: " << r.message() << std::endl;
        DEBUG_EXPECT_TRUE(r.message().find("V3C1022") != std::string::npos);
    }
}

// ── 4) 多输入：两个图输入各喂一个源节点 ⇒ IR 两个图输入 + 名字/顺序/边绑定正确 + 可执行 ──
DEBUG_TEST(matcher, multi_input_two_sources_bound_and_executed) {
    const v3r::Registry reg = make_full_registry();
    pnn::model m = synth_model();
    m.graph->input.push_back(synth_io("in_a", {1, 3, 8, 8}));
    m.graph->input.push_back(synth_io("in_b", {1, 3, 8, 8}));
    const std::string ya = synth_add_cbs(*m.graph, "in_a", "a1", 3, 8);
    const std::string yb = synth_add_cbs(*m.graph, "in_b", "b1", 3, 6);
    auto cat = synth_node("out_concat", "Concat", {ya, yb}, {"y"});
    cat->attribute.push_back(synth_attr_int("axis", 1));
    m.graph->node.push_back(cat);
    m.graph->output.push_back(synth_io("y", {1, 14, 8, 8}));

    const auto path = synth_write(m, "two_inputs");
    v3f::FrontendDiagnostics diag;
    auto r = v3f::lower_onnx_file(path, &reg, &diag);
    if (!r.ok()) std::cout << "[matcher] two-input-fail: " << r.message() << std::endl;
    DEBUG_ASSERT_TRUE(r.ok());
    std::error_code ec;
    std::filesystem::remove(path, ec);
    if (!r.ok()) return;

    const v3::Ir& ir = r.value().ir;
    std::size_t n_inputs = 0;
    for (const auto& v : ir.values) {
        if (v.kind == v3::ValueKind::input) ++n_inputs;
    }
    // 源图声明序 + 真实名字（诊断）与 canonical 名 → 源名映射
    std::cout << "[matcher] two-input: ir_inputs=" << n_inputs
              << " diag_inputs=" << diag.source_inputs.size()
              << " map_input=" << r.value().naming.value["input"]
              << " map_input_1=" << r.value().naming.value["input_1"] << std::endl;
    DEBUG_EXPECT_EQ(n_inputs, static_cast<std::size_t>(2));
    DEBUG_ASSERT_TRUE(diag.source_inputs.size() == 2);
    if (diag.source_inputs.size() == 2) {
        DEBUG_EXPECT_STREQ(diag.source_inputs[0].name.c_str(), "in_a");
        DEBUG_EXPECT_STREQ(diag.source_inputs[1].name.c_str(), "in_b");
    }
    DEBUG_EXPECT_STREQ(r.value().naming.value["input"].c_str(), "in_a");
    DEBUG_EXPECT_STREQ(r.value().naming.value["input_1"].c_str(), "in_b");
    // 按边绑定：8 通道分支吃 in_a，6 通道分支吃 in_b（不是「每个源节点一个新输入」）
    DEBUG_EXPECT_STREQ(conv_input_value(ir, 8).c_str(), "input");
    DEBUG_EXPECT_STREQ(conv_input_value(ir, 6).c_str(), "input_1");

    // 可执行 + 与「直接构造的同构 IR」逐位一致（同一套导入权重、同一输入）
    v3::Ir ref = make_ir_two_inputs();
    auto cm = v3f::canonicalize_ir(ref);
    DEBUG_ASSERT_TRUE(cm.ok());
    DEBUG_EXPECT_STREQ(v3::ir_hash(ref).c_str(), v3::ir_hash(ir).c_str());

    Tensor ta({1, 3, 8, 8});
    Tensor tb({1, 3, 8, 8});
    for (std::size_t i = 0; i < ta.size(); ++i) {
        ta.values()[i] = 0.05f * static_cast<float>(i % 13) - 0.3f;
        tb.values()[i] = 0.02f * static_cast<float>(i % 7) + 0.1f;
    }
    auto ea = exec_with_weights(ir, reg, r.value().weights, {ta, tb});
    auto eb = exec_with_weights(ref, reg, r.value().weights, {ta, tb});
    if (!ea.ok()) std::cout << "[matcher] two-input-exec: " << ea.message() << std::endl;
    if (!eb.ok()) std::cout << "[matcher] two-input-ref-exec: " << eb.message() << std::endl;
    DEBUG_ASSERT_TRUE(ea.ok() && eb.ok());
    if (ea.ok() && eb.ok()) {
        DEBUG_EXPECT_EQ(ea.value().size(), static_cast<std::size_t>(1));
        DEBUG_EXPECT_EQ(ea.value()[0].shape()[1], static_cast<std::size_t>(14));
        DEBUG_EXPECT_EQ(ea.value()[0].size(), eb.value()[0].size());
        const int diff = (ea.value()[0].size() == eb.value()[0].size() &&
                          std::memcmp(ea.value()[0].values().data(),
                                      eb.value()[0].values().data(),
                                      ea.value()[0].size() * sizeof(float)) == 0)
                             ? 0
                             : 1;
        std::cout << "[matcher] two-input-exec diff=" << diff
                  << " elems=" << ea.value()[0].size() << std::endl;
        DEBUG_EXPECT_EQ(diff, 0);
    }
}

// ── 5) 多输入去重：一个图输入喂两个源节点 ⇒ IR 恰好一个图输入 + 执行一致 ──────
DEBUG_TEST(matcher, shared_input_dedup_single_ir_input) {
    const v3r::Registry reg = make_full_registry();
    pnn::model m = synth_model();
    m.graph->input.push_back(synth_io("in_x", {1, 3, 8, 8}));
    const std::string ya = synth_add_cbs(*m.graph, "in_x", "c1", 3, 8);
    const std::string yb = synth_add_cbs(*m.graph, "in_x", "c2", 3, 6);
    auto cat = synth_node("out_concat", "Concat", {ya, yb}, {"y"});
    cat->attribute.push_back(synth_attr_int("axis", 1));
    m.graph->node.push_back(cat);
    m.graph->output.push_back(synth_io("y", {1, 14, 8, 8}));

    const auto path = synth_write(m, "shared_input");
    v3f::FrontendDiagnostics diag;
    auto r = v3f::lower_onnx_file(path, &reg, &diag);
    if (!r.ok()) std::cout << "[matcher] dedup-fail: " << r.message() << std::endl;
    DEBUG_ASSERT_TRUE(r.ok());
    std::error_code ec;
    std::filesystem::remove(path, ec);
    if (!r.ok()) return;

    const v3::Ir& ir = r.value().ir;
    std::size_t n_inputs = 0;
    for (const auto& v : ir.values) {
        if (v.kind == v3::ValueKind::input) ++n_inputs;
    }
    std::cout << "[matcher] dedup: ir_inputs=" << n_inputs
              << " map_input=" << r.value().naming.value["input"] << std::endl;
    DEBUG_EXPECT_EQ(n_inputs, static_cast<std::size_t>(1));   // 去重：不是两个 IR 输入
    DEBUG_EXPECT_STREQ(r.value().naming.value["input"].c_str(), "in_x");
    // 两个源节点共享同一个 IR 输入 value
    DEBUG_EXPECT_STREQ(conv_input_value(ir, 8).c_str(), "input");
    DEBUG_EXPECT_STREQ(conv_input_value(ir, 6).c_str(), "input");

    v3::Ir ref = make_ir_shared_input();
    auto cm = v3f::canonicalize_ir(ref);
    DEBUG_ASSERT_TRUE(cm.ok());
    DEBUG_EXPECT_STREQ(v3::ir_hash(ref).c_str(), v3::ir_hash(ir).c_str());

    Tensor tx({1, 3, 8, 8});
    for (std::size_t i = 0; i < tx.size(); ++i) {
        tx.values()[i] = 0.03f * static_cast<float>(i % 11) - 0.25f;
    }
    auto ea = exec_with_weights(ir, reg, r.value().weights, {tx});
    auto eb = exec_with_weights(ref, reg, r.value().weights, {tx});
    if (!ea.ok()) std::cout << "[matcher] dedup-exec: " << ea.message() << std::endl;
    DEBUG_ASSERT_TRUE(ea.ok() && eb.ok());
    if (ea.ok() && eb.ok()) {
        DEBUG_EXPECT_EQ(ea.value()[0].size(), eb.value()[0].size());
        const int diff = (ea.value()[0].size() == eb.value()[0].size() &&
                          std::memcmp(ea.value()[0].values().data(),
                                      eb.value()[0].values().data(),
                                      ea.value()[0].size() * sizeof(float)) == 0)
                             ? 0
                             : 1;
        std::cout << "[matcher] dedup-exec diff=" << diff
                  << " elems=" << ea.value()[0].size() << std::endl;
        DEBUG_EXPECT_EQ(diff, 0);
    }
}

// ── 6) 官方 detect 图 + 追加图输出（多输出）⇒ 确定性 V3C1021 + 清单 ───────────
//
// T12 口径更正（T5 残留②，选「更正用例名/注释并在手册降级表述」，不改生产语义）：
// 本 fixture **不是**「detect_head 多输出拆张量」的专门用例——真实 pose 多头资产缺失，
// 也无法用官方单头模型合成真正的拆张量形态。把图输入声明成第二个图输出后，匹配器走
// **多输出逐叶发射**路径，detect 结构（DFL/解码段）不作为 detect_head 整体被识别 ⇒
// 在 DFL 解码段的 `Mul` 处因「两路输入都没有 Sigmoid（不是 SiLU 形态）」确定性拒绝。
// 真正「detect_head 多输出拆分」在本版本无正向支持面、无真实资产用例（见
// docs/开发手册/ai/neural_network/v3/frontend_onnx.md §6.2 的降级表述）。
DEBUG_TEST(matcher, detect_model_with_extra_graph_output_rejected) {
    const v3r::Registry reg = make_full_registry();
    // 自研 parser 接受 UTF-8 窄路径（与 lower_onnx_file 内部口径一致）
    auto parsed = parser::onnx::parse_from_file(official_onnx_path());
    DEBUG_ASSERT_TRUE(parsed.ok());
    if (!parsed.ok()) return;
    pnn::model m = parsed.value();
    // 官方模型是单输出（detect_head 整体形态）；把图输入也声明成第二个输出 ⇒ 多输出形态
    m.graph->output.push_back(synth_io("images", {1, 3, 640, 640}));
    DEBUG_EXPECT_EQ(m.graph->output.size(), static_cast<std::size_t>(2));

    v3f::FrontendDiagnostics diag;
    auto r = v3f::lower_onnx_model(m, &reg, &diag);
    DEBUG_EXPECT_FALSE(r.ok());
    if (!r.ok()) {
        std::cout << "[matcher] detect-extra-out: " << r.message() << std::endl;
        DEBUG_EXPECT_TRUE(r.message().find("V3C1021") != std::string::npos);
        DEBUG_EXPECT_TRUE(!diag.unrecognized.empty());
    }
    DEBUG_EXPECT_EQ(diag.source_outputs.size(), static_cast<std::size_t>(2));
    std::cout << "[matcher] detect-extra-out unrecognized=" << diag.unrecognized.size()
              << " source_outputs=" << diag.source_outputs.size() << std::endl;
}

// ── 7) pose 末路不可识别 ⇒ V3C1021（出口 Concat 第三路不是 kpt Reshape） ──────
std::string pose_onnx_path() {
    return std::string(SOURCE_DIR) +
           "/examples/yolov8_demo/res/models/yolov8n-pose-关键点-框选/"
           "yolov8n-pose-关键点-框选.onnx";
}

pnn::node* find_exit_concat3(pnn::graph& g) {
    pnn::node* found = nullptr;
    for (auto& np : g.node) {
        if (np->op_type == "Concat" && np->input.size() == 3) found = np.get();
    }
    return found;
}

DEBUG_TEST(matcher, pose_exit_concat_third_path_unrecognized) {
    const v3r::Registry reg = make_full_registry();
    auto parsed = pnn::parse_from_file(pose_onnx_path());
    DEBUG_ASSERT_TRUE(parsed.ok());
    if (!parsed.ok()) return;
    pnn::model m = parsed.value();
    pnn::node* cat = find_exit_concat3(*m.graph);
    DEBUG_ASSERT_TRUE(cat != nullptr);
    if (!cat) return;
    // 第三路从 kpt Reshape 改成 dbox 的 Mul 输出 ⇒ 末路不可识别（不是 Reshape）
    cat->input[2] = cat->input[0];

    v3f::FrontendDiagnostics diag;
    auto r = v3f::lower_onnx_model(m, &reg, &diag);
    DEBUG_EXPECT_FALSE(r.ok());
    if (!r.ok()) {
        std::cout << "[matcher] pose-bad-tail: " << r.message() << std::endl;
        DEBUG_EXPECT_TRUE(r.message().find("V3C1021") != std::string::npos);
        DEBUG_EXPECT_TRUE(r.message().find("第三路不是 Reshape") !=
                          std::string::npos);
        DEBUG_EXPECT_TRUE(!diag.unrecognized.empty());
    }
}

// ── 8) pose 缺 kpt_shape 常量 ⇒ 确定性拒绝（V3C1021 [bad_tensor] + 具体报文）──
DEBUG_TEST(matcher, pose_missing_kpt_shape_constant_rejected) {
    const v3r::Registry reg = make_full_registry();
    auto parsed = pnn::parse_from_file(pose_onnx_path());
    DEBUG_ASSERT_TRUE(parsed.ok());
    if (!parsed.ok()) return;
    pnn::model m = parsed.value();
    pnn::node* cat = find_exit_concat3(*m.graph);
    DEBUG_ASSERT_TRUE(cat != nullptr);
    if (!cat) return;
    pnn::node* tail = nullptr;
    for (auto& np : m.graph->node) {
        if (!np->output.empty() && np->output[0] == cat->input[2]) tail = np.get();
    }
    DEBUG_ASSERT_TRUE(tail != nullptr && tail->op_type == "Reshape");
    if (!tail || tail->input.size() < 2) return;
    const std::string shape_tensor = tail->input[1];
    bool removed = false;
    auto& inits = m.graph->initializer;
    for (auto it = inits.begin(); it != inits.end();) {
        if (it->name == shape_tensor) {
            it = inits.erase(it);
            removed = true;
        } else {
            ++it;
        }
    }
    if (!removed) {
        for (auto& np : m.graph->node) {
            if (np->op_type != "Constant" || np->output.empty() ||
                np->output[0] != shape_tensor) {
                continue;
            }
            for (auto& at : np->attribute) {
                if (at.name == "value") at.t.reset();  // 缺 kpt_shape 常量
            }
            removed = true;
        }
    }
    DEBUG_ASSERT_TRUE(removed);
    if (!removed) return;

    v3f::FrontendDiagnostics diag;
    auto r = v3f::lower_onnx_model(m, &reg, &diag);
    DEBUG_EXPECT_FALSE(r.ok());
    if (!r.ok()) {
        std::cout << "[matcher] pose-missing-kpt-shape: " << r.message()
                  << std::endl;
        DEBUG_EXPECT_TRUE(r.message().find("V3C1021") != std::string::npos);
        DEBUG_EXPECT_TRUE(r.message().find("bad_tensor") != std::string::npos);
        DEBUG_EXPECT_TRUE(r.message().find("kpt 分支末段 Reshape") !=
                          std::string::npos);
        DEBUG_EXPECT_TRUE(!diag.unrecognized.empty());
    }
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    if (const char* v = std::getenv("MYLIB_FORCE_ASSET_SKIP");
        v != nullptr && v[0] != '\0') {
        std::cout << "[SKIP] 强制模拟真实资产缺失（MYLIB_FORCE_ASSET_SKIP=" << v
                  << "）" << std::endl;
        return test_assets::k_skip_return_code;
    }
    // 资产缺失 ⇒ 先打印 [SKIP] 并返回 77（不进入断言；SKIP 不得被当成通过）
    const auto missing = test_assets::missing_assets(
        {official_onnx_path(), pose_onnx_path()}, true);
    if (!missing.empty()) {
        return test_assets::missing_assets_exit_code(missing);
    }
    return debug::test::run_all_tests();
}
