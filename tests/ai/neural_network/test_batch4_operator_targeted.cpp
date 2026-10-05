// test_batch4_operator_targeted.cpp - 四高危算子 batch>2 样本独立性针对性测试
//
// 背景：YOLOv8 多图数据集训练「模型不学」（单图过拟合正常，loss/分配器/
//       Yolov8Loss 已有专门测试均正常）⇒ 用户裁决对每个高危算子写 batch>2
//       针对性测试，正确性口径 = 样本独立性对拍（B=4 整批 vs 4 次 B=1 逐样本）。
//
// 覆盖算子与对拍方式：
//   1) conv2d     —— 前向/反向严格样本独立（实现为逐样本 im2col+GEMM 循环）：
//                    B=4 整批输出第 i 切片 == B=1 单样本输出；上游梯度给定后
//                    din_batch 切片 == din_i；参数梯度满足 dw_batch == Σ dw_i
//                    （跨样本求和语义，实测确认实现不除 batch）。
//   2) batch_norm —— ⚠️ 训练态统计跨样本（batch 内 mean/var），B=4 与 B=1 前向
//                    数学上不等价——这是预期语义而非 bug，故本算子**不走**样本
//                    独立性对拍，改为：
//                      · 前向/反向均与「朴素实现金标」对拍（double 手算，按
//                        batch 统计，参照 test_bn_op 已有朴素对拍做法）；
//                      · 另加「4 份相同数据」等价断言：重复样本下 batch 统计
//                        == 单样本统计 ⇒ 整批前向各切片 == 单样本前向。
//   3) c2f        —— 内含 BN 训练态（跨样本统计），故用重复样本断言：
//                    4 份相同输入 ⇒ 整批前向各切片互等且 == B=1 前向；
//                    反向给 4 份相同上游梯度 ⇒ din_batch 切片 ≈ din_1、
//                    dw_batch ≈ 4×dw_1（参数梯度跨样本求和语义）。
//                    若实测不符按「实现缺陷候选」如实报告，不修改实现。
//   4) detect_head—— 训练态为 6 个 1×1 Conv 头，无跨样本统计 ⇒ 严格样本独立：
//                    前向/反向均 B=4 vs 4×B=1 对拍（输出 flat 按样本外层切片），
//                    参数梯度求和对拍。
//
// 容差依据（float32，绝对容差 |a−b|≤eps）：
//   · conv2d / detect_head：批与单走同一逐样本代码路径（同 im2col/GEMM 参数），
//     预期逐位一致，取 1e-5 仅覆盖潜在 GEMM 分块差异；输出量级 O(1~10)。
//   · batch_norm 金标：实现 float 累加、金标 double 手算，逐元素差异 ~1e-6 量级
//     取 1e-4；参数梯度是对 256 元素的累加和（float vs double），取 1e-3。
//   · c2f：深链（6 conv + 5 BN + SiLU）下重复样本的 batch 统计与单样本统计仅
//     差 fp 舍入（~1e-7 相对），经链路放大后取 1e-4（逐元素）；
//     参数梯度对拍用 max(1e-5, 1e-4×max|期望|) 自适应量纲（应接近 4× 关系，
//     真实实现缺陷如「÷batch」会差 ~0.75×量值，远超该容差）。
//
// 方法约束：
//   - 输入/梯度用 std::mt19937 固定 seed 生成，算子 init_params 固定 seed；
//   - 参数梯度跨反向是累加语义（Parameter::add_grad_inplace）⇒ 每个对拍相位
//     前显式 zero_grad，批相位快照、单相位累加后对拍；
//   - 每个对拍均逐元素统计 max_diff 并 DEBUG_EXPECT_TRUE(max_diff<=tol)，
//     max_diff 打印到 stdout 供报告采集。

#include "debug/test.hpp"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/basic/parameter.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/operators/detect_head_operator.h"
#include "AI/neural_network/operators/channel_slice_operator.h"
#include "AI/neural_network/operators/elementwise_add_operator.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <random>
#include <vector>

namespace nn = AI::neural_network;

namespace {

// 强制链接器拉入算子翻译单元，确保静态注册器初始化
//（参照 test_yolov8_batch_train.cpp 的 force_reg 约定；
//  c2f setup 经 registry 创建 conv2d/batch_norm/silu/_channel_slice/_elementwise_add）
[[maybe_unused]] static void* force_reg = []() {
    nn::operators::Conv2dOperator c; (void)c;
    nn::operators::BatchNormOperator b; (void)b;
    nn::operators::SiluOperator s; (void)s;
    nn::operators::C2fOperator c2f; (void)c2f;
    nn::operators::DetectHeadOperator dh; (void)dh;
    nn::operators::ChannelSliceOperator cs; (void)cs;
    nn::operators::ElementwiseAddOperator ea; (void)ea;
    return nullptr;
}();

// ── 生成工具 ──────────────────────────────────────────────────────────────────

// 生成 [B,C,H,W] 随机张量（固定 seed，均匀分布 [-1,1]；B 个样本数据互不相同）
nn::Tensor rand_nchw(size_t B, size_t C, size_t H, size_t W, unsigned seed) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> dist(-1.0f, 1.0f);
    std::vector<float> d(B * C * H * W);
    for (auto& v : d) v = dist(rng);
    return nn::Tensor({B, C, H, W}, d);
}

// 从 [B,C,H,W] 中取第 i 个样本 → [1,C,H,W]（数据完全一致，供逐样本前向）
nn::Tensor slice_nchw(const nn::Tensor& t, size_t i) {
    const size_t C = t.dim(1), H = t.dim(2), W = t.dim(3);
    const size_t per = C * H * W;
    std::vector<float> buf(t.data() + i * per, t.data() + (i + 1) * per);
    return nn::Tensor({1, C, H, W}, buf);
}

// 把单样本 [1,C,H,W] 复制为 [B,C,H,W]（重复样本载体）
nn::Tensor replicate(const nn::Tensor& one, size_t B) {
    const size_t per = one.size();
    std::vector<float> d(one.data(), one.data() + per);
    d.reserve(B * per);
    for (size_t b = 1; b < B; ++b) {
        d.insert(d.end(), one.data(), one.data() + per);
    }
    return nn::Tensor({one.dim(0), one.dim(1), one.dim(2), one.dim(3)}, d);
}

// ── 对拍工具 ──────────────────────────────────────────────────────────────────

// 逐元素 max |a−b|（等长前提由调用方保证；不等长返回 -1）
double max_abs_diff(const float* a, const float* b, size_t n) {
    double m = 0.0;
    for (size_t i = 0; i < n; ++i) {
        double d = std::fabs(static_cast<double>(a[i]) - static_cast<double>(b[i]));
        if (d > m) m = d;
    }
    return m;
}

// 对拍 + 打印（报告采集 max_diff 用）；返回 max_diff
double report_diff(const char* tag, const float* a, const float* b, size_t n) {
    const double m = max_abs_diff(a, b, n);
    std::cout << "[B4] " << tag << ": max_diff=" << m
              << " (n=" << n << ")" << std::endl;
    return m;
}

// 快照全部参数梯度（批相位结束后拷出，避免被后续 zero_grad 覆盖）
std::vector<std::vector<float>> snapshot_grads(const std::vector<nn::Parameter*>& ps) {
    std::vector<std::vector<float>> out;
    out.reserve(ps.size());
    for (auto* p : ps) {
        out.emplace_back(p->grad().begin(), p->grad().end());
    }
    return out;
}

// 清零全部参数梯度（每个对拍相位前调用：梯度是累加语义）
void zero_grads(const std::vector<nn::Parameter*>& ps) {
    for (auto* p : ps) p->zero_grad();
}

// 参数梯度对拍：批相位快照 vs 单相位累加结果，返回全体参数的最大差异
//（尺寸不匹配返回 -1 以便断言必红）
double grads_max_diff(const std::vector<std::vector<float>>& batch,
                      const std::vector<std::vector<float>>& single) {
    if (batch.size() != single.size()) return -1.0;
    double worst = 0.0;
    for (size_t p = 0; p < batch.size(); ++p) {
        if (batch[p].size() != single[p].size()) return -1.0;
        double m = max_abs_diff(batch[p].data(), single[p].data(), batch[p].size());
        if (m > worst) worst = m;
    }
    return worst;
}

// 打印参数梯度对拍结果
void report_grads(const char* tag, const std::vector<std::vector<float>>& batch,
                  const std::vector<std::vector<float>>& single) {
    const double m = grads_max_diff(batch, single);
    size_t n_total = 0;
    double scale = 1.0;
    for (const auto& g : single) {
        n_total += g.size();
        for (float v : g) {
            double a = std::fabs(static_cast<double>(v));
            if (a > scale) scale = a;
        }
    }
    std::cout << "[B4] " << tag << ": max_diff=" << m
              << " (params=" << single.size() << ", n=" << n_total
              << ", max|single|=" << scale << ")" << std::endl;
}

} // anonymous namespace

// ==============================================================================
// 测试夹具
// ==============================================================================

class batch4_operator_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

// ==============================================================================
// 1) conv2d：B=4 vs 4×B=1 样本独立性（前向）
//    结构 in=3→out=4, k=3, s=2, p=1，输入 [4,3,16,16] → 输出 [4,4,8,8]
// ==============================================================================
DEBUG_TEST_F(batch4_operator_fixture, conv2d_b4_vs_b1_forward_independence) {
    const size_t IC = 3, OC = 4, H = 16, W = 16;
    const size_t OH = 8, OW = 8;   // (16+2-3)/2+1 = 8

    nn::operators::Conv2dOperator op(IC, OC, 3, 2, 1);
    std::mt19937 rng(42);
    DEBUG_EXPECT_TRUE(op.init_params(rng).ok());

    // 4 个样本数据互不相同
    nn::Tensor x4 = rand_nchw(4, IC, H, W, 1001u);

    auto outb_r = op.forward(x4);
    DEBUG_EXPECT_TRUE(outb_r.ok());
    if (!outb_r.ok()) return;
    const nn::Tensor& outb = outb_r.value();

    // 形状守卫
    DEBUG_EXPECT_EQ(outb.ndim(), static_cast<size_t>(4));
    DEBUG_EXPECT_EQ(outb.dim(0), static_cast<size_t>(4));
    DEBUG_EXPECT_EQ(outb.dim(1), OC);
    DEBUG_EXPECT_EQ(outb.dim(2), OH);
    DEBUG_EXPECT_EQ(outb.dim(3), OW);

    const size_t per_o = OC * OH * OW;
    double worst = 0.0;
    for (size_t i = 0; i < 4; ++i) {
        nn::Tensor xi = slice_nchw(x4, i);
        auto outi_r = op.forward(xi);
        DEBUG_EXPECT_TRUE(outi_r.ok());
        if (!outi_r.ok()) return;
        const nn::Tensor& outi = outi_r.value();
        DEBUG_EXPECT_EQ(outi.ndim(), static_cast<size_t>(4));
        DEBUG_EXPECT_EQ(outi.dim(0), static_cast<size_t>(1));
        double m = report_diff(("conv2d fwd sample" + std::to_string(i)).c_str(),
                               outb.data() + i * per_o, outi.data(), per_o);
        if (m > worst) worst = m;
    }
    // 逐样本 im2col+GEMM 同参数 ⇒ 预期逐位一致，容差 1e-5（见文件头依据）
    DEBUG_EXPECT_TRUE(worst <= 1e-5);
}

// ==============================================================================
// 2) conv2d：B=4 vs 4×B=1 样本独立性（反向：din 切片 + dw/db 求和）
// ==============================================================================
DEBUG_TEST_F(batch4_operator_fixture, conv2d_b4_vs_b1_backward_independence) {
    const size_t IC = 3, OC = 4, H = 16, W = 16;
    const size_t OH = 8, OW = 8;

    nn::operators::Conv2dOperator op(IC, OC, 3, 2, 1);
    std::mt19937 rng(42);
    DEBUG_EXPECT_TRUE(op.init_params(rng).ok());

    nn::Tensor x4 = rand_nchw(4, IC, H, W, 1001u);
    // 上游梯度：各样本梯度互不相同
    nn::Tensor g4 = rand_nchw(4, OC, OH, OW, 2002u);

    // ── 批相位：整批前向 + 整批反向，快照参数梯度 ──
    zero_grads(op.parameters());
    auto fwd_r = op.forward(x4);
    DEBUG_EXPECT_TRUE(fwd_r.ok());
    if (!fwd_r.ok()) return;
    auto dinb_r = op.backward(g4);
    DEBUG_EXPECT_TRUE(dinb_r.ok());
    if (!dinb_r.ok()) return;
    const nn::Tensor& dinb = dinb_r.value();
    auto dw_batch = snapshot_grads(op.parameters());

    DEBUG_EXPECT_EQ(dinb.ndim(), static_cast<size_t>(4));
    DEBUG_EXPECT_EQ(dinb.dim(0), static_cast<size_t>(4));
    DEBUG_EXPECT_EQ(dinb.dim(1), IC);

    // ── 单相位：逐样本前向+反向，参数梯度累加（即 Σ dw_i）──
    zero_grads(op.parameters());
    const size_t per_i = IC * H * W;
    double worst_din = 0.0;
    for (size_t i = 0; i < 4; ++i) {
        nn::Tensor xi = slice_nchw(x4, i);
        nn::Tensor gi = slice_nchw(g4, i);
        auto fi = op.forward(xi);
        DEBUG_EXPECT_TRUE(fi.ok());
        if (!fi.ok()) return;
        auto di_r = op.backward(gi);
        DEBUG_EXPECT_TRUE(di_r.ok());
        if (!di_r.ok()) return;
        double m = report_diff(("conv2d din sample" + std::to_string(i)).c_str(),
                               dinb.data() + i * per_i, di_r.value().data(), per_i);
        if (m > worst_din) worst_din = m;
    }
    DEBUG_EXPECT_TRUE(worst_din <= 1e-5);

    // 参数梯度：dw_batch == Σ dw_i（实测口径=纯累积不除 batch，见文件头）
    auto dw_single = snapshot_grads(op.parameters());
    report_grads("conv2d dw/db batch==sum(single)", dw_batch, dw_single);
    double gdiff = grads_max_diff(dw_batch, dw_single);
    DEBUG_EXPECT_TRUE(gdiff >= 0.0);
    // 同一 GEMM 路径 + 同一累加顺序 ⇒ 预期逐位一致，容差 1e-4 覆盖量纲
    DEBUG_EXPECT_TRUE(gdiff <= 1e-4);
}

// ==============================================================================
// 3) batch_norm：B=4 训练态前向 vs 朴素实现金标（double 手算，按 batch 统计）
//    ⚠️ 不走样本独立性对拍：BN 训练统计跨样本，B=4 与 B=1 数学上不等价（预期）。
// ==============================================================================
DEBUG_TEST_F(batch4_operator_fixture, batch_norm_b4_forward_naive_gold) {
    const size_t N = 4, C = 4, H = 8, W = 8;
    const size_t spatial = H * W;
    const size_t per_chan = N * spatial;
    const float eps = 1e-5f;   // 实现 eps() 默认值

    nn::operators::BatchNormOperator op(C);
    // 非平凡仿射参数（allocate_params 默认 gamma=1/beta=0，覆盖以测仿射路径）
    const float gamma_vals[4] = {1.0f, 1.2f, 0.8f, 1.5f};
    const float beta_vals[4]  = {0.0f, -0.1f, 0.05f, 0.2f};
    {
        auto& gv = op.parameters()[0]->value().values();
        auto& bv = op.parameters()[1]->value().values();
        for (size_t c = 0; c < C; ++c) { gv[c] = gamma_vals[c]; bv[c] = beta_vals[c]; }
    }

    nn::Tensor x4 = rand_nchw(N, C, H, W, 3003u);
    auto out_r = op.forward(x4);
    DEBUG_EXPECT_TRUE(out_r.ok());
    if (!out_r.ok()) return;
    const nn::Tensor& out = out_r.value();

    DEBUG_EXPECT_EQ(out.ndim(), static_cast<size_t>(4));
    DEBUG_EXPECT_EQ(out.dim(0), N);
    DEBUG_EXPECT_EQ(out.dim(1), C);

    // ── 朴素金标（double）：按通道对 N*H*W 计算有偏 mean/var（与实现同口径）──
    std::vector<double> mean(C, 0.0), var(C, 0.0), inv_std(C, 0.0);
    const float* x = x4.data();
    for (size_t idx = 0; idx < x4.size(); ++idx) {
        size_t c = (idx / spatial) % C;
        mean[c] += x[idx];
    }
    for (size_t c = 0; c < C; ++c) mean[c] /= static_cast<double>(per_chan);
    for (size_t idx = 0; idx < x4.size(); ++idx) {
        size_t c = (idx / spatial) % C;
        double d = x[idx] - mean[c];
        var[c] += d * d;
    }
    for (size_t c = 0; c < C; ++c) {
        var[c] /= static_cast<double>(per_chan);
        inv_std[c] = 1.0 / std::sqrt(var[c] + eps);
    }

    double worst = 0.0;
    std::vector<double> xhat(x4.size(), 0.0);
    for (size_t idx = 0; idx < x4.size(); ++idx) {
        size_t c = (idx / spatial) % C;
        double xh = (x[idx] - mean[c]) * inv_std[c];
        xhat[idx] = xh;
        double gold = gamma_vals[c] * xh + beta_vals[c];
        double d = std::fabs(gold - out.data()[idx]);
        if (d > worst) worst = d;
    }
    std::cout << "[B4] bn fwd vs naive gold: max_diff=" << worst
              << " (n=" << x4.size() << ")" << std::endl;
    // float 实现 vs double 金标，逐元素 ~1e-6 量级 → 容差 1e-4
    DEBUG_EXPECT_TRUE(worst <= 1e-4);
}

// ==============================================================================
// 4) batch_norm：B=4 训练态反向 vs 朴素实现金标（dx / dgamma / dbeta）
//    实测口径：dgamma/dbeta 纯累积不除 batch（test_bn_op 头注释同款）；
//    dx 中均值项除以 per_chan=N*H*W（实现 sum_g = Σg / per_chan）。
// ==============================================================================
DEBUG_TEST_F(batch4_operator_fixture, batch_norm_b4_backward_naive_gold) {
    const size_t N = 4, C = 4, H = 8, W = 8;
    const size_t spatial = H * W;
    const size_t per_chan = N * spatial;
    const float eps = 1e-5f;

    nn::operators::BatchNormOperator op(C);
    const float gamma_vals[4] = {1.0f, 1.2f, 0.8f, 1.5f};
    const float beta_vals[4]  = {0.0f, -0.1f, 0.05f, 0.2f};
    {
        auto& gv = op.parameters()[0]->value().values();
        auto& bv = op.parameters()[1]->value().values();
        for (size_t c = 0; c < C; ++c) { gv[c] = gamma_vals[c]; bv[c] = beta_vals[c]; }
    }

    nn::Tensor x4 = rand_nchw(N, C, H, W, 3003u);
    nn::Tensor g4 = rand_nchw(N, C, H, W, 4004u);

    zero_grads(op.parameters());
    auto fwd_r = op.forward(x4);
    DEBUG_EXPECT_TRUE(fwd_r.ok());
    if (!fwd_r.ok()) return;
    auto din_r = op.backward(g4);
    DEBUG_EXPECT_TRUE(din_r.ok());
    if (!din_r.ok()) return;
    const nn::Tensor& din = din_r.value();

    DEBUG_EXPECT_EQ(din.ndim(), g4.ndim());
    DEBUG_EXPECT_EQ(din.size(), g4.size());

    // ── 朴素金标（double）──
    const float* x = x4.data();
    const float* g = g4.data();
    std::vector<double> mean(C, 0.0), var(C, 0.0), inv_std(C, 0.0);
    for (size_t idx = 0; idx < x4.size(); ++idx) {
        mean[(idx / spatial) % C] += x[idx];
    }
    for (size_t c = 0; c < C; ++c) mean[c] /= static_cast<double>(per_chan);
    for (size_t idx = 0; idx < x4.size(); ++idx) {
        size_t c = (idx / spatial) % C;
        double d = x[idx] - mean[c];
        var[c] += d * d;
    }
    std::vector<double> xhat(x4.size(), 0.0);
    std::vector<double> dgamma(C, 0.0), dbeta(C, 0.0);
    for (size_t c = 0; c < C; ++c) {
        var[c] /= static_cast<double>(per_chan);
        inv_std[c] = 1.0 / std::sqrt(var[c] + eps);
    }
    for (size_t idx = 0; idx < x4.size(); ++idx) {
        size_t c = (idx / spatial) % C;
        xhat[idx] = (x[idx] - mean[c]) * inv_std[c];
        dgamma[c] += static_cast<double>(g[idx]) * xhat[idx];
        dbeta[c] += g[idx];
    }

    // dx = gamma * inv_std * (g − mean(g) − xhat·mean(g·xhat))，均值按 per_chan
    double worst_dx = 0.0;
    for (size_t idx = 0; idx < g4.size(); ++idx) {
        size_t c = (idx / spatial) % C;
        double mean_g = dgamma.empty() ? 0.0 : dbeta[c] / static_cast<double>(per_chan);
        double mean_gx = dgamma[c] / static_cast<double>(per_chan);
        double gold = gamma_vals[c] * inv_std[c] *
                      (g[idx] - mean_g - xhat[idx] * mean_gx);
        double d = std::fabs(gold - din.data()[idx]);
        if (d > worst_dx) worst_dx = d;
    }
    std::cout << "[B4] bn din vs naive gold: max_diff=" << worst_dx
              << " (n=" << g4.size() << ")" << std::endl;
    // float 实现 vs double 金标逐元素 → 容差 1e-4
    DEBUG_EXPECT_TRUE(worst_dx <= 1e-4);

    // dgamma / dbeta：纯累积不除 batch（金标即 Σ 全批）
    const auto& dgamma_r = op.parameters()[0]->grad();
    const auto& dbeta_r = op.parameters()[1]->grad();
    DEBUG_EXPECT_EQ(dgamma_r.size(), C);
    DEBUG_EXPECT_EQ(dbeta_r.size(), C);
    double worst_dg = 0.0, worst_db = 0.0;
    for (size_t c = 0; c < C; ++c) {
        double dg = std::fabs(dgamma[c] - dgamma_r[c]);
        double db = std::fabs(dbeta[c] - dbeta_r[c]);
        if (dg > worst_dg) worst_dg = dg;
        if (db > worst_db) worst_db = db;
    }
    std::cout << "[B4] bn dgamma vs naive gold: max_diff=" << worst_dg
              << "; dbeta: max_diff=" << worst_db << std::endl;
    // 参数梯度是 256 元素累加和（float vs double）→ 容差 1e-3
    DEBUG_EXPECT_TRUE(worst_dg <= 1e-3);
    DEBUG_EXPECT_TRUE(worst_db <= 1e-3);
}

// ==============================================================================
// 5) batch_norm：重复样本等价 —— 4 份相同数据整批前向 == 单样本前向
//    （重复样本下 batch 统计 == 单样本统计，数学上等价；fp 舍入差取 1e-4）
// ==============================================================================
DEBUG_TEST_F(batch4_operator_fixture, batch_norm_repeat4_batch_equals_single) {
    const size_t C = 4, H = 8, W = 8;

    nn::operators::BatchNormOperator op(C);
    const float gamma_vals[4] = {1.0f, 1.2f, 0.8f, 1.5f};
    const float beta_vals[4]  = {0.0f, -0.1f, 0.05f, 0.2f};
    {
        auto& gv = op.parameters()[0]->value().values();
        auto& bv = op.parameters()[1]->value().values();
        for (size_t c = 0; c < C; ++c) { gv[c] = gamma_vals[c]; bv[c] = beta_vals[c]; }
    }

    nn::Tensor x1 = rand_nchw(1, C, H, W, 5005u);
    nn::Tensor x4 = replicate(x1, 4);

    auto outb_r = op.forward(x4);
    DEBUG_EXPECT_TRUE(outb_r.ok());
    if (!outb_r.ok()) return;
    auto out1_r = op.forward(x1);
    DEBUG_EXPECT_TRUE(out1_r.ok());
    if (!out1_r.ok()) return;

    const nn::Tensor& outb = outb_r.value();
    const nn::Tensor& out1 = out1_r.value();
    DEBUG_EXPECT_EQ(outb.dim(0), static_cast<size_t>(4));
    DEBUG_EXPECT_EQ(out1.dim(0), static_cast<size_t>(1));

    const size_t per = C * H * W;
    double worst_vs_single = 0.0, worst_slice = 0.0;
    for (size_t i = 0; i < 4; ++i) {
        double m1 = report_diff(("bn repeat fwd sample" + std::to_string(i)
                                 + " vs single").c_str(),
                                outb.data() + i * per, out1.data(), per);
        if (m1 > worst_vs_single) worst_vs_single = m1;
        double m2 = report_diff(("bn repeat fwd sample" + std::to_string(i)
                                 + " vs sample0").c_str(),
                                outb.data() + i * per, outb.data(), per);
        if (m2 > worst_slice) worst_slice = m2;
    }
    // 批内切片：同统计同数据 ⇒ 预期逐位一致，容差 1e-5
    DEBUG_EXPECT_TRUE(worst_slice <= 1e-5);
    // vs 单样本：batch 统计（4N 元素）与单统计（N 元素）仅差 fp 舍入 → 容差 1e-4
    DEBUG_EXPECT_TRUE(worst_vs_single <= 1e-4);
}

// ==============================================================================
// 6) c2f：重复样本前向 —— 4 份相同输入整批各切片互等且 == B=1 前向
//    （c2f 内含 BN 训练态，跨样本统计 ⇒ 不同样本对拍不适用，用重复样本等价）
// ==============================================================================
DEBUG_TEST_F(batch4_operator_fixture, c2f_repeat4_batch_equals_single_forward) {
    const size_t C = 8, H = 16, W = 16;

    nn::operators::C2fOperator op;
    nn::OperatorConfig cfg;
    cfg.type = "c2f";
    cfg.params["in_channels"] = 8;
    cfg.params["out_channels"] = 8;
    cfg.params["n"] = 2;
    cfg.params["shortcut"] = true;
    auto sr = op.setup(cfg);
    DEBUG_EXPECT_TRUE(sr.ok());
    if (!sr.ok()) return;
    std::mt19937 rng(77);
    DEBUG_EXPECT_TRUE(op.init_params(rng).ok());

    nn::Tensor x1 = rand_nchw(1, C, H, W, 6006u);
    nn::Tensor x4 = replicate(x1, 4);

    auto outb_r = op.forward(x4);
    DEBUG_EXPECT_TRUE(outb_r.ok());
    if (!outb_r.ok()) return;
    auto out1_r = op.forward(x1);
    DEBUG_EXPECT_TRUE(out1_r.ok());
    if (!out1_r.ok()) return;

    const nn::Tensor& outb = outb_r.value();
    const nn::Tensor& out1 = out1_r.value();
    DEBUG_EXPECT_EQ(outb.ndim(), static_cast<size_t>(4));
    DEBUG_EXPECT_EQ(outb.dim(0), static_cast<size_t>(4));
    DEBUG_EXPECT_EQ(out1.dim(0), static_cast<size_t>(1));

    const size_t per = C * H * W;
    double worst_slice = 0.0, worst_single = 0.0;
    for (size_t i = 0; i < 4; ++i) {
        double m1 = report_diff(("c2f fwd sample" + std::to_string(i)
                                 + " vs sample0").c_str(),
                                outb.data() + i * per, outb.data(), per);
        if (m1 > worst_slice) worst_slice = m1;
        double m2 = report_diff(("c2f fwd sample" + std::to_string(i)
                                 + " vs single").c_str(),
                                outb.data() + i * per, out1.data(), per);
        if (m2 > worst_single) worst_single = m2;
    }
    // 批内切片：同数据同统计 ⇒ 预期逐位一致，容差 1e-5
    DEBUG_EXPECT_TRUE(worst_slice <= 1e-5);
    // vs 单样本：BN 批统计（4N）与单统计（N）仅差 fp 舍入，经深链放大 → 容差 1e-4
    DEBUG_EXPECT_TRUE(worst_single <= 1e-4);
}

// ==============================================================================
// 7) c2f：重复样本反向 —— 4 份相同上游梯度 ⇒ din 切片≈din_1、dw_batch≈4×dw_1
//    （参数梯度跨样本求和语义；若实测不符=实现缺陷候选，如实报告不改实现）
// ==============================================================================
DEBUG_TEST_F(batch4_operator_fixture, c2f_repeat4_backward_sum_semantics) {
    const size_t C = 8, H = 16, W = 16;

    nn::operators::C2fOperator op;
    nn::OperatorConfig cfg;
    cfg.type = "c2f";
    cfg.params["in_channels"] = 8;
    cfg.params["out_channels"] = 8;
    cfg.params["n"] = 2;
    cfg.params["shortcut"] = true;
    auto sr = op.setup(cfg);
    DEBUG_EXPECT_TRUE(sr.ok());
    if (!sr.ok()) return;
    std::mt19937 rng(77);
    DEBUG_EXPECT_TRUE(op.init_params(rng).ok());

    nn::Tensor x1 = rand_nchw(1, C, H, W, 6006u);
    nn::Tensor g1 = rand_nchw(1, C, H, W, 7007u);
    nn::Tensor x4 = replicate(x1, 4);
    nn::Tensor g4 = replicate(g1, 4);

    // ── 批相位 ──
    zero_grads(op.parameters());
    auto fb = op.forward(x4);
    DEBUG_EXPECT_TRUE(fb.ok());
    if (!fb.ok()) return;
    auto dinb_r = op.backward(g4);
    DEBUG_EXPECT_TRUE(dinb_r.ok());
    if (!dinb_r.ok()) return;
    const nn::Tensor& dinb = dinb_r.value();
    auto dw_batch = snapshot_grads(op.parameters());

    DEBUG_EXPECT_EQ(dinb.ndim(), static_cast<size_t>(4));
    DEBUG_EXPECT_EQ(dinb.dim(0), static_cast<size_t>(4));

    // ── 单相位：重复 4 次「同数据同梯度」前向+反向，参数梯度累加 = 4×dw_1
    //    （批相位是 4 份相同贡献的求和 ⇒ 二者应相等）──
    zero_grads(op.parameters());
    nn::Tensor din1;   // 4 次结果相同，取最后一次与批切片对拍
    for (int rep = 0; rep < 4; ++rep) {
        auto fs = op.forward(x1);
        DEBUG_EXPECT_TRUE(fs.ok());
        if (!fs.ok()) return;
        auto din1_r = op.backward(g1);
        DEBUG_EXPECT_TRUE(din1_r.ok());
        if (!din1_r.ok()) return;
        din1 = std::move(din1_r.value());
    }

    const size_t per = C * H * W;
    double worst_din = 0.0;
    for (size_t i = 0; i < 4; ++i) {
        double m = report_diff(("c2f din sample" + std::to_string(i)
                                + " vs single").c_str(),
                               dinb.data() + i * per, din1.data(), per);
        if (m > worst_din) worst_din = m;
    }
    // 重复样本下 BN 统计等价 ⇒ din 切片应≈单样本 din（深链 fp 放大）→ 容差 1e-4
    DEBUG_EXPECT_TRUE(worst_din <= 1e-4);

    // 参数梯度：批 = 4 份相同贡献的求和；单相位 4 次累加同一 dw_1 ⇒ 应 ≈ 相等
    //（若实现有「÷batch」等语义则差 ~0.75×量值，远超下方自适应容差 ⇒ 必红）
    auto dw_single = snapshot_grads(op.parameters());
    report_grads("c2f dw batch vs 4x single (sum semantics)", dw_batch, dw_single);
    double gdiff = grads_max_diff(dw_batch, dw_single);
    DEBUG_EXPECT_TRUE(gdiff >= 0.0);
    double scale = 1.0;
    for (const auto& g : dw_single) {
        for (float v : g) {
            double a = std::fabs(static_cast<double>(v));
            if (a > scale) scale = a;
        }
    }
    // 自适应量纲：max(1e-5, 1e-4×max|期望|)——深链 float32 相对误差 ~1e-5 级
    const double gtol = std::max(1e-5, 1e-4 * scale);
    DEBUG_EXPECT_TRUE(gdiff <= gtol);
}

// ==============================================================================
// 8) detect_head：B=4 vs 4×B=1 前向独立性（6 个 1×1 Conv 头，无跨样本统计）
//    构造参照 test_detect_head.cpp：in_channels_list={16,32,64}
//    输出 flat 布局 = 样本外层 + 尺度内层 + [cls|reg] ⇒ 按样本切片对拍。
// ==============================================================================
DEBUG_TEST_F(batch4_operator_fixture, detect_head_b4_vs_b1_forward_independence) {
    nn::operators::DetectHeadOperator head;
    nn::OperatorConfig cfg;
    cfg.type = "detect_head";
    cfg.params["in_channels_list"] = std::vector<int>{16, 32, 64};
    cfg.params["num_classes"] = 5;
    cfg.params["reg_max"] = 4;
    auto sr = head.setup(cfg);
    DEBUG_EXPECT_TRUE(sr.ok());
    if (!sr.ok()) return;
    std::mt19937 rng(99);
    DEBUG_EXPECT_TRUE(head.init_params(rng).ok());
    DEBUG_EXPECT_EQ(head.num_scales(), static_cast<size_t>(3));
    // 3 尺度 × 2 头（cls+reg）× (weight+bias) = 12 个参数
    DEBUG_EXPECT_EQ(head.parameters().size(), static_cast<size_t>(12));

    // 三尺度输入：空间 8×8 / 4×4 / 2×2，4 样本互不相同
    const std::vector<std::vector<size_t>> shapes = {
        {4, 16, 8, 8}, {4, 32, 4, 4}, {4, 64, 2, 2}
    };
    std::vector<nn::Tensor> inputs_b;
    unsigned seed = 8008u;
    for (auto& s : shapes) {
        inputs_b.push_back(rand_nchw(s[0], s[1], s[2], s[3], seed++));
    }

    // 每样本 flat 长度 = Σ (num_classes + reg_max*4) * H * W
    // = 21 * (64 + 16 + 4) = 1764
    const size_t cls_out = 5, reg_out = 16;
    const size_t pps = (cls_out + reg_out) * (8 * 8 + 4 * 4 + 2 * 2);

    auto outb_r = head.forward_multi(inputs_b);
    DEBUG_EXPECT_TRUE(outb_r.ok());
    if (!outb_r.ok()) return;
    const nn::Tensor& outb = outb_r.value();
    DEBUG_EXPECT_EQ(outb.size(), 4 * pps);

    double worst = 0.0;
    for (size_t i = 0; i < 4; ++i) {
        std::vector<nn::Tensor> inputs_i;
        for (auto& t : inputs_b) inputs_i.push_back(slice_nchw(t, i));
        auto outi_r = head.forward_multi(inputs_i);
        DEBUG_EXPECT_TRUE(outi_r.ok());
        if (!outi_r.ok()) return;
        DEBUG_EXPECT_EQ(outi_r.value().size(), pps);
        double m = report_diff(("detect fwd sample" + std::to_string(i)).c_str(),
                               outb.data() + i * pps, outi_r.value().data(), pps);
        if (m > worst) worst = m;
    }
    // 1×1 Conv 逐样本同路径 ⇒ 预期逐位一致，容差 1e-5
    DEBUG_EXPECT_TRUE(worst <= 1e-5);
}

// ==============================================================================
// 9) detect_head：B=4 vs 4×B=1 反向独立性（din 切片 + 参数梯度求和）
// ==============================================================================
DEBUG_TEST_F(batch4_operator_fixture, detect_head_b4_vs_b1_backward_independence) {
    nn::operators::DetectHeadOperator head;
    nn::OperatorConfig cfg;
    cfg.type = "detect_head";
    cfg.params["in_channels_list"] = std::vector<int>{16, 32, 64};
    cfg.params["num_classes"] = 5;
    cfg.params["reg_max"] = 4;
    auto sr = head.setup(cfg);
    DEBUG_EXPECT_TRUE(sr.ok());
    if (!sr.ok()) return;
    std::mt19937 rng(99);
    DEBUG_EXPECT_TRUE(head.init_params(rng).ok());

    const std::vector<std::vector<size_t>> shapes = {
        {4, 16, 8, 8}, {4, 32, 4, 4}, {4, 64, 2, 2}
    };
    std::vector<nn::Tensor> inputs_b;
    unsigned seed = 8008u;
    for (auto& s : shapes) {
        inputs_b.push_back(rand_nchw(s[0], s[1], s[2], s[3], seed++));
    }

    const size_t cls_out = 5, reg_out = 16;
    const size_t pps = (cls_out + reg_out) * (8 * 8 + 4 * 4 + 2 * 2);

    // 上游 flat 梯度：4 个样本块互不相同（样本外层布局）
    nn::Tensor g4 = rand_nchw(1, 1, 1, 4 * pps, 9009u);   // 仅借 shape 造 1D 数据
    DEBUG_EXPECT_EQ(g4.size(), 4 * pps);

    // ── 批相位 ──
    zero_grads(head.parameters());
    auto fb = head.forward_multi(inputs_b);
    DEBUG_EXPECT_TRUE(fb.ok());
    if (!fb.ok()) return;
    auto dinb_r = head.backward_multi(g4);
    DEBUG_EXPECT_TRUE(dinb_r.ok());
    if (!dinb_r.ok()) return;
    const std::vector<nn::Tensor>& dinb = dinb_r.value();
    auto dw_batch = snapshot_grads(head.parameters());
    DEBUG_EXPECT_EQ(dinb.size(), static_cast<size_t>(3));

    // ── 单相位：逐样本前向+反向，参数梯度累加 ──
    zero_grads(head.parameters());
    // 预先切好各尺度第 i 样本输入
    std::vector<std::vector<nn::Tensor>> inputs_i(4);
    for (size_t i = 0; i < 4; ++i) {
        for (auto& t : inputs_b) inputs_i[i].push_back(slice_nchw(t, i));
    }

    double worst_din = 0.0;
    for (size_t i = 0; i < 4; ++i) {
        auto fi = head.forward_multi(inputs_i[i]);
        DEBUG_EXPECT_TRUE(fi.ok());
        if (!fi.ok()) return;
        nn::Tensor gi({pps}, std::vector<float>(g4.data() + i * pps,
                                                 g4.data() + (i + 1) * pps));
        auto di_r = head.backward_multi(gi);
        DEBUG_EXPECT_TRUE(di_r.ok());
        if (!di_r.ok()) return;
        const auto& di = di_r.value();
        DEBUG_EXPECT_EQ(di.size(), static_cast<size_t>(3));
        for (size_t s = 0; s < 3; ++s) {
            const size_t Cs = shapes[s][1], Hs = shapes[s][2], Ws = shapes[s][3];
            const size_t per = Cs * Hs * Ws;
            DEBUG_EXPECT_EQ(di[s].size(), per);
            DEBUG_EXPECT_EQ(dinb[s].size(), 4 * per);
            double m = report_diff(("detect din sample" + std::to_string(i)
                                    + " scale" + std::to_string(s)).c_str(),
                                   dinb[s].data() + i * per, di[s].data(), per);
            if (m > worst_din) worst_din = m;
        }
    }
    // 1×1 Conv 逐样本同路径 ⇒ 预期逐位一致，容差 1e-5
    DEBUG_EXPECT_TRUE(worst_din <= 1e-5);

    // 参数梯度：dw_batch == Σ dw_i（求和语义）
    auto dw_single = snapshot_grads(head.parameters());
    report_grads("detect dw/db batch==sum(single)", dw_batch, dw_single);
    double gdiff = grads_max_diff(dw_batch, dw_single);
    DEBUG_EXPECT_TRUE(gdiff >= 0.0);
    DEBUG_EXPECT_TRUE(gdiff <= 1e-4);
}

// ==============================================================================
// main 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    // 注册静默失败防护：显式一次性注册全部内置算子/损失/分配器
    //（c2f setup 经 registry 创建子算子，缺失则 setup 失败）
    AI::neural_network::ensure_built_in_registered();
    return debug::test::run_all_tests();
}
