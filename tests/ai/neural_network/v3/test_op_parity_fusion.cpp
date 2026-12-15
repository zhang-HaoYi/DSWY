// test_op_parity_fusion.cpp - T9 融合等价性 + 融合 arm 三项前置（parity.md §6）
//
// 覆盖（方案 §6 T9 门 3 + 2026-11-15 用户裁定的 C2 显式例外）：
//   ① 良态配置：融合 conv_bn_silu vs 三连 conv→bn→silu
//      —— max_abs ≤ 2e-5 且 max ULP ≤ 8（两类配置都打印实测）；
//   ② 抵消配置：max_abs ≤ 2e-5（输出域 ULP 会被 silu 在 0 附近放大，只打印不设 ULP 门）；
//   ③ 恒等 BN（γ=1 / β=0 / μ=0 / σ² 使 float(σ²+eps)==1.0f）：融合与三连
//      **逐字节相等**（折叠机制本身零误差；同时断言折叠后 w′/b′ 与源 conv 权重逐位相等）；
//   ④ yolov8n office-old 37 节点网：7 组 CBS 结构全覆盖（37→23），融合 plan 用
//      `compile::bind_weights` 的三源合成路线载权（T9 前置 b），解释器与执行器各跑一次；
//      与未融合 plan 同输入输出对比 max_abs/max_ulp/差异元素数（整网口径，如实记录）。
//   ⑤ ONNX eps 前置（T9 前置 a）：batch_norm 参数 schema 含可选 eps(float64)；ONNX
//      前端把 BatchNormalization.epsilon 写进 IR params；导出端写回 epsilon ⇒
//      IR→ONNX→IR 不丢非缺省 eps；缺省 eps 仍按 1e-5 且不进 IR params（既有 hash 不变）。
//   ⑥ bind_weights 融合路线的确定性错误码（V3W1001 缺源 / V3W1005 缺注册表）。
//
// 资产缺失（office-old 的 json+onnx 未入库）⇒ 依赖资产的用例跳过，main 返回 77
// （CTest 记 Skipped）；其余合成用例照常断言。

#include "debug/test.hpp"
#include "../asset_skip.h"
#include "test_op_parity_common.h"
#include "test_net_fusion_common.h"  // net_fusion::boxes_structure_equal（T9 S6 抽共享）

#include "AI/neural_network/config/config_parser.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/composite_operator.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/versioning/checkpoint_io.h"

#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/compile/weight_layout.h"
#include "AI/neural_network/v3/frontend/frontend.h"
#include "AI/neural_network/v3/frontend/onnx/export_ir.h"
#include "AI/neural_network/v3/frontend/onnx/frontend_onnx.h"
#include "AI/neural_network/v3/frontend/weight_bind.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/ir/serialize.h"
#include "AI/neural_network/v3/registry/builtin_rules.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "AI/neural_network/v3/run/executor.h"
#include "AI/neural_network/v3/run/interpreter.h"

#include "message/print.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

using namespace AI::neural_network;
using namespace AI::neural_network::v3;
namespace v1reg = AI::neural_network::registry;
namespace v3c = AI::neural_network::v3::compile;
namespace v3f = AI::neural_network::v3::frontend;
namespace v3r = AI::neural_network::v3::registry;
namespace v3run = AI::neural_network::v3::run;
namespace nn_rt = AI::neural_network::runtime;

namespace {

std::vector<op_parity::Row> g_rows;
constexpr int kBudget = 4;

const char* kOfficeDir = "examples/yolov8_demo/res/models/yolov8n-office-old";

std::string source_path(const std::string& rel) {
    return std::string(SOURCE_DIR) + "/" + rel;
}
std::string office_cfg_path() {
    return source_path(std::string(kOfficeDir) + "/yolov8n-office-old_config.json");
}
std::string office_onnx_path() {
    return source_path(std::string(kOfficeDir) + "/yolov8n-office-old.onnx");
}
std::vector<std::string> office_assets() {
    return {office_cfg_path(), office_onnx_path()};
}

ParamValue I(std::int64_t v) { return v; }
ParamValue D(double v) { return v; }

v3r::Registry make_folding_reg() {
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3r::ensure_builtin_fusion_rules(reg);
    return reg;
}

// ── 合成 CBS（conv→bn→silu）IR：与 test_fusion_weights 同构 ─────────────────
Ir make_cbs_ir(int in_ch, int out_ch, int ksize, bool with_eps = false,
               double eps = 1e-5) {
    Ir ir;
    ir.name = "cbs_synth";
    auto val = [](const std::string& n, const std::string& prod) {
        Value v;
        v.name = n;
        v.kind = prod.empty() ? ValueKind::input : ValueKind::activation;
        v.dtype = DType::f32;
        v.layout = Layout::nchw;
        v.producer = prod;
        return v;
    };
    ir.values.push_back(val("input", ""));
    ir.values.push_back(val("v_conv", "n_conv"));
    ir.values.push_back(val("v_bn", "n_bn"));
    ir.values.push_back(val("v_silu", "n_silu"));

    Node c;
    c.name = "n_conv";
    c.op_key = "conv2d";
    c.params = {{"in_channels", I(in_ch)}, {"out_channels", I(out_ch)},
                {"kernel_size", I(ksize)}, {"stride", I(1)}, {"padding", I(0)}};
    c.inputs = {{"input_00", "input"}};
    c.outputs = {{"output_00", "v_conv"}};

    Node bn;
    bn.name = "n_bn";
    bn.op_key = "batch_norm";
    bn.params = {{"num_features", I(out_ch)}};
    if (with_eps) bn.params["eps"] = D(eps);
    bn.inputs = {{"input_00", "v_conv"}};
    bn.outputs = {{"output_00", "v_bn"}};

    Node s;
    s.name = "n_silu";
    s.op_key = "silu";
    s.inputs = {{"input_00", "v_bn"}};
    s.outputs = {{"output_00", "v_silu"}};

    ir.nodes = {c, bn, s};
    ir.outputs = {"v_silu"};
    ir.rebuild_connectivity();
    return ir;
}

v3f::WeightTensor wt(std::vector<std::size_t> shape, std::vector<float> values) {
    v3f::WeightTensor t;
    t.shape = std::move(shape);
    t.values = std::move(values);
    return t;
}

v3f::WeightBundle make_bundle(int in_ch, int out_ch, int ksize,
                              std::vector<float> w, std::vector<float> b,
                              std::vector<float> gamma, std::vector<float> beta,
                              std::vector<float> mean, std::vector<float> var) {
    v3f::WeightBundle bundle;
    v3f::NodeWeights conv;
    conv.node = "n_conv";
    conv.params.push_back(wt({static_cast<std::size_t>(out_ch),
                              static_cast<std::size_t>(in_ch),
                              static_cast<std::size_t>(ksize),
                              static_cast<std::size_t>(ksize)},
                             std::move(w)));
    conv.params.push_back(wt({static_cast<std::size_t>(out_ch)}, std::move(b)));
    v3f::NodeWeights bn;
    bn.node = "n_bn";
    bn.params.push_back(wt({static_cast<std::size_t>(out_ch)}, std::move(gamma)));
    bn.params.push_back(wt({static_cast<std::size_t>(out_ch)}, std::move(beta)));
    bn.running_mean.push_back(wt({static_cast<std::size_t>(out_ch)}, std::move(mean)));
    bn.running_var.push_back(wt({static_cast<std::size_t>(out_ch)}, std::move(var)));
    v3f::NodeWeights silu;
    silu.node = "n_silu";
    // canonical 名升序
    bundle.nodes = {bn, conv, silu};
    return bundle;
}

Tensor make_input(int in_ch, bool positive) {
    Tensor t(std::vector<std::size_t>{1, static_cast<std::size_t>(in_ch), 8, 8});
    float* p = t.data();
    for (std::size_t i = 0; i < t.size(); ++i) {
        const int k = static_cast<int>(i);
        p[i] = positive
                   ? 0.5f + static_cast<float>(k * 29 % 101) / 100.0f
                   : static_cast<float>((k * 37 % 199) - 99) / 100.0f;
    }
    return t;
}

// 任意形状的确定性输入（office 端到端用；LCG 同 t9 口径）
Tensor make_input_shape(const std::vector<std::size_t>& shape, std::uint32_t seed) {
    std::size_t n = 1;
    for (std::size_t d : shape) n *= d;
    std::vector<float> data(n);
    std::uint32_t s = seed * 2654435761u + 7u;
    for (std::size_t i = 0; i < n; ++i) {
        s = s * 1664525u + 1013904223u;
        data[i] = (static_cast<float>((s >> 8) & 0xFFFF) / 65535.0f - 0.5f) * 2.0f;
    }
    return Tensor(shape, data);
}

// 融合/未融合两臂：编译 + 前端权重回填 + 解释器输出
struct Arm {
    ExecPlan plan;
    std::vector<Tensor> out;
};

bool run_arm(const Ir& ir, const v3f::WeightBundle& bundle, const v3r::Registry& reg,
             bool fusion, const Tensor& input, Arm& arm, std::string& err) {
    v3c::CompileOptions opts;
    opts.thread_budget = kBudget;
    opts.enable_fusion = fusion;
    auto plan_r = v3c::compile(ir, reg, opts);
    if (!plan_r.ok()) {
        err = "compile: " + plan_r.message();
        return false;
    }
    arm.plan = std::move(plan_r).value();
    auto bind_r = v3f::bind_frontend_weights(arm.plan, bundle, fusion ? &reg : nullptr);
    if (!bind_r.ok()) {
        err = "bind: " + bind_r.message();
        return false;
    }
    v3run::Interpreter interp(arm.plan);
    auto out_r = interp.forward({input});
    if (!out_r.ok()) {
        err = "interp: " + out_r.message();
        return false;
    }
    arm.out = std::move(out_r).value();
    return true;
}

// 逐字节相等（用于恒等 BN 的强断言）
bool bit_equal(const std::vector<Tensor>& a, const std::vector<Tensor>& b) {
    return op_parity::compare_outputs(a, b).bit_equal;
}

}  // namespace

class fusion_parity_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        ensure_built_in_registered();
        op_parity::ensure_pool();
    }
};

// ── 门 3①：良态（全正权重/正输入，无抵消）→ max_abs ≤ 2e-5 且 max ULP ≤ 8 ──
DEBUG_TEST_F(fusion_parity_fixture, fused_vs_three_chain_well_conditioned) {
    const v3r::Registry reg = make_folding_reg();
    const Ir ir = make_cbs_ir(4, 6, 3);
    std::vector<float> w(static_cast<std::size_t>(6 * 4 * 3 * 3));
    for (std::size_t i = 0; i < w.size(); ++i) {
        w[i] = 0.01f + static_cast<float>(static_cast<int>(i * 37 % 211)) / 300.0f;
    }
    const v3f::WeightBundle bundle =
        make_bundle(4, 6, 3, w, {0.5f, 0.45f, 0.55f, 0.4f, 0.6f, 0.5f},
                    {1.2f, 1.1f, 1.3f, 1.05f, 1.25f, 1.15f},
                    {0.05f, 0.02f, 0.08f, 0.03f, 0.06f, 0.04f},
                    {0.10f, 0.08f, 0.12f, 0.09f, 0.11f, 0.07f},
                    {0.25f, 0.20f, 0.30f, 0.22f, 0.28f, 0.26f});
    Arm three, fused;
    std::string err;
    DEBUG_ASSERT_TRUE(run_arm(ir, bundle, reg, false, make_input(4, true), three, err));
    if (!three.out.empty()) {
        // 三连 = 3 节点；融合 = 1 节点 + 融合溯源 1 条
        DEBUG_EXPECT_EQ(three.plan.nodes.size(), static_cast<std::size_t>(3));
    } else {
        std::cout << "[well] 三连臂失败: " << err << std::endl;
        return;
    }
    DEBUG_ASSERT_TRUE(run_arm(ir, bundle, reg, true, make_input(4, true), fused, err));
    if (fused.out.empty()) {
        std::cout << "[well] 融合臂失败: " << err << std::endl;
        return;
    }
    DEBUG_EXPECT_EQ(fused.plan.nodes.size(), static_cast<std::size_t>(1));
    DEBUG_EXPECT_EQ(fused.plan.fusions.size(), static_cast<std::size_t>(1));

    const op_parity::CompareResult cr =
        op_parity::compare_outputs(fused.out, three.out);
    std::cout << "[well-conditioned] elems=" << cr.elems
              << " memcmp_bit_equal=" << (cr.bit_equal ? "YES" : "NO")
              << " diff_elems=" << cr.diff_elems << " max_abs=" << cr.max_abs
              << " max_ulp=" << cr.max_ulp
              << " 口径=" << (cr.bit_equal ? "位级" : "容差例外(C2)") << std::endl;
    // C2 显式例外（仅 conv(+bn)(+silu) 折叠类）：绝对差门 + 良态 ULP 门
    DEBUG_EXPECT_LE(cr.max_abs, 2e-5);
    DEBUG_EXPECT_LE(cr.max_ulp, static_cast<std::uint32_t>(8));

    // 融合后执行器 vs 融合后解释器仍必须位级一致（执行器不引入容差）
    {
        v3run::SessionOptions so;
        so.max_inflight = 1;
        so.policy = v3run::DeliveryPolicy::ordered;
        so.use_block_kernels = true;
        v3run::Session session(fused.plan, so);
        DEBUG_ASSERT_TRUE(session.valid());
        auto out = session.run_frame({make_input(4, true)});
        DEBUG_ASSERT_TRUE(out.ok());
        if (out.ok()) {
            const op_parity::CompareResult ex =
                op_parity::compare_outputs(out.value(), fused.out);
            DEBUG_EXPECT_TRUE(ex.bit_equal);
            std::cout << "[well] executor_vs_interp bit_equal="
                      << (ex.bit_equal ? "YES" : "NO") << " diff=" << ex.diff_elems
                      << std::endl;
        }
    }

    op_parity::Row row;
    row.op = "cbs_fusion";
    row.case_name = "well_conditioned";
    row.bit_level = cr.bit_equal;
    row.max_abs = cr.max_abs;
    row.max_ulp = cr.max_ulp;
    row.diff_elems = cr.diff_elems;
    row.elems = cr.elems;
    row.cases = 2;  // 三连 + 融合
    const bool pass = cr.max_abs <= 2e-5 && cr.max_ulp <= 8;
    row.verdict = pass ? "PASS（容差门）" : "FAIL";
    g_rows.push_back(std::move(row));
    DEBUG_EXPECT_TRUE(pass);
}

// ── 门 3②：抵消配置（u 可近 0，silu 压缩放大 ULP）→ max_abs ≤ 2e-5，ULP 只记录 ──
DEBUG_TEST_F(fusion_parity_fixture, fused_vs_three_chain_cancellation) {
    const v3r::Registry reg = make_folding_reg();
    const Ir ir = make_cbs_ir(4, 6, 3);
    std::vector<float> w(static_cast<std::size_t>(6 * 4 * 3 * 3));
    for (std::size_t i = 0; i < w.size(); ++i) {
        w[i] = static_cast<float>(static_cast<int>(i * 37 % 211) - 105) / 100.0f;
    }
    const v3f::WeightBundle bundle =
        make_bundle(4, 6, 3, w, {0.3f, -0.2f, 0.15f, 0.05f, -0.35f, 0.25f},
                    {1.7f, 0.9f, 2.3f, 0.6f, 1.2f, 1.5f},
                    {0.4f, -0.3f, 0.1f, -0.15f, 0.25f, -0.05f},
                    {0.12f, -0.08f, 0.21f, -0.05f, 0.17f, 0.03f},
                    {0.85f, 1.21f, 0.64f, 1.55f, 0.92f, 1.12f});
    Arm three, fused;
    std::string err;
    DEBUG_ASSERT_TRUE(run_arm(ir, bundle, reg, false, make_input(4, false), three, err));
    if (three.out.empty()) return;
    DEBUG_ASSERT_TRUE(run_arm(ir, bundle, reg, true, make_input(4, false), fused, err));
    if (fused.out.empty()) return;

    const op_parity::CompareResult cr =
        op_parity::compare_outputs(fused.out, three.out);
    std::cout << "[cancellation] elems=" << cr.elems
              << " memcmp_bit_equal=" << (cr.bit_equal ? "YES" : "NO")
              << " diff_elems=" << cr.diff_elems << " max_abs=" << cr.max_abs
              << " max_ulp=" << cr.max_ulp
              << " 口径=" << (cr.bit_equal ? "位级" : "容差例外(C2)") << std::endl;
    // 抵消配置只设绝对差门（ULP 被 silu 近 0 压缩放大 —— 只打印实测，不设门）
    DEBUG_EXPECT_LE(cr.max_abs, 2e-5);

    op_parity::Row row;
    row.op = "cbs_fusion";
    row.case_name = "cancellation";
    row.bit_level = cr.bit_equal;
    row.max_abs = cr.max_abs;
    row.max_ulp = cr.max_ulp;
    row.diff_elems = cr.diff_elems;
    row.elems = cr.elems;
    row.cases = 2;
    row.verdict = cr.max_abs <= 2e-5 ? "PASS（绝对差门；ULP 记录）" : "FAIL";
    g_rows.push_back(std::move(row));
}

// ── 门 3③：恒等 BN（γ=1/β=0/μ=0/σ² 使 float(σ²+eps)==1）⇒ 逐字节相等 ─────
DEBUG_TEST_F(fusion_parity_fixture, fused_vs_three_chain_identity_bn_bit_exact) {
    const v3r::Registry reg = make_folding_reg();
    const Ir ir = make_cbs_ir(4, 6, 3);
    std::vector<float> w(static_cast<std::size_t>(6 * 4 * 3 * 3));
    for (std::size_t i = 0; i < w.size(); ++i) {
        w[i] = static_cast<float>(static_cast<int>(i * 53 % 197) - 98) / 200.0f;
    }
    const std::vector<float> b = {0.31f, -0.27f, 0.19f, 0.07f, -0.43f, 0.23f};
    // 恒等 BN：σ² 取 1-eps 的 float 邻域中满足 float(σ²+1e-5f)==1.0f 的值
    float id_var = static_cast<float>(1.0 - 1e-5);
    for (int k = 0; k < 8; ++k) {
        if (static_cast<float>(id_var + 1e-5f) == 1.0f) break;
        id_var = std::nextafter(id_var, -1.0f);
    }
    DEBUG_ASSERT_TRUE(static_cast<float>(id_var + 1e-5f) == 1.0f);
    const std::vector<float> gamma(6, 1.0f);
    const std::vector<float> beta(6, 0.0f);
    const std::vector<float> mean(6, 0.0f);
    const std::vector<float> var(6, id_var);
    const v3f::WeightBundle bundle =
        make_bundle(4, 6, 3, w, b, gamma, beta, mean, var);

    Arm three, fused;
    std::string err;
    DEBUG_ASSERT_TRUE(run_arm(ir, bundle, reg, false, make_input(4, false), three, err));
    if (three.out.empty()) return;
    DEBUG_ASSERT_TRUE(run_arm(ir, bundle, reg, true, make_input(4, false), fused, err));
    if (fused.out.empty()) return;

    // 先证明折叠机制零误差：折叠后 conv 权重/偏置与源逐位相等
    DEBUG_ASSERT_EQ(fused.plan.operators.size(), static_cast<std::size_t>(1));
    bool w_bit = true;
    bool b_bit = true;
    if (!fused.plan.operators.empty()) {
        auto& ps = fused.plan.operators[0]->parameters();
        if (ps.size() >= 2) {
            const Tensor& fw = ps[0]->value();
            if (fw.size() != w.size()) {
                w_bit = false;
            } else {
                w_bit = std::memcmp(fw.data(), w.data(), w.size() * sizeof(float)) == 0;
            }
            const Tensor& fb = ps[1]->value();
            if (fb.size() != b.size()) {
                b_bit = false;
            } else {
                b_bit = std::memcmp(fb.data(), b.data(), b.size() * sizeof(float)) == 0;
            }
        } else {
            w_bit = b_bit = false;
        }
    } else {
        w_bit = b_bit = false;
    }
    std::cout << "[identity-bn] sigma2=" << id_var
              << " float(sigma2+1e-5)=1.0f=YES folded_w_bit_equal="
              << (w_bit ? "YES" : "NO") << " folded_b_bit_equal="
              << (b_bit ? "YES" : "NO") << std::endl;
    DEBUG_EXPECT_TRUE(w_bit);
    DEBUG_EXPECT_TRUE(b_bit);

    const op_parity::CompareResult cr =
        op_parity::compare_outputs(fused.out, three.out);
    std::cout << "[identity-bn] elems=" << cr.elems
              << " memcmp_bit_equal=" << (cr.bit_equal ? "YES" : "NO")
              << " diff_elems=" << cr.diff_elems << " max_abs=" << cr.max_abs
              << " max_ulp=" << cr.max_ulp << std::endl;
    // 恒等 BN 下融合与三连必须逐字节相等（折叠机制本身零误差）
    DEBUG_EXPECT_TRUE(cr.bit_equal);

    op_parity::Row row;
    row.op = "cbs_fusion";
    row.case_name = "identity_bn_bit_exact";
    row.bit_level = cr.bit_equal;
    row.max_abs = cr.max_abs;
    row.max_ulp = cr.max_ulp;
    row.diff_elems = cr.diff_elems;
    row.elems = cr.elems;
    row.cases = 2;
    row.verdict = (cr.bit_equal && w_bit && b_bit) ? "PASS（位级）" : "FAIL";
    g_rows.push_back(std::move(row));
}

// ── 门 5a：batch_norm 参数 schema 含可选 eps(float64) ────────────────────────
DEBUG_TEST_F(fusion_parity_fixture, batch_norm_schema_declares_optional_eps) {
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    const v3r::OperatorDesc* bn = reg.find_operator("batch_norm");
    DEBUG_ASSERT_TRUE(bn != nullptr);
    if (!bn) return;
    bool has_eps = false;
    bool eps_float64 = false;
    bool eps_optional = false;
    for (const auto& spec : bn->params_schema) {
        if (spec.name != "eps") continue;
        has_eps = true;
        eps_float64 = spec.type == v3r::ParamType::float64;
        eps_optional = !spec.required;
    }
    std::cout << "[eps-schema] has_eps=" << (has_eps ? "YES" : "NO")
              << " float64=" << (eps_float64 ? "YES" : "NO")
              << " optional=" << (eps_optional ? "YES" : "NO") << std::endl;
    DEBUG_EXPECT_TRUE(has_eps);
    DEBUG_EXPECT_TRUE(eps_float64);
    DEBUG_EXPECT_TRUE(eps_optional);
}

// ── 门 5a：IR→ONNX→IR 保留非缺省 eps（导出端写回 epsilon） ──────────────────
DEBUG_TEST_F(fusion_parity_fixture, onnx_eps_roundtrip_preserves_non_default) {
    ensure_built_in_registered();
    auto make_ir = [](bool with_eps, double eps) {
        Ir ir;
        ir.name = "eps_roundtrip";
        auto val = [](const std::string& n, const std::string& prod) {
            Value v;
            v.name = n;
            v.kind = prod.empty() ? ValueKind::input : ValueKind::activation;
            v.dtype = DType::f32;
            v.layout = Layout::nchw;
            v.producer = prod;
            return v;
        };
        ir.values.push_back(val("input", ""));
        ir.values.push_back(val("v_conv", "n_conv"));
        ir.values.push_back(val("v_bn", "n_bn"));
        ir.values.push_back(val("v_silu", "n_silu"));
        Node c;
        c.name = "n_conv";
        c.op_key = "conv2d";
        c.params = {{"in_channels", I(3)}, {"out_channels", I(8)},
                    {"kernel_size", I(3)}, {"stride", I(1)}, {"padding", I(1)}};
        c.inputs = {{"input_00", "input"}};
        c.outputs = {{"output_00", "v_conv"}};
        Node bn;
        bn.name = "n_bn";
        bn.op_key = "batch_norm";
        bn.params = {{"num_features", I(8)}};
        if (with_eps) bn.params["eps"] = D(eps);
        bn.inputs = {{"input_00", "v_conv"}};
        bn.outputs = {{"output_00", "v_bn"}};
        Node s;
        s.name = "n_silu";
        s.op_key = "silu";
        s.inputs = {{"input_00", "v_bn"}};
        s.outputs = {{"output_00", "v_silu"}};
        ir.nodes = {c, bn, s};
        ir.outputs = {"v_silu"};
        ir.rebuild_connectivity();
        return ir;
    };
    auto make_bundle = [](std::size_t ci, std::size_t co) {
        v3f::WeightBundle b;
        v3f::NodeWeights conv;
        conv.node = "n_conv";
        conv.params.push_back(wt({co, ci * 3 * 3}, std::vector<float>(co * ci * 9, 0.01f)));
        conv.params.push_back(wt({co}, std::vector<float>(co, 0.0f)));
        v3f::NodeWeights bn;
        bn.node = "n_bn";
        bn.params.push_back(wt({co}, std::vector<float>(co, 1.0f)));
        bn.params.push_back(wt({co}, std::vector<float>(co, 0.0f)));
        bn.running_mean.push_back(wt({co}, std::vector<float>(co, 0.0f)));
        bn.running_var.push_back(wt({co}, std::vector<float>(co, 1.0f)));
        v3f::NodeWeights silu;
        silu.node = "n_silu";
        b.nodes = {bn, conv, silu};
        return b;
    };

    v3r::Registry onnx_reg;
    v3c::ensure_builtin_registered(onnx_reg);
    v3r::ensure_builtin_onnx_rules(onnx_reg);

    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "mylib_t9_parity_bn_eps.onnx";
    v3f::OnnxExportOptions eo;
    eo.input_dims = {1, 3, 8, 8};

    // (a) 非缺省 eps=0.001：导出写 epsilon，再导入后 IR params["eps"] == float(0.001)
    const Ir src = make_ir(true, 0.001);
    auto ex = v3f::export_ir_to_onnx(src, make_bundle(3, 8), path, eo);
    DEBUG_ASSERT_TRUE(ex.ok());
    if (!ex.ok()) {
        std::cout << "[eps-roundtrip] 导出失败: " << ex.message() << std::endl;
        return;
    }
    auto back = v3f::lower_onnx_file(path, &onnx_reg);
    DEBUG_ASSERT_TRUE(back.ok());
    if (!back.ok()) {
        std::cout << "[eps-roundtrip] 导入失败: " << back.message() << std::endl;
        return;
    }
    double got_eps = -1.0;
    std::size_t bn_nodes = 0;
    for (const auto& n : back.value().ir.nodes) {
        if (n.op_key != "batch_norm") continue;
        ++bn_nodes;
        auto it = n.params.find("eps");
        if (it != n.params.end()) {
            if (const auto* d = std::get_if<double>(&it->second)) got_eps = *d;
        }
    }
    const double expect_eps = static_cast<double>(0.001f);
    std::cout << "[eps-roundtrip] bn_nodes=" << bn_nodes << " eps_in_ir=" << got_eps
              << " expect=" << expect_eps
              << " bit_equal=" << (std::fabs(got_eps - expect_eps) == 0.0 ? "YES" : "NO")
              << std::endl;
    DEBUG_EXPECT_EQ(bn_nodes, static_cast<std::size_t>(1));
    DEBUG_EXPECT_TRUE(std::fabs(got_eps - expect_eps) == 0.0);

    // (b) 缺省 eps（不写 params）：导出仍写 epsilon=1e-5，导入后归一化为「无 eps 键」
    //     —— 既有 JSON/ONNX 计划的 ir_hash / plan_hash 口径不变（缺省即 1e-5）。
    const Ir src_def = make_ir(false, 1e-5);
    auto ex2 = v3f::export_ir_to_onnx(src_def, make_bundle(3, 8), path, eo);
    DEBUG_ASSERT_TRUE(ex2.ok());
    if (ex2.ok()) {
        auto back2 = v3f::lower_onnx_file(path, &onnx_reg);
        DEBUG_ASSERT_TRUE(back2.ok());
        if (back2.ok()) {
            bool has_eps_key = false;
            for (const auto& n : back2.value().ir.nodes) {
                if (n.op_key == "batch_norm" &&
                    n.params.find("eps") != n.params.end()) {
                    has_eps_key = true;
                }
            }
            std::cout << "[eps-roundtrip] default_eps_has_key="
                      << (has_eps_key ? "YES" : "NO")
                      << "（缺省归一化为不写键）" << std::endl;
            DEBUG_EXPECT_FALSE(has_eps_key);
        }
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);

    op_parity::Row row;
    row.op = "batch_norm_eps";
    row.case_name = "onnx_roundtrip";
    row.bit_level = true;  // 精确相等（float 域）
    row.max_abs = 0.0;
    row.max_ulp = 0;
    row.diff_elems = 0;
    row.elems = 1;
    row.cases = 2;
    row.verdict = "PASS";
    g_rows.push_back(std::move(row));
}

// ── 门 3④/5b/5c：office-old 37 节点网 → 7 组 CBS 融合 + 三源载权 + 双执行臂 ──
DEBUG_TEST_F(fusion_parity_fixture, office_37nodes_fusion_end_to_end) {
    if (!test_assets::missing_assets(office_assets(), false).empty()) {
        std::cout << "[office] 资产缺失 ⇒ 本用例跳过（main 出口 77）" << std::endl;
        return;
    }
    std::ifstream f(test_assets::fs_path_utf8(office_cfg_path()), std::ios::binary);
    DEBUG_ASSERT_TRUE(static_cast<bool>(f));
    if (!f) return;
    const std::string text((std::istreambuf_iterator<char>(f)),
                           std::istreambuf_iterator<char>());
    auto cfg_r = ConfigParser::parse_json(text);
    DEBUG_ASSERT_TRUE(cfg_r.ok());
    if (!cfg_r.ok()) return;
    const NetworkConfig cfg = std::move(cfg_r).value();

    auto dag_r = nn_rt::DAGBuilder::build(cfg);
    DEBUG_ASSERT_TRUE(dag_r.ok());
    if (!dag_r.ok()) return;
    auto ref = std::move(dag_r).value();
    auto load_r = CheckpointIO::load_into(
        std::filesystem::path(test_assets::fs_path_utf8(office_onnx_path())).string(),
        ref->operators);
    DEBUG_ASSERT_TRUE(load_r.ok());
    if (!load_r.ok()) return;

    const v3r::Registry reg = make_folding_reg();
    auto ir_r = v3c::lower_network_config(cfg);
    DEBUG_ASSERT_TRUE(ir_r.ok());
    if (!ir_r.ok()) return;
    const Ir& ir = ir_r.value();
    std::cout << "[office] ir_nodes=" << ir.nodes.size()
              << " ir_hash=" << ir_hash(ir) << std::endl;

    // 未融合臂（37 节点）
    v3c::CompileOptions off;
    off.thread_budget = kBudget;
    off.enable_fusion = false;  // T9 起缺省 true，本臂要未融合形态
    auto p_off_r = v3c::compile(ir, reg, off);
    DEBUG_ASSERT_TRUE(p_off_r.ok());
    if (!p_off_r.ok()) return;
    ExecPlan p_off = std::move(p_off_r).value();
    auto bind_off = v3c::bind_weights(p_off, ref->operator_names, ref->operators);
    DEBUG_ASSERT_TRUE(bind_off.ok());
    if (!bind_off.ok()) return;
    DEBUG_EXPECT_EQ(p_off.nodes.size(), static_cast<std::size_t>(37));

    // 融合臂：37 → 23（7 组 CBS）
    v3c::CompileOptions on;
    on.thread_budget = kBudget;
    on.enable_fusion = true;
    auto p_on_r = v3c::compile(ir, reg, on);
    DEBUG_ASSERT_TRUE(p_on_r.ok());
    if (!p_on_r.ok()) {
        std::cout << "[office] 融合 compile 失败: " << p_on_r.message() << std::endl;
        return;
    }
    ExecPlan p_on = std::move(p_on_r).value();
    std::size_t cbs_nodes = 0;
    std::size_t bn_nodes = 0;
    for (const auto& n : p_on.nodes) {
        if (n.op_key == "conv_bn_silu") ++cbs_nodes;
        if (n.op_key == "batch_norm") ++bn_nodes;
    }
    std::map<std::string, std::string> op_of_ir_node;
    for (const auto& n : ir.nodes) op_of_ir_node[n.name] = n.op_key;
    bool chains_ok = p_on.fusions.size() == 7;
    for (const auto& fu : p_on.fusions) {
        if (fu.sources.size() != 3) chains_ok = false;
        if (fu.sources.size() == 3) {
            if (op_of_ir_node[fu.sources[0]] != "conv2d" ||
                op_of_ir_node[fu.sources[1]] != "batch_norm" ||
                op_of_ir_node[fu.sources[2]] != "silu") {
                chains_ok = false;
            }
        }
    }
    std::cout << "[office] fused_nodes=" << p_on.nodes.size()
              << " fusions=" << p_on.fusions.size() << " conv_bn_silu=" << cbs_nodes
              << " batch_norm=" << bn_nodes << " chains_ok="
              << (chains_ok ? "YES" : "NO") << std::endl;
    DEBUG_EXPECT_EQ(p_on.nodes.size(), static_cast<std::size_t>(23));
    DEBUG_EXPECT_EQ(p_on.fusions.size(), static_cast<std::size_t>(7));
    DEBUG_EXPECT_EQ(cbs_nodes, static_cast<std::size_t>(7));
    DEBUG_EXPECT_EQ(bn_nodes, static_cast<std::size_t>(0));
    DEBUG_EXPECT_TRUE(chains_ok);

    // 门 5b：v1 算子表路线的融合三源载权（不要求源算子数 == 节点数）
    auto bind_on = v3c::bind_weights(p_on, ref->operator_names, ref->operators, &reg);
    DEBUG_ASSERT_TRUE(bind_on.ok());
    if (!bind_on.ok()) {
        std::cout << "[office] 融合载权失败: " << bind_on.message() << std::endl;
        return;
    }
    std::cout << "[office] fold_bind nodes_bound=" << bind_on.value().nodes_bound
              << " folded=" << bind_on.value().folded_nodes
              << " fold_sources=" << bind_on.value().fold_source_nodes
              << " tensors=" << bind_on.value().tensors_copied
              << " elems=" << bind_on.value().elements_copied << std::endl;
    DEBUG_EXPECT_EQ(bind_on.value().folded_nodes, 7);
    DEBUG_EXPECT_EQ(bind_on.value().fold_source_nodes,
                    static_cast<std::size_t>(21));
    DEBUG_EXPECT_EQ(bind_on.value().nodes_bound, 23);

    const Tensor input = make_input_shape({1, 3, 160, 160}, 160);
    v3run::Interpreter interp_off(p_off);
    auto out_off = interp_off.forward({input});
    DEBUG_ASSERT_TRUE(out_off.ok());
    if (!out_off.ok()) return;
    v3run::Interpreter interp_on(p_on);
    auto out_on = interp_on.forward({input});
    DEBUG_ASSERT_TRUE(out_on.ok());
    if (!out_on.ok()) return;

    // 融合执行器（块内核开 + inline auto） vs 融合解释器：必须位级（执行器无容差）
    v3run::SessionOptions so;
    so.max_inflight = 1;
    so.policy = v3run::DeliveryPolicy::ordered;
    so.use_block_kernels = true;
    v3run::Session session(p_on, so);
    DEBUG_ASSERT_TRUE(session.valid());
    auto out_ex = session.run_frame({input});
    DEBUG_ASSERT_TRUE(out_ex.ok());
    if (!out_ex.ok()) return;
    const op_parity::CompareResult ex_cr =
        op_parity::compare_outputs(out_ex.value(), out_on.value());
    std::cout << "[office] executor_fused_vs_interp_fused bit_equal="
              << (ex_cr.bit_equal ? "YES" : "NO") << " diff=" << ex_cr.diff_elems
              << " elems=" << ex_cr.elems << " max_abs=" << ex_cr.max_abs
              << std::endl;
    DEBUG_EXPECT_TRUE(ex_cr.bit_equal);

    // 整网融合 vs 未融合：非单 CBS 组，误差可跨组累积 —— 如实记录（门 3 的
    // 2e-5 阈值在单组用例①中断言；整网只做记录 + 宽松健全性界）。
    const op_parity::CompareResult net_cr =
        op_parity::compare_outputs(out_on.value(), out_off.value());
    std::cout << "[office] net_fused_vs_unfused elems=" << net_cr.elems
              << " memcmp_bit_equal=" << (net_cr.bit_equal ? "YES" : "NO")
              << " diff_elems=" << net_cr.diff_elems
              << " max_abs=" << net_cr.max_abs << " max_ulp=" << net_cr.max_ulp
              << " 口径=整网非单组（不宣称位级）" << std::endl;
    DEBUG_EXPECT_LE(net_cr.max_abs, 1e-3);  // 健全性界（非融合门）

    // T9 S6：检测结果级硬断言（与 GPU 档 test_gpu_net_fusion_parity.cpp 共用
    // net_fusion::boxes_structure_equal）——office = 80 类 / reg_max=16，
    // 与 GPU 档缺省同源；判据口径见 test_net_fusion_common.h。
    // 注：本档输入是 1×3×160×160，输出 75600 元素 ⇒ 位置数 = 75600/144 = 525
    // （GPU 档用 640 输入才得到 8400），故此处只断言 ok + 位置数自洽。
    const net_fusion::BoxStructure bs = net_fusion::boxes_structure_equal(
        out_on.value(), out_off.value(), 80, 16);
    std::cout << "[office] boxes_structure: outputs=" << bs.outputs
              << " num_classes=80 reg_max=16 positions=" << bs.blocks_compared
              << " equal=" << (bs.ok ? "YES" : "NO")
              << (bs.err.empty() ? "" : " err=") << bs.err << std::endl;
    DEBUG_EXPECT_TRUE(bs.ok);
    DEBUG_EXPECT_EQ(bs.blocks_compared, static_cast<int>(net_cr.elems / 144));

    {
        op_parity::Row row;
        row.op = "cbs_fusion";
        row.case_name = "office37_to_23_net";
        row.bit_level = net_cr.bit_equal;
        row.max_abs = net_cr.max_abs;
        row.max_ulp = net_cr.max_ulp;
        row.diff_elems = net_cr.diff_elems;
        row.elems = net_cr.elems;
        row.cases = 2;
        row.verdict = net_cr.max_abs <= 2e-5
                          ? "记录（整网 ≤2e-5）"
                          : "记录（整网 >2e-5，口径见 parity.md）";
        g_rows.push_back(std::move(row));
    }
    {
        op_parity::Row row;
        row.op = "executor_vs_interp";
        row.case_name = "fused23_office@160";
        row.bit_level = ex_cr.bit_equal;
        row.max_abs = ex_cr.max_abs;
        row.max_ulp = ex_cr.max_ulp;
        row.diff_elems = ex_cr.diff_elems;
        row.elems = ex_cr.elems;
        row.cases = 2;
        row.verdict = ex_cr.bit_equal ? "PASS" : "FAIL";
        g_rows.push_back(std::move(row));
    }
}

// ── 门 5b：bind_weights 融合路线的确定性错误码 + 成功合成 ───────────────────
DEBUG_TEST_F(fusion_parity_fixture, bind_weights_fusion_deterministic_codes) {
    const v3r::Registry reg = make_folding_reg();
    const Ir ir = make_cbs_ir(2, 2, 1);
    v3c::CompileOptions opts;
    opts.thread_budget = kBudget;
    opts.enable_fusion = true;
    auto p = v3c::compile(ir, reg, opts);
    DEBUG_ASSERT_TRUE(p.ok());
    if (!p.ok()) return;
    DEBUG_ASSERT_EQ(p.value().fusions.size(), static_cast<std::size_t>(1));

    // 源算子表：v1 conv/bn/silu（同结构、带确定性权重）
    auto make_src = [](const char* type) {
        auto cr = v1reg::OperatorRegistry::create(type);
        return cr.ok() ? cr.value() : std::shared_ptr<OperatorBase>();
    };
    auto conv = make_src("conv2d");
    auto bn = make_src("batch_norm");
    auto silu = make_src("silu");
    DEBUG_ASSERT_TRUE(conv && bn && silu);
    if (!conv || !bn || !silu) return;
    OperatorConfig ccfg;
    ccfg.type = "conv2d";
    ccfg.params["in_channels"] = 2;
    ccfg.params["out_channels"] = 2;
    ccfg.params["kernel_size"] = 1;
    ccfg.params["stride"] = 1;
    ccfg.params["padding"] = 0;
    DEBUG_ASSERT_TRUE(
        static_cast<operators::Conv2dOperator&>(*conv).setup(ccfg).ok());
    OperatorConfig bcfg;
    bcfg.type = "batch_norm";
    bcfg.params["num_features"] = 2;
    DEBUG_ASSERT_TRUE(
        static_cast<operators::BatchNormOperator&>(*bn).setup(bcfg).ok());
    // 确定性权重
    auto fill = [](OperatorBase* op, std::uint32_t seed) {
        for (std::size_t pi = 0; pi < op->parameters().size(); ++pi) {
            Tensor& t = op->parameters()[pi]->value();
            for (std::size_t i = 0; i < t.size(); ++i) {
                t.data()[i] = static_cast<float>(
                    (static_cast<int>(i + pi * 7 + seed) % 51) - 25) / 100.0f;
            }
            op->parameters()[pi]->touch();
        }
    };
    fill(conv.get(), 1);
    fill(bn.get(), 2);
    auto& bno = static_cast<operators::BatchNormOperator&>(*bn);
    core::aligned_vector<float> mean(2), var(2);
    mean[0] = 0.1f;
    mean[1] = -0.1f;
    var[0] = 1.2f;
    var[1] = 0.8f;
    DEBUG_ASSERT_TRUE(bno.set_running(mean, var).ok());

    const std::vector<std::string> names = {"n_conv", "n_bn", "n_silu"};
    std::vector<std::shared_ptr<OperatorBase>> ops = {conv, bn, silu};

    // (a) 成功：3 源 → 1 融合节点，folded=1 / fold_sources=3
    {
        auto bind = v3c::bind_weights(p.value(), names, ops, &reg);
        DEBUG_ASSERT_TRUE(bind.ok());
        if (!bind.ok()) {
            std::cout << "[bind-fusion] 成功臂失败: " << bind.message() << std::endl;
            return;
        }
        DEBUG_EXPECT_EQ(bind.value().folded_nodes, 1);
        DEBUG_EXPECT_EQ(bind.value().fold_source_nodes, static_cast<std::size_t>(3));
        v3run::Interpreter interp(p.value());
        auto out = interp.forward({make_input(2, false)});
        DEBUG_EXPECT_TRUE(out.ok());
        std::cout << "[bind-fusion] ok nodes_bound=" << bind.value().nodes_bound
                  << " folded=" << bind.value().folded_nodes << " tensors="
                  << bind.value().tensors_copied << " out_ok="
                  << (out.ok() ? "YES" : "NO") << std::endl;
        op_parity::Row row;
        row.op = "bind_weights_fusion";
        row.case_name = "success_3to1";
        row.bit_level = true;
        row.cases = 1;
        row.verdict = out.ok() ? "PASS" : "FAIL";
        g_rows.push_back(std::move(row));
    }
    // (b) 缺源算子（少 silu）：V3W1001 + 完整缺失清单
    {
        const std::vector<std::string> missing_names = {"n_conv", "n_bn"};
        std::vector<std::shared_ptr<OperatorBase>> missing_ops = {conv, bn};
        auto bind = v3c::bind_weights(p.value(), missing_names, missing_ops, &reg);
        const bool hit = !bind.ok() && bind.message().find("V3W1001") != std::string::npos &&
                         bind.message().find("n_silu") != std::string::npos;
        std::cout << "[bind-fusion] missing_source hit_V3W1001=" << (hit ? "YES" : "NO")
                  << " msg=" << bind.message() << std::endl;
        DEBUG_EXPECT_TRUE(!bind.ok());
        DEBUG_EXPECT_TRUE(hit);
        op_parity::Row row;
        row.op = "bind_weights_fusion";
        row.case_name = "missing_source_V3W1001";
        row.bit_level = false;
        row.cases = 1;
        row.verdict = hit ? "PASS" : "FAIL";
        g_rows.push_back(std::move(row));
    }
    // (c) 缺注册表：V3W1005（不静默跳过合成）
    {
        auto bind = v3c::bind_weights(p.value(), names, ops, nullptr);
        const bool hit = !bind.ok() && bind.message().find("V3W1005") != std::string::npos;
        std::cout << "[bind-fusion] no_registry hit_V3W1005=" << (hit ? "YES" : "NO")
                  << " msg=" << bind.message() << std::endl;
        DEBUG_EXPECT_TRUE(!bind.ok());
        DEBUG_EXPECT_TRUE(hit);
        op_parity::Row row;
        row.op = "bind_weights_fusion";
        row.case_name = "no_registry_V3W1005";
        row.bit_level = false;
        row.cases = 1;
        row.verdict = hit ? "PASS" : "FAIL";
        g_rows.push_back(std::move(row));
    }
}

int main(int argc, char** argv) {
    // stdout 可复现：线程池 init 的 INFO 行带线程 id 前缀（跨进程变化），关掉前缀
    // （纯日志呈现设置；不影响断言与执行路径）。
    MES::get_thread_id_enable() = false;
    debug::test::init(&argc, argv);
    const int rc = debug::test::run_all_tests();
    const int report_fail = op_parity::print_report(
        g_rows, "T9 融合等价性（C2 显式例外：容差门 + 恒等 BN 位级）");
    if (rc != 0) return rc;  // 真实断言失败优先，绝不被资产跳过码掩盖
    if (report_fail != 0) return 1;
    return test_assets::missing_assets_exit_code(
        test_assets::missing_assets(office_assets(), /*verbose=*/false));
}
