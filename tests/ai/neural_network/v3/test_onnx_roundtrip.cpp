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

#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/composite_operator.h"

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

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <map>
#include <set>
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

// ==============================================================================
// T4-A：同权重前向对拍（原 plan vs 导出件重新 lower+compile+bind）
//
// 口径：
// - 权重只有一份来源 —— 原计划按 parameters() 递归序 / BN 出现序填好后整包 dump，
//   既供导出端写 initializer，又供原计划前向；重导入侧的权重完全由导出件里的
//   initializer 经 matcher 重建，故比较的是「同一份权重走了两条路径」。
// - 断言是完整张量比较：长度相等 + 逐元素 max_abs（零容差或登记容差，如实打印）。
// ==============================================================================

void collect_bns_in_plan(OperatorBase* op,
                         std::vector<operators::BatchNormOperator*>& out) {
    if (!op) return;
    if (auto* bn = dynamic_cast<operators::BatchNormOperator*>(op)) {
        out.push_back(bn);  // BN 自身命中即停（与 bind_frontend_weights 同一遍历契约）
        return;
    }
    if (auto* comp = dynamic_cast<operators::CompositeOperator*>(op)) {
        for (auto& sub : comp->sub_operators()) collect_bns_in_plan(sub.get(), out);
    }
}

// 确定性填权重：同一 seed ⇒ 同一组字节；BN running 统计取非恒等值（避免识别侧
// 把恒等 BN 归一到规范常量后掩盖导出/导入的权重错位）。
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
                d[k] = (static_cast<float>(v % 197) - 98.0f) / 400.0f;  // ±0.245
            }
            p->touch();
        }
        std::vector<operators::BatchNormOperator*> bns;
        collect_bns_in_plan(op, bns);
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

// 计划 → 前端权重包（键 = 计划节点名；params 与 parameters() 同序）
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
            collect_bns_in_plan(op, bns);
            for (auto* bn : bns) {
                // shape 先算好再 move（move 后的 m.shape 是空 vector，不能当模板复用）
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

// 完整张量比较：先比长度（不等 ⇒ 返回 -1），再逐元素 max_abs
float compare_full_tensor(const Tensor& a, const Tensor& b, std::size_t& len_a,
                          std::size_t& len_b) {
    len_a = a.size();
    len_b = b.size();
    if (a.size() != b.size()) return -1.0f;
    float m = 0.0f;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const float d = std::fabs(a.data()[i] - b.data()[i]);
        if (d > m) m = d;
    }
    return m;
}

struct RoundtripFacts {
    bool canonical_ok = false;
    bool compile1_ok = false;
    bool forward1_ok = false;
    bool export_ok = false;
    bool parse_ok = false;
    bool import_ok = false;
    bool compile2_ok = false;
    bool bind2_ok = false;
    bool forward2_ok = false;
    std::size_t ir_nodes = 0;
    std::size_t ir2_nodes = 0;
    std::size_t ir2_outputs = 0;
    std::size_t custom_nodes = 0;    // 导出报告里的自定义域节点数
    std::size_t export_nodes = 0;    // 导出报告里的 ONNX 节点数
    std::size_t export_init = 0;     // 导出报告里的 initializer 条目数
    std::size_t parsed_custom = 0;   // 读回文件里 domain 非空的节点数
    bool has_custom_opset = false;   // opset_import 是否含 com.mylib.v3
    std::set<std::string> op_types;  // 读回文件里的标准算子集合
    std::size_t out_len1 = 0;
    std::size_t out_len2 = 0;
    float max_abs = -1.0f;
    std::string ir_hash_a;
    std::string ir_hash_b;
    std::string plan_hash1;
    std::string plan_hash2;
    std::string detail;
};

const char* kCustomDomainT4 = "com.mylib.v3";

std::string utf8_of_path(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

// 导出件里出现的标准算子集合（用于核对「没有非标准算子漏进来」）
std::set<std::string> op_types_of(const parser::onnx::model& m) {
    std::set<std::string> ops;
    for (const auto& n : m.graph->node) ops.insert(n->op_type);
    return ops;
}

// IR → (原 plan 前向) 与 (导出 → 重导入 → plan 前向) 的对拍。
// check_reimport=false 只做导出+读回取证（用于「matcher 无发射路径」的算子，见调用点）。
RoundtripFacts run_roundtrip(const v3::Ir& ir, const std::vector<std::size_t>& in_dims,
                             std::uint32_t seed, const std::string& tag,
                             const std::filesystem::path& tmp, bool check_reimport) {
    RoundtripFacts f;
    const v3r::Registry reg = make_registry();

    v3::Ir canonical = ir;
    auto cm = v3f::canonicalize_ir(canonical);
    if (!cm.ok()) {
        f.detail = "canonicalize: " + cm.message();
        return f;
    }
    f.canonical_ok = true;
    f.ir_nodes = canonical.nodes.size();
    f.ir_hash_a = v3::ir_hash(canonical);

    auto plan1_r = v3c::compile(canonical, reg, {});
    if (!plan1_r.ok()) {
        f.detail = "compile(原 IR): " + plan1_r.message();
        return f;
    }
    v3::ExecPlan plan1 = std::move(plan1_r).value();
    f.compile1_ok = true;
    f.plan_hash1 = plan1.plan_hash();
    fill_plan_weights(plan1, seed);

    // 输入张量（确定性；同一张量喂两条路径）
    Tensor input(in_dims);
    for (std::size_t i = 0; i < input.size(); ++i) {
        input.values()[i] = 0.03f * static_cast<float>(i % 17) - 0.25f;
    }

    v3::run::Interpreter interp1(plan1);
    auto out1 = interp1.forward({input});
    if (!out1.ok()) {
        f.detail = "forward(原 plan): " + out1.message();
        return f;
    }
    f.forward1_ok = true;
    f.out_len1 = out1.value().empty() ? 0 : out1.value()[0].size();

    // 同一份权重整包喂给导出端
    const v3f::WeightBundle bundle = bundle_of_plan(plan1);
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    v3f::OnnxExportOptions opts;
    opts.input_dims.assign(in_dims.begin(), in_dims.end());
    opts.rule_set_version = reg.rule_set_version();
    v3f::OnnxExportReport rep;
    auto ex = v3f::export_ir_to_onnx(canonical, bundle, tmp, opts, &rep);
    if (!ex.ok()) {
        f.detail = "export: " + ex.message();
        return f;
    }
    f.export_ok = true;
    f.custom_nodes = rep.custom_nodes;
    f.export_nodes = rep.nodes;
    f.export_init = rep.initializers;

    // 读回取证：自定义域节点数 + opset_import 是否声明自定义域
    auto parsed = parser::onnx::parse_from_file(utf8_of_path(tmp));
    if (!parsed.ok()) {
        f.detail = "parse: " + parsed.error_string();
        return f;
    }
    f.parse_ok = true;
    for (const auto& n : parsed.value().graph->node) {
        if (!n->domain.empty()) ++f.parsed_custom;
    }
    for (const auto& os : parsed.value().opset_import) {
        if (os.domain == kCustomDomainT4) f.has_custom_opset = true;
    }
    f.op_types = op_types_of(parsed.value());

    std::cout << "[" << tag << "] export nodes=" << rep.nodes
              << " custom=" << rep.custom_nodes << " init=" << rep.initializers
              << " elems=" << rep.elements << " | parsed_nodes="
              << parsed.value().graph->node.size() << " parsed_custom=" << f.parsed_custom
              << " custom_opset=" << (f.has_custom_opset ? 1 : 0) << std::endl;

    if (!check_reimport) return f;

    // 导出件 → 自家前端重新导入（lower_onnx_file 主路径）
    v3f::FrontendDiagnostics diag;
    auto fr = v3f::lower_onnx_file(tmp, &reg, &diag);
    if (!fr.ok()) {
        f.detail = "lower_onnx_file: " + fr.message() + " | diag=" + diag.detail;
        return f;
    }
    f.import_ok = true;
    f.ir2_nodes = fr.value().ir.nodes.size();
    f.ir2_outputs = fr.value().ir.outputs.size();
    f.ir_hash_b = v3::ir_hash(fr.value().ir);

    auto plan2_r = v3c::compile(fr.value().ir, reg, {});
    if (!plan2_r.ok()) {
        f.detail = "compile(重导入 IR): " + plan2_r.message();
        return f;
    }
    v3::ExecPlan plan2 = std::move(plan2_r).value();
    f.compile2_ok = true;
    f.plan_hash2 = plan2.plan_hash();
    auto bind2 = v3f::bind_frontend_weights(plan2, fr.value().weights);
    if (!bind2.ok()) {
        f.detail = "bind_frontend_weights: " + bind2.message();
        return f;
    }
    f.bind2_ok = true;

    v3::run::Interpreter interp2(plan2);
    auto out2 = interp2.forward({input});
    if (!out2.ok()) {
        f.detail = "forward(重导入 plan): " + out2.message();
        return f;
    }
    f.forward2_ok = true;
    f.out_len2 = out2.value().empty() ? 0 : out2.value()[0].size();
    f.max_abs = compare_full_tensor(out1.value()[0], out2.value()[0], f.out_len1, f.out_len2);

    std::cout << "[" << tag << "] forward len1=" << f.out_len1 << " len2=" << f.out_len2
              << " max_abs=" << f.max_abs << " ir_nodes=" << f.ir_nodes
              << "->" << f.ir2_nodes << " ir_hash_eq="
              << (f.ir_hash_a == f.ir_hash_b ? 1 : 0) << " plan_hash_eq="
              << (f.plan_hash1 == f.plan_hash2 ? 1 : 0) << std::endl;
    std::cout << "[" << tag << "] ir_hash_a=" << f.ir_hash_a << " ir_hash_b=" << f.ir_hash_b
              << " plan_hash1=" << f.plan_hash1 << " plan_hash2=" << f.plan_hash2
              << std::endl;
    return f;
}

// ── 标准算子链 IR（conv/bn/silu ×2 分支 + upsample + concat）─────────────────
v3::Ir make_std_chain_ir() {
    v3::Ir ir;
    ir.name = "std_chain";
    v3::Value in;
    in.name = "input";
    in.kind = v3::ValueKind::input;
    in.dtype = v3::DType::f32;
    in.layout = v3::Layout::nchw;
    ir.values.push_back(in);

    add_node(ir, "conv1", "conv2d", {{"input_00", "input"}}, "v_c1", conv_params(3, 8, 3));
    add_node(ir, "bn1", "batch_norm", {{"input_00", "v_c1"}}, "v_b1", bn_params(8));
    add_node(ir, "silu1", "silu", {{"input_00", "v_b1"}}, "v_s1", {});
    v3::Params up;
    up["mode"] = std::string("nearest");
    up["scale_factor"] = std::int64_t{2};
    add_node(ir, "up1", "upsample", {{"input_00", "v_s1"}}, "v_up", up);
    add_node(ir, "conv2", "conv2d", {{"input_00", "v_up"}}, "v_c2", conv_params(8, 4, 1));
    add_node(ir, "bn2", "batch_norm", {{"input_00", "v_c2"}}, "v_b2", bn_params(4));
    add_node(ir, "silu2", "silu", {{"input_00", "v_b2"}}, "v_s2", {});
    add_node(ir, "conv3", "conv2d", {{"input_00", "v_up"}}, "v_c3", conv_params(8, 6, 1));
    add_node(ir, "bn3", "batch_norm", {{"input_00", "v_c3"}}, "v_b3", bn_params(6));
    add_node(ir, "silu3", "silu", {{"input_00", "v_b3"}}, "v_s3", {});
    v3::Params cat;
    cat["dim"] = std::int64_t{1};
    add_node(ir, "concat", "concat",
             {{"input_00", "v_s2"}, {"input_01", "v_s3"}}, "v_cat", cat);
    ir.outputs = {"v_cat"};
    ir.rebuild_connectivity();
    return ir;
}

// ── 单 max_pool2d 图（导出面取证；重导入不在 matcher 支持面）────────────────
v3::Ir make_pool_ir() {
    v3::Ir ir;
    ir.name = "pool_only";
    v3::Value in;
    in.name = "input";
    in.kind = v3::ValueKind::input;
    in.dtype = v3::DType::f32;
    in.layout = v3::Layout::nchw;
    ir.values.push_back(in);
    add_node(ir, "conv1", "conv2d", {{"input_00", "input"}}, "v_c1", conv_params(3, 8, 3));
    v3::Params pool;
    pool["kernel_size"] = std::int64_t{2};
    pool["stride"] = std::int64_t{2};
    pool["padding"] = std::int64_t{0};
    add_node(ir, "pool1", "max_pool2d", {{"input_00", "v_c1"}}, "v_pool", pool);
    ir.outputs = {"v_pool"};
    ir.rebuild_connectivity();
    return ir;
}

// ── c2f 单节点 IR（结构参数与 matcher 回灌口径逐字一致）──────────────────────
v3::Ir make_c2f_ir(std::int64_t in_c, std::int64_t out_c, std::int64_t n, bool shortcut) {
    v3::Ir ir;
    ir.name = "c2f_only";
    v3::Value in;
    in.name = "input";
    in.kind = v3::ValueKind::input;
    in.dtype = v3::DType::f32;
    in.layout = v3::Layout::nchw;
    ir.values.push_back(in);
    v3::Params p;
    p["in_channels"] = in_c;
    p["out_channels"] = out_c;
    p["n"] = n;
    p["shortcut"] = shortcut;
    add_node(ir, "c2f0", "c2f", {{"input_00", "input"}}, "v_c2f", p);
    ir.outputs = {"v_c2f"};
    ir.rebuild_connectivity();
    return ir;
}

// ── sppf 单节点 IR（结构参数与 matcher 回灌口径逐字一致）─────────────────────
// 四个键都是 sppf 的 schema 必填项；cv1_act 只在 false（≠ 缺省）时才写，此处用缺省
// true（CBS 三连形态），故不写该键 —— 与重导入侧 matcher 的写键铁律对齐。
v3::Ir make_sppf_ir(std::int64_t in_c, std::int64_t out_c, std::int64_t mid_c,
                    std::int64_t k) {
    v3::Ir ir;
    ir.name = "sppf_only";
    v3::Value in;
    in.name = "input";
    in.kind = v3::ValueKind::input;
    in.dtype = v3::DType::f32;
    in.layout = v3::Layout::nchw;
    ir.values.push_back(in);
    v3::Params p;
    p["in_channels"] = in_c;
    p["out_channels"] = out_c;
    p["kernel_size"] = k;
    p["mid_channels"] = mid_c;
    add_node(ir, "sppf0", "sppf", {{"input_00", "input"}}, "v_sppf", p);
    ir.outputs = {"v_sppf"};
    ir.rebuild_connectivity();
    return ir;
}

// ── detect_head（T4-B2）：三尺度特征图 conv 链 + 单个检测头节点 ────────────────
// 结构口径与识别侧同源：三路数据输入必须是算子输出（前端只支持"图输入作为源节点的
// 唯一数据输入"，故检测头不能直接吃图输入），逐尺度特征图由 stride=1/2 的标准 conv
// 产生。检测头参数只写 matcher::recognize_detect_head 会回写的 6 个键（in_channels_list
// / num_classes / reg_max / branch_depth / cls_branch_channels / reg_branch_channels），
// 这样重导入后的 ir_hash 才有机会逐字相同（block_order / strides / det_channels 不写，
// 缺省即 cls_first / {8,16,32} / 4+nc）。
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

v3::Ir make_detect_head_ir(std::int64_t in_c, std::int64_t nc, std::int64_t reg_max,
                           std::int64_t branch_depth, std::int64_t cls_mid,
                           std::int64_t reg_mid) {
    v3::Ir ir;
    ir.name = "detect_head_only";
    v3::Value in;
    in.name = "input";
    in.kind = v3::ValueKind::input;
    in.dtype = v3::DType::f32;
    in.layout = v3::Layout::nchw;
    ir.values.push_back(in);
    // 三尺度特征图：s1 保持尺寸、两次 s2 下采样，走标准 CBS 三连（识别侧只认
    // Conv→BN→Sig→Mul 形态的顶层 Conv 链，裸 Conv 会按"不属于任何已登记形态"拒绝）。
    const std::int64_t strides[3] = {1, 2, 2};
    const char* names[3] = {"f0", "f1", "f2"};
    std::string src = "input";
    for (int i = 0; i < 3; ++i) {
        const std::string tag = names[i];
        const std::string cv = std::string("v_") + tag + "c";
        const std::string bv = std::string("v_") + tag + "b";
        const std::string sv = std::string("v_") + tag;
        add_node(ir, tag + "c", "conv2d", {{"input_00", src}}, cv,
                 conv_s_params(in_c, in_c, 3, strides[i], 1));
        add_node(ir, tag + "b", "batch_norm", {{"input_00", cv}}, bv, bn_params(in_c));
        add_node(ir, tag + "s", "silu", {{"input_00", bv}}, sv, {});
        src = sv;
    }
    v3::Params p;
    p["in_channels_list"] = std::vector<std::int64_t>{in_c, in_c, in_c};
    p["num_classes"] = nc;
    p["reg_max"] = reg_max;
    p["branch_depth"] = branch_depth;
    p["cls_branch_channels"] = std::vector<std::int64_t>{cls_mid, cls_mid, cls_mid};
    p["reg_branch_channels"] = std::vector<std::int64_t>{reg_mid, reg_mid, reg_mid};
    add_node(ir, "det", "detect_head",
             {{"input_00", "v_f0"}, {"input_01", "v_f1"}, {"input_02", "v_f2"}}, "v_det", p);
    ir.outputs = {"v_det"};
    ir.rebuild_connectivity();
    return ir;
}

// detect_head 的标准域断言（两种分支深度共用）：自定义域计数为 0 + 标准算子集合 +
// 重导入回吸成单个节点 + 同 ir_hash/plan_hash + 完整张量 max_abs。
// custom 的三路统计方式：导出报告的 custom_nodes、读回文件里 domain 非空的节点数、
// opset_import 是否声明 com.mylib.v3 —— 三者分别断言为 0 / 0 / false。
void expect_detect_head_standard(const RoundtripFacts& f, const char* tag,
                                 const std::vector<const char*>& want_ops,
                                 std::size_t want_export_nodes) {
    DEBUG_EXPECT_EQ(f.custom_nodes, static_cast<std::size_t>(0));
    DEBUG_EXPECT_EQ(f.parsed_custom, static_cast<std::size_t>(0));
    DEBUG_EXPECT_FALSE(f.has_custom_opset);
    for (const char* want : want_ops) {
        if (f.op_types.count(want) == 0) {
            std::cout << "[" << tag << "] 缺标准算子: " << want << std::endl;
        }
        DEBUG_EXPECT_TRUE(f.op_types.count(want) != 0);
    }
    // 导出节点数逐层对结构：三尺度各 1 条 CBS 三连（4 个节点）+ 检测头子图
    DEBUG_EXPECT_EQ(f.export_nodes, want_export_nodes);
    // 标准子图在重导入时被回吸成 1 个 detect_head 节点（+ 三尺度各 1 条 CBS 三连）
    DEBUG_EXPECT_EQ(f.ir2_nodes, static_cast<std::size_t>(10));
    DEBUG_EXPECT_EQ(f.ir2_nodes, f.ir_nodes);
    DEBUG_EXPECT_EQ(f.ir2_outputs, static_cast<std::size_t>(1));
    DEBUG_EXPECT_STREQ(f.ir_hash_b.c_str(), f.ir_hash_a.c_str());
    DEBUG_EXPECT_STREQ(f.plan_hash2.c_str(), f.plan_hash1.c_str());
    DEBUG_EXPECT_EQ(f.out_len2, f.out_len1);
    std::cout << "[" << tag << "] custom(报告/读回/opset)=0/0/false max_abs=" << f.max_abs
              << " len1=" << f.out_len1 << " len2=" << f.out_len2
              << " nodes=" << f.export_nodes << " init=" << f.export_init
              << " ir_nodes=" << f.ir_nodes << "->" << f.ir2_nodes << std::endl;
    DEBUG_EXPECT_TRUE(f.max_abs == 0.0f);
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

// ── D) 标准算子链同权重对拍：conv/bn/silu ×2 分支 + upsample + concat ────────
// 断言口径：完整张量比较（长度相等 + 逐元素 max_abs），并打印真实 max_abs。
DEBUG_TEST(roundtrip, standard_ops_forward_parity) {
    const std::filesystem::path tmp =
        std::filesystem::temp_directory_path() / "mylib_t4a_std_chain.onnx";
    const RoundtripFacts f =
        run_roundtrip(make_std_chain_ir(), {1, 3, 16, 16}, 21, "t4a-std", tmp, true);
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    if (!f.detail.empty()) std::cout << "[t4a-std] fail: " << f.detail << std::endl;

    DEBUG_ASSERT_TRUE(f.canonical_ok);
    DEBUG_ASSERT_TRUE(f.compile1_ok);
    DEBUG_ASSERT_TRUE(f.forward1_ok);
    DEBUG_ASSERT_TRUE(f.export_ok);
    DEBUG_ASSERT_TRUE(f.parse_ok);
    DEBUG_ASSERT_TRUE(f.import_ok);
    DEBUG_ASSERT_TRUE(f.compile2_ok);
    DEBUG_ASSERT_TRUE(f.bind2_ok);
    DEBUG_ASSERT_TRUE(f.forward2_ok);

    // 导出面：全标准域（conv/bn/silu/concat/upsample 都在标准算子集合里）
    DEBUG_EXPECT_EQ(f.custom_nodes, static_cast<std::size_t>(0));
    DEBUG_EXPECT_EQ(f.parsed_custom, static_cast<std::size_t>(0));
    DEBUG_EXPECT_FALSE(f.has_custom_opset);
    for (const char* want : {"Conv", "BatchNormalization", "Sigmoid", "Mul", "Resize",
                             "Concat"}) {
        if (f.op_types.count(want) == 0) {
            std::cout << "[t4a-std] 缺标准算子: " << want << std::endl;
        }
        DEBUG_EXPECT_TRUE(f.op_types.count(want) != 0);
    }

    // 图同构：节点数/输出数/ir_hash/plan_hash 一致
    DEBUG_EXPECT_EQ(f.ir2_nodes, f.ir_nodes);
    DEBUG_EXPECT_EQ(f.ir2_outputs, static_cast<std::size_t>(1));
    DEBUG_EXPECT_STREQ(f.ir_hash_b.c_str(), f.ir_hash_a.c_str());
    DEBUG_EXPECT_STREQ(f.plan_hash2.c_str(), f.plan_hash1.c_str());

    // 前向：完整张量比较（长度相等 + 逐元素 max_abs）
    DEBUG_EXPECT_EQ(f.out_len2, f.out_len1);
    std::cout << "[t4a-std] full-tensor max_abs=" << f.max_abs
              << " len1=" << f.out_len1 << " len2=" << f.out_len2 << std::endl;
    DEBUG_EXPECT_TRUE(f.max_abs == 0.0f);
}

// ── E1) c2f（shortcut=true, n=2）：标准域分解 + 同权重前向对拍 ────────────────
DEBUG_TEST(roundtrip, c2f_standard_decomposition_parity_shortcut) {
    const std::filesystem::path tmp =
        std::filesystem::temp_directory_path() / "mylib_t4a_c2f_shortcut.onnx";
    const RoundtripFacts f =
        run_roundtrip(make_c2f_ir(8, 8, 2, true), {1, 8, 8, 8}, 31, "t4a-c2f-s", tmp, true);
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    if (!f.detail.empty()) std::cout << "[t4a-c2f-s] fail: " << f.detail << std::endl;

    DEBUG_ASSERT_TRUE(f.canonical_ok);
    DEBUG_ASSERT_TRUE(f.compile1_ok);
    DEBUG_ASSERT_TRUE(f.forward1_ok);
    DEBUG_ASSERT_TRUE(f.export_ok);
    DEBUG_ASSERT_TRUE(f.parse_ok);
    DEBUG_ASSERT_TRUE(f.import_ok);
    DEBUG_ASSERT_TRUE(f.compile2_ok);
    DEBUG_ASSERT_TRUE(f.bind2_ok);
    DEBUG_ASSERT_TRUE(f.forward2_ok);

    // 质量门：c2f 分解后自定义域计数 = 0，且 opset_import 不含 com.mylib.v3
    DEBUG_EXPECT_EQ(f.custom_nodes, static_cast<std::size_t>(0));
    DEBUG_EXPECT_EQ(f.parsed_custom, static_cast<std::size_t>(0));
    DEBUG_EXPECT_FALSE(f.has_custom_opset);
    for (const char* want : {"Conv", "BatchNormalization", "Sigmoid", "Mul", "Split",
                             "Concat", "Add"}) {
        if (f.op_types.count(want) == 0) {
            std::cout << "[t4a-c2f-s] 缺标准算子: " << want << std::endl;
        }
        DEBUG_EXPECT_TRUE(f.op_types.count(want) != 0);
    }

    // 重导入把标准子图按同一结构回吸成 1 个 c2f 节点 ⇒ 图同构 + 同 plan_hash
    DEBUG_EXPECT_EQ(f.ir2_nodes, static_cast<std::size_t>(1));
    DEBUG_EXPECT_EQ(f.ir2_nodes, f.ir_nodes);
    DEBUG_EXPECT_STREQ(f.ir_hash_b.c_str(), f.ir_hash_a.c_str());
    DEBUG_EXPECT_STREQ(f.plan_hash2.c_str(), f.plan_hash1.c_str());

    DEBUG_EXPECT_EQ(f.out_len2, f.out_len1);
    std::cout << "[t4a-c2f-s] full-tensor max_abs=" << f.max_abs
              << " len1=" << f.out_len1 << " len2=" << f.out_len2 << std::endl;
    DEBUG_EXPECT_TRUE(f.max_abs == 0.0f);
}

// ── E2) c2f（shortcut=false, n=1）：无残差分支形态 ───────────────────────────
DEBUG_TEST(roundtrip, c2f_standard_decomposition_parity_plain) {
    const std::filesystem::path tmp =
        std::filesystem::temp_directory_path() / "mylib_t4a_c2f_plain.onnx";
    const RoundtripFacts f =
        run_roundtrip(make_c2f_ir(8, 8, 1, false), {1, 8, 8, 8}, 41, "t4a-c2f-p", tmp, true);
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    if (!f.detail.empty()) std::cout << "[t4a-c2f-p] fail: " << f.detail << std::endl;

    DEBUG_ASSERT_TRUE(f.canonical_ok);
    DEBUG_ASSERT_TRUE(f.compile1_ok);
    DEBUG_ASSERT_TRUE(f.forward1_ok);
    DEBUG_ASSERT_TRUE(f.export_ok);
    DEBUG_ASSERT_TRUE(f.parse_ok);
    DEBUG_ASSERT_TRUE(f.import_ok);
    DEBUG_ASSERT_TRUE(f.compile2_ok);
    DEBUG_ASSERT_TRUE(f.bind2_ok);
    DEBUG_ASSERT_TRUE(f.forward2_ok);

    DEBUG_EXPECT_EQ(f.custom_nodes, static_cast<std::size_t>(0));
    DEBUG_EXPECT_EQ(f.parsed_custom, static_cast<std::size_t>(0));
    DEBUG_EXPECT_FALSE(f.has_custom_opset);
    DEBUG_EXPECT_TRUE(f.op_types.count("Split") != 0);
    DEBUG_EXPECT_TRUE(f.op_types.count("Concat") != 0);
    // 无残差 ⇒ 图上不应出现 Add（shortcut=false 的结构事实）
    DEBUG_EXPECT_EQ(f.op_types.count("Add"), static_cast<std::size_t>(0));

    DEBUG_EXPECT_EQ(f.ir2_nodes, f.ir_nodes);
    DEBUG_EXPECT_STREQ(f.ir_hash_b.c_str(), f.ir_hash_a.c_str());
    DEBUG_EXPECT_STREQ(f.plan_hash2.c_str(), f.plan_hash1.c_str());

    DEBUG_EXPECT_EQ(f.out_len2, f.out_len1);
    std::cout << "[t4a-c2f-p] full-tensor max_abs=" << f.max_abs
              << " len1=" << f.out_len1 << " len2=" << f.out_len2 << std::endl;
    DEBUG_EXPECT_TRUE(f.max_abs == 0.0f);
}

// ── F) max_pool2d：导出面取证（标准域 MaxPool + 属性齐全）────────────────────
// 说明：本轮的 matcher 只有 sppf 内部形态会发射 max_pool2d（顶层 MaxPool 没有
// 发射路径与 onnx_expand 规则），故这里只核导出/读回，不做重导入（缺口登记在手册
// 与检查点里，属 T4-B 范围）。
DEBUG_TEST(roundtrip, max_pool2d_export_standard_domain) {
    const std::filesystem::path tmp =
        std::filesystem::temp_directory_path() / "mylib_t4a_pool.onnx";
    const RoundtripFacts f =
        run_roundtrip(make_pool_ir(), {1, 3, 16, 16}, 51, "t4a-pool", tmp, false);
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    if (!f.detail.empty()) std::cout << "[t4a-pool] fail: " << f.detail << std::endl;

    DEBUG_ASSERT_TRUE(f.canonical_ok);
    DEBUG_ASSERT_TRUE(f.compile1_ok);
    DEBUG_ASSERT_TRUE(f.forward1_ok);
    DEBUG_ASSERT_TRUE(f.export_ok);
    DEBUG_ASSERT_TRUE(f.parse_ok);
    DEBUG_EXPECT_EQ(f.custom_nodes, static_cast<std::size_t>(0));
    DEBUG_EXPECT_EQ(f.parsed_custom, static_cast<std::size_t>(0));
    DEBUG_EXPECT_FALSE(f.has_custom_opset);
    DEBUG_EXPECT_TRUE(f.op_types.count("MaxPool") != 0);
    std::cout << "[t4a-pool] MaxPool 导出为标准域；顶层 MaxPool 的重导入路径仍缺"
                 "（matcher 只在 sppf 内发射 max_pool2d，待 T4-B）"
              << std::endl;
}

// ── G) sppf（T4-B1）：标准域分解 + 同权重前向对拍 ─────────────────────────────
// 分解口径逐层对 SPPFOperator::setup / forward：cv1 CBS → 3×MaxPool(5, stride=1,
// padding=2) → Concat(4, axis=1) → cv2 CBS。断言 = 自定义域计数 0 + 标准算子集合
// + 图同构/同 plan_hash + 完整张量 max_abs。
DEBUG_TEST(roundtrip, sppf_standard_decomposition_parity) {
    const std::filesystem::path tmp =
        std::filesystem::temp_directory_path() / "mylib_t4b1_sppf.onnx";
    const RoundtripFacts f =
        run_roundtrip(make_sppf_ir(8, 8, 4, 5), {1, 8, 16, 16}, 61, "t4b1-sppf", tmp, true);
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    if (!f.detail.empty()) std::cout << "[t4b1-sppf] fail: " << f.detail << std::endl;

    DEBUG_ASSERT_TRUE(f.canonical_ok);
    DEBUG_ASSERT_TRUE(f.compile1_ok);
    DEBUG_ASSERT_TRUE(f.forward1_ok);
    DEBUG_ASSERT_TRUE(f.export_ok);
    DEBUG_ASSERT_TRUE(f.parse_ok);
    DEBUG_ASSERT_TRUE(f.import_ok);
    DEBUG_ASSERT_TRUE(f.compile2_ok);
    DEBUG_ASSERT_TRUE(f.bind2_ok);
    DEBUG_ASSERT_TRUE(f.forward2_ok);

    // 质量门：sppf 分解后自定义域计数 = 0，且 opset_import 不含 com.mylib.v3
    DEBUG_EXPECT_EQ(f.custom_nodes, static_cast<std::size_t>(0));
    DEBUG_EXPECT_EQ(f.parsed_custom, static_cast<std::size_t>(0));
    DEBUG_EXPECT_FALSE(f.has_custom_opset);
    for (const char* want : {"Conv", "BatchNormalization", "Sigmoid", "Mul", "MaxPool",
                             "Concat"}) {
        if (f.op_types.count(want) == 0) {
            std::cout << "[t4b1-sppf] 缺标准算子: " << want << std::endl;
        }
        DEBUG_EXPECT_TRUE(f.op_types.count(want) != 0);
    }
    // 三连 MaxPool 事实：4 路 Concat 的形态事实由 matcher 的结构判定反证，这里只核
    // 算子集合与节点数（1 个 sppf = cv1 Conv/BN/Sigmoid/Mul + 3 MaxPool + Concat +
    // cv2 Conv/BN/Sigmoid/Mul = 12 个标准节点）。
    DEBUG_EXPECT_EQ(f.ir2_nodes, f.ir_nodes);
    DEBUG_EXPECT_EQ(f.ir2_nodes, static_cast<std::size_t>(1));
    DEBUG_EXPECT_STREQ(f.ir_hash_b.c_str(), f.ir_hash_a.c_str());
    DEBUG_EXPECT_STREQ(f.plan_hash2.c_str(), f.plan_hash1.c_str());

    DEBUG_EXPECT_EQ(f.out_len2, f.out_len1);
    std::cout << "[t4b1-sppf] full-tensor max_abs=" << f.max_abs
              << " len1=" << f.out_len1 << " len2=" << f.out_len2
              << " custom=" << f.custom_nodes << std::endl;
    DEBUG_EXPECT_TRUE(f.max_abs == 0.0f);
}

// ── H1) detect_head（T4-B2，branch_depth=1）：标准域分解 + 同权重前向对拍 ──────
// 分解口径逐层对 DetectHeadOperator::setup / forward_multi：每尺度 cls/reg 各一个
// 1x1 尾（depth=1 时整条分支就是它），逐尺度展平 → 跨尺度 Concat(axis=2) →
// 单份 DFL（Reshape/Transpose/Softmax/Conv(arange 权重)/Reshape）→ cls Sigmoid →
// 出口 Concat([dbox, cls], axis=1)。
DEBUG_TEST(roundtrip, detect_head_standard_decomposition_parity_depth1) {
    const std::filesystem::path tmp =
        std::filesystem::temp_directory_path() / "mylib_t4b2_detect_head_d1.onnx";
    // in_c=8 / nc=4 / reg_max=4 / 三尺度 16→8→4 ⇒ 锚点 336；
    // branch_depth=1 时 matcher 会把分支通道回写成 {nc,...} / {4*reg_max,...}。
    const RoundtripFacts f = run_roundtrip(make_detect_head_ir(8, 4, 4, 1, 4, 16),
                                          {1, 8, 16, 16}, 71, "t4b2-dh-d1", tmp, true);
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    if (!f.detail.empty()) std::cout << "[t4b2-dh-d1] fail: " << f.detail << std::endl;

    DEBUG_ASSERT_TRUE(f.canonical_ok);
    DEBUG_ASSERT_TRUE(f.compile1_ok);
    DEBUG_ASSERT_TRUE(f.forward1_ok);
    DEBUG_ASSERT_TRUE(f.export_ok);
    DEBUG_ASSERT_TRUE(f.parse_ok);
    DEBUG_ASSERT_TRUE(f.import_ok);
    DEBUG_ASSERT_TRUE(f.compile2_ok);
    DEBUG_ASSERT_TRUE(f.bind2_ok);
    DEBUG_ASSERT_TRUE(f.forward2_ok);

    // depth=1：分支里没有 BN/SiLU，标准子图 = 6 个 1x1 尾 Conv + 6 Reshape +
    // 1 reg Concat + 1 Reshape + 1 Transpose + 1 Softmax + 1 DFL Conv + 1 Reshape +
    // 1 cls Concat + 1 Sigmoid + 1 出口 Concat = 21 个节点；加三尺度 CBS 三连 12 个 = 33。
    // （图里的 BatchNormalization / Mul 只来自尺度特征图的三条 CBS，检测头本身不产它们）
    expect_detect_head_standard(f, "t4b2-dh-d1",
                                {"Conv", "Reshape", "Transpose", "Softmax", "Concat",
                                 "Sigmoid"},
                                static_cast<std::size_t>(33));
}

// ── H2) detect_head（T4-B2，branch_depth=3）：CBS×2 + 1x1 尾 + DFL ─────────────
// 中间通道显式取非缺省值（cls 12 / reg 20），证明通道口径来自 IR params（与 setup 的
// 缺省公式区分），且权重槽按 CompositeOperator::parameters() 的递归序逐支对上。
DEBUG_TEST(roundtrip, detect_head_standard_decomposition_parity_depth3) {
    const std::filesystem::path tmp =
        std::filesystem::temp_directory_path() / "mylib_t4b2_detect_head_d3.onnx";
    const RoundtripFacts f = run_roundtrip(make_detect_head_ir(8, 4, 4, 3, 12, 20),
                                          {1, 8, 16, 16}, 72, "t4b2-dh-d3", tmp, true);
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    if (!f.detail.empty()) std::cout << "[t4b2-dh-d3] fail: " << f.detail << std::endl;

    DEBUG_ASSERT_TRUE(f.canonical_ok);
    DEBUG_ASSERT_TRUE(f.compile1_ok);
    DEBUG_ASSERT_TRUE(f.forward1_ok);
    DEBUG_ASSERT_TRUE(f.export_ok);
    DEBUG_ASSERT_TRUE(f.parse_ok);
    DEBUG_ASSERT_TRUE(f.import_ok);
    DEBUG_ASSERT_TRUE(f.compile2_ok);
    DEBUG_ASSERT_TRUE(f.bind2_ok);
    DEBUG_ASSERT_TRUE(f.forward2_ok);

    // depth=3：每支 CBS×2 各 4 个节点（Conv/BN/Sigmoid/Mul）+ 1x1 尾 1 个 = 9 个，
    // 6 支 = 54 个；加展平/DFL/出口 15 个 = 69 个；加三尺度 CBS 三连 12 个 = 81。
    expect_detect_head_standard(f, "t4b2-dh-d3",
                                {"Conv", "BatchNormalization", "Sigmoid", "Mul", "Reshape",
                                 "Transpose", "Softmax", "Concat"},
                                static_cast<std::size_t>(81));
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
