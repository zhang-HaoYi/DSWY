// test_fusion_weights.cpp - T9 前置 D：conv_bn_silu 三源权重合成（实现轮用例）
//
// 覆盖（方案 §6 T9 前置 D / 用户 2026-11-15 裁定）：
//   ① 合成公式正确性：手算小例子逐位对拍（含 eps / γ=1,β=0 退化 / 多通道）
//   ② 载权打通：融合 plan（3 源节点 → 1 个 conv_bn_silu 节点）可 bind、可执行，
//      权重张量数正确（4 个参数槽 + 1 组 BN running 统计）；
//      不启用融合时旧口径 V3W1001「37 vs 23」不再出现（本用例为 3 vs 1 的同型）
//   ③ 与未融合三连（conv→bn→silu）的数值对比：**逐字节 memcmp + ULP 分布实测**，
//      断言按实测口径写（阈值可翻红），并在日志里如实打印「位级 / 非位级」
//   ④ 显式关闭：enable_fusion 缺省 true（T9 起；T9 前缺省 false）⇒ 显式 false
//      才回到未融合形态，计划形态与 plan_hash 不变；
//      缺省（或显式 true）折成 conv_bn_silu（两条路径 plan_hash 必然不同）
//
// 口径（与 parity.md 同源）：
//   scale_o = γ_o / sqrt(σ²_o + eps)     —— double 逐通道
//   w'_o    = w_o * scale_o              —— double 乘后最后一次舍入到 float
//   b'_o    = (b_o - μ_o) * scale_o + β_o
// 融合节点的残差 BN 固定为 γ=1、β=0、μ=0、σ²=1-eps（FP32 下 σ²+eps 恰为 1.0f
// ⇒ inv_std==1.0f，逐元素 u=z 位级恒等），因此**数值差异只来自权重折叠**。
//
// 全部用合成确定性数据（不依赖 res/ 资产）。

#include "debug/test.hpp"

#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/operator_registry.h"

#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/frontend/frontend.h"
#include "AI/neural_network/v3/frontend/weight_bind.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/registry/builtin_rules.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "AI/neural_network/v3/run/interpreter.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

using namespace AI::neural_network;
using namespace AI::neural_network::v3;
namespace v3c = AI::neural_network::v3::compile;
namespace v3f = AI::neural_network::v3::frontend;
namespace v3r = AI::neural_network::v3::registry;
namespace v3run = AI::neural_network::v3::run;

namespace {

constexpr int kBudget = 4;  // 固定线程预算（不依赖硬件，plan_hash 可取证）

ParamValue I(std::int64_t v) { return v; }
ParamValue D(double v) { return v; }

v3r::Registry make_folding_reg() {
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3r::ensure_builtin_fusion_rules(reg);
    return reg;
}

// float 的 ULP 距离（单调整型映射：跨 0 / 负数正确）
std::uint32_t ulp_bits(float x) {
    std::uint32_t u = 0;
    std::memcpy(&u, &x, sizeof(u));
    return (u & 0x80000000u) ? (~u + 1u) : (u | 0x80000000u);
}
std::uint32_t ulp_diff(float a, float b) {
    const std::uint32_t x = ulp_bits(a);
    const std::uint32_t y = ulp_bits(b);
    return x > y ? x - y : y - x;
}

// 从注册表取 CBS 融合规则的权重合成入口（同时验证权重合成入口确实挂在规则上）
v3r::WeightFoldFn fusion_fold_fn(const v3r::Registry& reg) {
    const v3r::FusionRule* rule = reg.find_fusion("fold_cbs_conv_bn_silu");
    DEBUG_ASSERT_TRUE(rule != nullptr);
    if (!rule) return {};
    DEBUG_ASSERT_TRUE(static_cast<bool>(rule->weight_fold));
    return rule->weight_fold;
}

v3r::FoldTensor make_fold_tensor(std::vector<std::size_t> shape,
                                 std::vector<float> values) {
    v3r::FoldTensor t;
    t.shape = std::move(shape);
    t.values = std::move(values);
    return t;
}

// 合成一个 1×1 conv（O=2,I=2）→ BN → SiLU 的 IR（含权重包可对齐的 canonical 名）
Ir make_cbs_ir(int in_ch, int out_ch, int ksize) {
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
                {"kernel_size", I(ksize)}, {"stride", I(1)},
                {"padding", I(0)}};
    c.inputs = {{"input_00", "input"}};
    c.outputs = {{"output_00", "v_conv"}};

    Node bn;
    bn.name = "n_bn";
    bn.op_key = "batch_norm";
    bn.params = {{"num_features", I(out_ch)}};  // eps 缺省 = 1e-5（batch_norm 缺省）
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

// 三源权重包：conv(weight,bias) + bn(γ,β + running μ,σ²) + silu(空)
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
    // 按 canonical 名升序（WeightBundle 规范化口径）
    bundle.nodes = {bn, conv, silu};
    return bundle;
}

// 确定性输入（1×in_ch×8×8），取值范围 ±1，避免 silu 溢出让 ULP 失真
Tensor make_input(int in_ch) {
    Tensor t(std::vector<std::size_t>{1, static_cast<std::size_t>(in_ch), 8, 8});
    float* p = t.data();
    for (std::size_t i = 0; i < t.size(); ++i) {
        const int k = static_cast<int>(i);
        p[i] = static_cast<float>((k * 37 % 199) - 99) / 100.0f;
    }
    return t;
}

// 良态输入（全正、无抵消）：1×in_ch×8×8，取值 [0.5, 1.5]
Tensor make_input_positive(int in_ch) {
    Tensor t(std::vector<std::size_t>{1, static_cast<std::size_t>(in_ch), 8, 8});
    float* p = t.data();
    for (std::size_t i = 0; i < t.size(); ++i) {
        p[i] = 0.5f + static_cast<float>(static_cast<int>(i * 29 % 101)) / 100.0f;
    }
    return t;
}

}  // namespace

class fusion_weights_fixture : public debug::test::test_fixture {
protected:
    void set_up() override { ensure_built_in_registered(); }
};

// ── ① 手算小例子：逐位对拍 w'/b' 与残差恒等 BN ─────────────────────────────
DEBUG_TEST_F(fusion_weights_fixture, fold_formula_hand_example) {
    // conv 1×1，O=2，I=2；weight = [0.5, -1.5 | 2.0, 0.25]，bias = [1.0, -2.0]
    // BN：γ=[2.0, 0.5]，β=[0.5, -1.0]，μ=[0.25, 0.5]，σ²=[3.75, 0.75]，eps=0.25
    // ⇒ scale_0 = 2/sqrt(4) = 1；scale_1 = 0.5/sqrt(1) = 0.5
    // ⇒ w' = [0.5, -1.5 | 1.0, 0.125]
    // ⇒ b' = [(1.0-0.25)*1+0.5, (-2.0-0.5)*0.5+(-1.0)] = [1.25, -2.25]
    std::vector<v3r::FoldSourceNode> chain(3);
    chain[0].op_key = "conv2d";
    chain[0].params = {{"in_channels", I(2)}, {"out_channels", I(2)},
                       {"kernel_size", I(1)}};
    chain[0].param_tensors.push_back(make_fold_tensor({2, 2, 1, 1}, {0.5f, -1.5f, 2.0f, 0.25f}));
    chain[0].param_tensors.push_back(make_fold_tensor({2}, {1.0f, -2.0f}));

    chain[1].op_key = "batch_norm";
    chain[1].params = {{"num_features", I(2)}, {"eps", D(0.25)}};
    chain[1].param_tensors.push_back(make_fold_tensor({2}, {2.0f, 0.5f}));
    chain[1].param_tensors.push_back(make_fold_tensor({2}, {0.5f, -1.0f}));
    chain[1].running_mean.push_back(make_fold_tensor({2}, {0.25f, 0.5f}));
    chain[1].running_var.push_back(make_fold_tensor({2}, {3.75f, 0.75f}));

    chain[2].op_key = "silu";

    auto reg0 = make_folding_reg();
    auto fold = fusion_fold_fn(reg0);
    auto r = fold(chain);
    DEBUG_ASSERT_TRUE(r.ok());
    if (!r.ok()) {
        std::cout << "[fold] 失败: " << r.message() << std::endl;
        return;
    }
    const v3r::FoldResult& fr = r.value();
    DEBUG_ASSERT_EQ(fr.param_tensors.size(), static_cast<std::size_t>(4));
    DEBUG_EXPECT_EQ(fr.param_tensors[0].values.size(), static_cast<std::size_t>(4));

    // w' 与 b' 逐位等于手算值（这些数在 binary32 下精确可表示）
    const float w_expect[4] = {0.5f, -1.5f, 1.0f, 0.125f};
    for (int i = 0; i < 4; ++i) {
        DEBUG_EXPECT_TRUE(fr.param_tensors[0].values[static_cast<std::size_t>(i)] ==
                          w_expect[i]);
    }
    DEBUG_EXPECT_TRUE(fr.param_tensors[1].values[0] == 1.25f);
    DEBUG_EXPECT_TRUE(fr.param_tensors[1].values[1] == -2.25f);

    // 残差恒等 BN：γ=1、β=0、μ=0、σ² 使 (σ²+kCbsInnerBnEps)==1.0f（位级恒等）
    DEBUG_EXPECT_TRUE(fr.param_tensors[2].values[0] == 1.0f);
    DEBUG_EXPECT_TRUE(fr.param_tensors[2].values[1] == 1.0f);
    DEBUG_EXPECT_TRUE(fr.param_tensors[3].values[0] == 0.0f);
    DEBUG_EXPECT_TRUE(fr.param_tensors[3].values[1] == 0.0f);
    DEBUG_EXPECT_TRUE(fr.running_mean.size() == 1 && fr.running_var.size() == 1);
    const float var_id = fr.running_var[0].values[0];
    DEBUG_EXPECT_TRUE(fr.running_mean[0].values[0] == 0.0f);
    DEBUG_EXPECT_TRUE(fr.running_mean[0].values[1] == 0.0f);
    DEBUG_EXPECT_TRUE(static_cast<float>(var_id + 1e-5f) == 1.0f);
    std::cout << "[fold] w'=[0.5,-1.5,1,0.125] b'=[1.25,-2.25] "
              << "sigma2_residual=" << var_id << std::endl;
}

// ── ① 退化形：γ=1、β=0、μ=0、σ²=1（eps 缺省 1e-5 ⇒ 非位级恒等，scale≈1-5e-6） ──
DEBUG_TEST_F(fusion_weights_fixture, fold_degenerate_gamma1_beta0) {
    std::vector<v3r::FoldSourceNode> chain(3);
    chain[0].op_key = "conv2d";
    chain[0].params = {{"out_channels", I(1)}, {"kernel_size", I(1)}};
    chain[0].param_tensors.push_back(make_fold_tensor({1, 1, 1, 1}, {1.0f}));
    chain[0].param_tensors.push_back(make_fold_tensor({1}, {0.0f}));
    chain[1].op_key = "batch_norm";
    chain[1].params = {{"num_features", I(1)}};  // eps 缺省
    chain[1].param_tensors.push_back(make_fold_tensor({1}, {1.0f}));
    chain[1].param_tensors.push_back(make_fold_tensor({1}, {0.0f}));
    chain[1].running_mean.push_back(make_fold_tensor({1}, {0.0f}));
    chain[1].running_var.push_back(make_fold_tensor({1}, {1.0f}));
    chain[2].op_key = "silu";

    auto reg0 = make_folding_reg();
    auto fold = fusion_fold_fn(reg0);
    auto r = fold(chain);
    DEBUG_ASSERT_TRUE(r.ok());
    if (!r.ok()) return;
    const double scale = 1.0 / std::sqrt(1.0 + 1e-5);  // double 口径
    const float w_expect = static_cast<float>(1.0 * scale);
    const float b_expect = static_cast<float>((0.0 - 0.0) * scale + 0.0);
    DEBUG_EXPECT_TRUE(r.value().param_tensors[0].values[0] == w_expect);
    DEBUG_EXPECT_TRUE(r.value().param_tensors[1].values[0] == b_expect);
    // 明确记录：退化形下 scale != 1（eps 参与），与「恒等 BN 消除」不同口径
    DEBUG_EXPECT_TRUE(r.value().param_tensors[0].values[0] != 1.0f);
    std::cout << "[fold] degenerate scale=" << scale
              << " w'=" << r.value().param_tensors[0].values[0] << std::endl;
}

// ── ① 多通道：通道间不串（γ 换位 ⇒ 对应通道 w' 换位） ──────────────────────
DEBUG_TEST_F(fusion_weights_fixture, fold_multichannel_no_channel_crosstalk) {
    // O=3，每通道 kernel=1×1，w = [1,1,1]，σ²+eps 分别为 1/4/9（eps=0）
    std::vector<v3r::FoldSourceNode> chain(3);
    chain[0].op_key = "conv2d";
    chain[0].params = {{"out_channels", I(3)}, {"kernel_size", I(1)}};
    chain[0].param_tensors.push_back(make_fold_tensor({3, 1, 1, 1}, {1.0f, 1.0f, 1.0f}));
    chain[0].param_tensors.push_back(make_fold_tensor({3}, {0.0f, 0.0f, 0.0f}));
    chain[1].op_key = "batch_norm";
    chain[1].params = {{"num_features", I(3)}, {"eps", D(0.0)}};
    chain[1].param_tensors.push_back(make_fold_tensor({3}, {2.0f, 3.0f, 4.0f}));  // γ
    chain[1].param_tensors.push_back(make_fold_tensor({3}, {0.0f, 0.0f, 0.0f}));  // β
    chain[1].running_mean.push_back(make_fold_tensor({3}, {0.0f, 0.0f, 0.0f}));
    chain[1].running_var.push_back(make_fold_tensor({3}, {1.0f, 4.0f, 9.0f}));
    chain[2].op_key = "silu";

    auto reg0 = make_folding_reg();
    auto fold = fusion_fold_fn(reg0);
    auto r = fold(chain);
    DEBUG_ASSERT_TRUE(r.ok());
    if (!r.ok()) return;
    const std::vector<float>& w = r.value().param_tensors[0].values;
    // scale = [2/1, 3/2, 4/3] ⇒ w' = [2, 1.5, 4/3]
    DEBUG_EXPECT_TRUE(w[0] == 2.0f);
    DEBUG_EXPECT_TRUE(w[1] == 1.5f);
    DEBUG_EXPECT_TRUE(w[2] == static_cast<float>(4.0 / 3.0));
    // 串通道检测：任一通道的 scale 若被邻居污染，上面三项必有一项不等
    std::cout << "[fold] multichannel w'=[" << w[0] << "," << w[1] << "," << w[2]
              << "]" << std::endl;
}

// ── ② 载权打通：3 源节点 → 1 个 conv_bn_silu，bind + 执行 ────────────────────
DEBUG_TEST_F(fusion_weights_fixture, fused_plan_binds_and_runs) {
    auto reg = make_folding_reg();
    const Ir ir = make_cbs_ir(2, 2, 1);
    v3c::CompileOptions opts;
    opts.thread_budget = kBudget;
    opts.enable_fusion = true;

    auto plan = v3c::compile(ir, reg, opts);
    DEBUG_ASSERT_TRUE(plan.ok());
    if (!plan.ok()) {
        std::cout << "[bind] compile 失败: " << plan.message() << std::endl;
        return;
    }
    DEBUG_ASSERT_EQ(plan.value().nodes.size(), static_cast<std::size_t>(1));
    DEBUG_EXPECT_EQ(plan.value().nodes[0].op_key, std::string("conv_bn_silu"));
    DEBUG_ASSERT_EQ(plan.value().fusions.size(), static_cast<std::size_t>(1));
    DEBUG_EXPECT_EQ(plan.value().fusions[0].sources.size(), static_cast<std::size_t>(3));

    auto bundle = make_bundle(2, 2, 1, {0.5f, -1.5f, 2.0f, 0.25f}, {1.0f, -2.0f},
                              {2.0f, 0.5f}, {0.5f, -1.0f}, {0.25f, 0.5f},
                              {3.75f, 0.75f});
    // 权重包 3 个节点 vs 融合 plan 1 个节点：旧口径这里会 V3W1001（37 vs 23 同型）
    auto bind = v3f::bind_frontend_weights(plan.value(), bundle, &reg);
    DEBUG_ASSERT_TRUE(bind.ok());
    if (!bind.ok()) {
        std::cout << "[bind] 失败: " << bind.message() << std::endl;
        return;
    }
    DEBUG_EXPECT_EQ(bind.value().folded_nodes, 1);
    DEBUG_EXPECT_EQ(bind.value().fold_source_nodes, static_cast<std::size_t>(3));
    DEBUG_EXPECT_EQ(bind.value().nodes_bound, 1);
    DEBUG_EXPECT_EQ(bind.value().tensors_copied, static_cast<std::size_t>(4));
    DEBUG_EXPECT_EQ(bind.value().bn_running_sets, static_cast<std::size_t>(1));
    std::cout << "[bind] nodes_bound=" << bind.value().nodes_bound
              << " folded=" << bind.value().folded_nodes
              << " tensors=" << bind.value().tensors_copied
              << " elems=" << bind.value().elements_copied
              << " bn_sets=" << bind.value().bn_running_sets << std::endl;

    // 可执行
    v3run::Interpreter interp(plan.value());
    auto out = interp.forward({make_input(2)});
    DEBUG_ASSERT_TRUE(out.ok());
    if (!out.ok()) {
        std::cout << "[bind] 执行失败: " << out.message() << std::endl;
        return;
    }
    DEBUG_ASSERT_EQ(out.value().size(), static_cast<std::size_t>(1));
    DEBUG_EXPECT_EQ(out.value()[0].size(), static_cast<std::size_t>(2 * 8 * 8));
    std::cout << "[bind] 执行成功 out[0]=" << out.value()[0].data()[0] << std::endl;
}

// ── ③ 融合 vs 未融合三连：memcmp + ULP 分布（如实口径） ─────────────────────
DEBUG_TEST_F(fusion_weights_fixture, fused_vs_unfused_memcmp_and_ulp) {
    auto reg = make_folding_reg();
    const Ir ir = make_cbs_ir(4, 6, 3);  // 4→6，3×3：非平凡折叠（多通道 + 多乘积）
    // 确定性权重（6×4×3×3 = 216 个，取值 ±1.05）—— 不手写长字面量，避免计数错位
    std::vector<float> w(static_cast<std::size_t>(6 * 4 * 3 * 3));
    for (std::size_t i = 0; i < w.size(); ++i) {
        w[i] = static_cast<float>(static_cast<int>(i * 37 % 211) - 105) / 100.0f;
    }
    const std::vector<float> b = {0.3f, -0.2f, 0.15f, 0.05f, -0.35f, 0.25f};
    const std::vector<float> gamma = {1.7f, 0.9f, 2.3f, 0.6f, 1.2f, 1.5f};
    const std::vector<float> beta = {0.4f, -0.3f, 0.1f, -0.15f, 0.25f, -0.05f};
    const std::vector<float> mean = {0.12f, -0.08f, 0.21f, -0.05f, 0.17f, 0.03f};
    const std::vector<float> var = {0.85f, 1.21f, 0.64f, 1.55f, 0.92f, 1.12f};

    // 未融合：显式 enable_fusion=false（T9 起缺省为 true）⇒ 3 节点逐节点回填
    v3c::CompileOptions off;
    off.thread_budget = kBudget;
    off.enable_fusion = false;
    auto plan_off = v3c::compile(ir, reg, off);
    DEBUG_ASSERT_TRUE(plan_off.ok());
    if (!plan_off.ok()) return;
    DEBUG_EXPECT_EQ(plan_off.value().nodes.size(), static_cast<std::size_t>(3));
    DEBUG_EXPECT_TRUE(plan_off.value().fusions.empty());

    auto bundle = make_bundle(4, 6, 3, w, b, gamma, beta, mean, var);
    auto bind_off = v3f::bind_frontend_weights(plan_off.value(), bundle);
    DEBUG_ASSERT_TRUE(bind_off.ok());
    if (!bind_off.ok()) {
        std::cout << "[cmp] 未融合 bind 失败: " << bind_off.message() << std::endl;
        return;
    }
    DEBUG_EXPECT_EQ(bind_off.value().folded_nodes, 0);
    v3run::Interpreter interp_off(plan_off.value());
    auto out_off = interp_off.forward({make_input(4)});
    DEBUG_ASSERT_TRUE(out_off.ok());
    if (!out_off.ok()) return;

    // 融合：enable_fusion=true ⇒ 1 节点 + 三源合成
    v3c::CompileOptions on;
    on.thread_budget = kBudget;
    on.enable_fusion = true;
    auto plan_on = v3c::compile(ir, reg, on);
    DEBUG_ASSERT_TRUE(plan_on.ok());
    if (!plan_on.ok()) return;
    DEBUG_ASSERT_EQ(plan_on.value().nodes.size(), static_cast<std::size_t>(1));
    auto bind_on = v3f::bind_frontend_weights(plan_on.value(), bundle, &reg);
    DEBUG_ASSERT_TRUE(bind_on.ok());
    if (!bind_on.ok()) {
        std::cout << "[cmp] 融合 bind 失败: " << bind_on.message() << std::endl;
        return;
    }
    v3run::Interpreter interp_on(plan_on.value());
    auto out_on = interp_on.forward({make_input(4)});
    DEBUG_ASSERT_TRUE(out_on.ok());
    if (!out_on.ok()) return;

    const Tensor& a = out_off.value()[0];
    const Tensor& c = out_on.value()[0];
    DEBUG_ASSERT_EQ(a.size(), c.size());
    if (a.size() != c.size()) return;

    const bool bit_equal =
        std::memcmp(a.data(), c.data(), a.size() * sizeof(float)) == 0;
    std::size_t diff_count = 0;
    std::uint32_t max_ulp = 0;
    double max_abs = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const std::uint32_t u = ulp_diff(a.data()[i], c.data()[i]);
        if (u != 0) ++diff_count;
        if (u > max_ulp) max_ulp = u;
        const double d = std::fabs(static_cast<double>(a.data()[i]) -
                                   static_cast<double>(c.data()[i]));
        if (d > max_abs) max_abs = d;
    }
    std::cout << "[cmp] elems=" << a.size() << " memcmp_bit_equal="
              << (bit_equal ? "YES" : "NO") << " diff_elems=" << diff_count
              << " max_ulp=" << max_ulp << " max_abs=" << max_abs
              << " 口径=" << (bit_equal ? "位级" : "非位级(ULP)") << std::endl;

    // 断言口径（如实分档，见 parity.md）：
    //  - 主门是**绝对误差**：折叠只改乘加输入，误差量级 = 折叠舍入 × Σ|xw| ≈ 1e-6；
    //    输出域 ULP 会被 silu 在 0 附近的压缩放大（u≈1e-3 时 1e-6 绝对差 ≈ 数百 ULP），
    //    因此「输出域 ULP ≤ 8」不是本配置的合理门（会在良态配置下单独测，见下一个用例）。
    //  - 若折叠口径被改坏（精度回退到 float 累加 / 漏乘 eps 等），max_abs 必显著变大。
    DEBUG_EXPECT_LE(max_abs, 1e-5);
    // 位级门是**事实陈述**而非要求：若实现达位级则同时把口径钉住
    if (bit_equal) {
        DEBUG_EXPECT_TRUE(diff_count == 0);
    }
    // 输出幅值健全性（不是全零/发散，避免「相等但都错」）
    double sum = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) sum += std::fabs(a.data()[i]);
    DEBUG_EXPECT_TRUE(sum > 0.0);
}

// ── ④ 显式关闭：不启用融合 ⇒ 计划形态与 plan_hash 不变 ──────────────────────
DEBUG_TEST_F(fusion_weights_fixture, default_off_keeps_unfused_plan) {
    auto reg = make_folding_reg();
    const Ir ir = make_cbs_ir(2, 4, 3);

    v3c::CompileOptions off;
    off.thread_budget = kBudget;
    off.enable_fusion = false;  // T9 起缺省为 true，本用例考的是显式 false 的可逆性
    auto r1 = v3c::compile(ir, reg, off);
    auto r2 = v3c::compile(ir, reg, off);
    DEBUG_ASSERT_TRUE(r1.ok());
    DEBUG_ASSERT_TRUE(r2.ok());
    if (!r1.ok() || !r2.ok()) return;

    // 形态：3 个未融合节点（conv2d/batch_norm/silu），无 conv_bn_silu
    DEBUG_EXPECT_EQ(r1.value().nodes.size(), static_cast<std::size_t>(3));
    std::size_t fused_ops = 0;
    for (const auto& n : r1.value().nodes) {
        if (n.op_key == "conv_bn_silu") ++fused_ops;
    }
    DEBUG_EXPECT_EQ(fused_ops, static_cast<std::size_t>(0));
    DEBUG_EXPECT_TRUE(r1.value().fusions.empty());
    // 同 IR 同选项两次编译 ⇒ plan_hash 逐字节一致（口径未被开关污染）
    DEBUG_EXPECT_STREQ(r1.value().plan_hash().c_str(), r2.value().plan_hash().c_str());
    DEBUG_EXPECT_STREQ(r1.value().canonical_json().c_str(),
                       r2.value().canonical_json().c_str());

    // 显式启用 ⇒ 1 节点，且 hash 必不同（融合改变了节点集合）
    v3c::CompileOptions on = off;
    on.enable_fusion = true;
    auto r3 = v3c::compile(ir, reg, on);
    DEBUG_ASSERT_TRUE(r3.ok());
    if (!r3.ok()) return;
    DEBUG_EXPECT_EQ(r3.value().nodes.size(), static_cast<std::size_t>(1));
    DEBUG_EXPECT_TRUE(r3.value().plan_hash() != r1.value().plan_hash());
    std::cout << "[default] off_hash=" << r1.value().plan_hash()
              << " off_nodes=" << r1.value().nodes.size()
              << " on_hash=" << r3.value().plan_hash() << " on_nodes="
              << r3.value().nodes.size() << std::endl;
}

// ── ③ 良态配置（无抵消）：输出域 ULP 才是有效门 ────────────────────────────
DEBUG_TEST_F(fusion_weights_fixture, fused_vs_unfused_well_conditioned_ulp) {
    auto reg = make_folding_reg();
    const Ir ir = make_cbs_ir(4, 6, 3);
    // 全正权重 + 正 bias ⇒ z 无抵消；σ² 小、γ>1 ⇒ u 为 O(10)，silu 不压缩
    std::vector<float> w(static_cast<std::size_t>(6 * 4 * 3 * 3));
    for (std::size_t i = 0; i < w.size(); ++i) {
        w[i] = 0.01f + static_cast<float>(static_cast<int>(i * 37 % 211)) / 300.0f;
    }
    const std::vector<float> b = {0.5f, 0.45f, 0.55f, 0.4f, 0.6f, 0.5f};
    const std::vector<float> gamma = {1.2f, 1.1f, 1.3f, 1.05f, 1.25f, 1.15f};
    const std::vector<float> beta = {0.05f, 0.02f, 0.08f, 0.03f, 0.06f, 0.04f};
    const std::vector<float> mean = {0.10f, 0.08f, 0.12f, 0.09f, 0.11f, 0.07f};
    const std::vector<float> var = {0.25f, 0.20f, 0.30f, 0.22f, 0.28f, 0.26f};

    v3c::CompileOptions off;
    off.thread_budget = kBudget;
    off.enable_fusion = false;  // T9 起缺省 true，本臂要未融合形态
    auto plan_off = v3c::compile(ir, reg, off);
    DEBUG_ASSERT_TRUE(plan_off.ok());
    if (!plan_off.ok()) return;
    auto bundle = make_bundle(4, 6, 3, w, b, gamma, beta, mean, var);
    auto bind_off = v3f::bind_frontend_weights(plan_off.value(), bundle);
    DEBUG_ASSERT_TRUE(bind_off.ok());
    if (!bind_off.ok()) return;
    v3run::Interpreter interp_off(plan_off.value());
    auto out_off = interp_off.forward({make_input_positive(4)});
    DEBUG_ASSERT_TRUE(out_off.ok());
    if (!out_off.ok()) return;

    v3c::CompileOptions on;
    on.thread_budget = kBudget;
    on.enable_fusion = true;
    auto plan_on = v3c::compile(ir, reg, on);
    DEBUG_ASSERT_TRUE(plan_on.ok());
    if (!plan_on.ok()) return;
    auto bind_on = v3f::bind_frontend_weights(plan_on.value(), bundle, &reg);
    DEBUG_ASSERT_TRUE(bind_on.ok());
    if (!bind_on.ok()) return;
    v3run::Interpreter interp_on(plan_on.value());
    auto out_on = interp_on.forward({make_input_positive(4)});
    DEBUG_ASSERT_TRUE(out_on.ok());
    if (!out_on.ok()) return;

    const Tensor& a = out_off.value()[0];
    const Tensor& c = out_on.value()[0];
    DEBUG_ASSERT_EQ(a.size(), c.size());
    if (a.size() != c.size()) return;
    const bool bit_equal =
        std::memcmp(a.data(), c.data(), a.size() * sizeof(float)) == 0;
    std::uint32_t max_ulp = 0;
    std::size_t diff_count = 0;
    double max_abs = 0.0;
    double max_rel = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const std::uint32_t u = ulp_diff(a.data()[i], c.data()[i]);
        if (u != 0) ++diff_count;
        if (u > max_ulp) max_ulp = u;
        const double d = std::fabs(static_cast<double>(a.data()[i]) -
                                   static_cast<double>(c.data()[i]));
        if (d > max_abs) max_abs = d;
        const double denom = std::fmax(std::fabs(static_cast<double>(a.data()[i])),
                                       std::fabs(static_cast<double>(c.data()[i])));
        if (denom > 0.0 && d / denom > max_rel) max_rel = d / denom;
    }
    std::cout << "[ulp-well-conditioned] elems=" << a.size() << " memcmp_bit_equal="
              << (bit_equal ? "YES" : "NO") << " diff_elems=" << diff_count
              << " max_ulp=" << max_ulp << " max_abs=" << max_abs
              << " max_rel=" << max_rel
              << " 口径=" << (bit_equal ? "位级" : "非位级(ULP)") << std::endl;
    // FP32 下「改乘加输入」与「逐元素 BN」舍入点不同 ⇒ 不可能位级；实测 ULP 门 ≤ 8
    DEBUG_EXPECT_LE(max_ulp, static_cast<std::uint32_t>(8));
    DEBUG_EXPECT_LE(max_rel, 1e-6);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
