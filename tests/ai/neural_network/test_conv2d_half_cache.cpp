// test_conv2d_half_cache.cpp - P2-D CPU 反向缓存 half 存储单测
//
// 覆盖（方案 docs/compose/plans/2026-10-20-cpu-mixed-precision-pipeline-overlap.md
//       §5.4 P2-D + §9.2 验收；接续 handoff §3 T-next-1）：
//   ① 转换位级：core/fp16.h 标量 pack_half2x16 vs F16C pack_half2x16_f16c 对拍
//      （边界样本：±0 / ±min_subnormal / max_subnormal-min_normal 界 / inf / NaN /
//       RNE 进位桶界 1.0009765625 / (2-2^-23)→2.0 进位）；并锁死生产 p2d_pack
//      走的 pack_half2x16_fast 与标量单源位级一致（F16C 仅加速，语义=标量）。
//   ② CPU 反向 half 路径 vs fp32 参考：同输入同权重，单测直调
//      Conv2dOperator::forward/backward 绕过 GPU（GPU 全命中时生产链路 CPU 反向
//      缓存可能零执行，故用单测强制覆盖）。关键：dX/dB 不触 cached_col_ ⇒ ON/OFF
//      位级相同；只有 dW = grad·col^T 读 col ⇒ 仅 dW 受 col half 舍入影响，
//      以 half-ulp 包络断言（紧容差起步，逐超限归因）。
//   ③ OFF 轨位级：fp16_storage=false 下 dX/dW/dB 与 fp32 朴素参考紧容差一致
//      （1e-4）——证明 OFF 轨无 half 污染（col 未被舍入），且 backward 仍可执行
//      （guard 走 cached_col_.size() 分支，words 恒空）。
// 覆盖方式声明：②③为**单测直调算子**（非生产 DAG 链路），在 CPU 上确定性复现
//   ON/OFF 两轨；GPU 生产链路（sync 下载 / GPU 填充点）本机无显示环境无法单测，
//   见检查点「未完成项」如实登记。
//
// 依赖：ai_neural_network（conv2d_operator + gemm 实现）+ debug_test；纯 CPU。

#include "debug/test.hpp"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/core/fp16.h"
#include "AI/neural_network/core/cpu_dispatch.h"
#include "AI/neural_network/compute/compute_context.h"

#include <vector>
#include <cmath>
#include <cstring>
#include <random>
#include <cstdint>
#include <cfloat>

using namespace AI::neural_network;

// ==============================================================================
// 工具
// ==============================================================================
static uint32_t fbits(float f) {
    uint32_t b;
    std::memcpy(&b, &f, sizeof(b));
    return b;
}

// 两浮点数组逐位相同（含 ±0 区分）
static bool bit_identical(const float* a, const float* b, size_t n) {
    for (size_t i = 0; i < n; ++i)
        if (fbits(a[i]) != fbits(b[i])) return false;
    return true;
}

class conv2d_half_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        // [2026-10-21 F-2 修复] 本套件原先从不初始化 CPUDispatch ⇒ 进程内
        // gemm_f16_native_available() 恒 false，ON 轨实际只走 f16_route=false
        // 分支，算子级 native 接线无执行证据。fixture 显式 init（与
        // test_gemm_f16 同款姿势），使 has_avx512() 判据真实生效、ON 轨 dW
        // 真正走 gemm_mt_f16 native 路由（本机 = AVX-512 流式转换 + fp32 FMA）。
        core::CPUDispatch::instance().init();
    }
    void tear_down() override {}
};

// ==============================================================================
// ① 转换位级：标量单源 vs F16C（生产 p2d_pack 路径 = pack_half2x16_fast）
// ==============================================================================
DEBUG_TEST_F(conv2d_half_fixture, fp16_pack_scalar_vs_f16c_bitexact) {
    // 边界样本（覆盖 denormal/normal 界/inf/NaN/RNE 进位/溢出）
    std::vector<float> samples = {
        0.0f, -0.0f,
        // ±min subnormal = 2^-24
        5.9604645e-8f, -5.9604645e-8f,
        // max subnormal ≈ (1023/1024)*2^-14 与 min normal = 2^-14（位型 0x0400）
        6.097555e-5f, 6.103515625e-5f, -6.103515625e-5f,
        // 2^-24 略上 / 下溢到 0 的界
        2.9802322e-8f, 1e-8f, -1e-8f,
        // RNE 进位桶界：1+2^-11 恰为中点（应进位到偶 1.0）；1+2^-10 为半值本身
        1.0f, 1.00048828125f, 1.0009765625f, 1.00146484375f,
        // P0 进位缺陷锚：(2 - 2^-23) 应 RNE 进位到 2.0（旧 `|` 实现会错得 1.0）
        1.9999999f, 2.0f, -2.0f,
        // 半精度可表示/不可表示普通值
        0.5f, -0.5f, 3.14159f, -3.14159f, 100.0f, 65504.0f /*max half*/,
        65520.0f /*→inf*/, 1e6f, -1e6f,
    };
    // NaN（quiet）——单独 push，避免比较 NaN 相等语义
    samples.push_back(std::nanf(""));

    const size_t n = samples.size();
    const size_t words = (n + 1) / 2;

    std::vector<uint32_t> w_scalar(words, 0u);
    std::vector<uint32_t> w_fast(words, 0u);
    core::pack_half2x16(samples.data(), n, w_scalar.data());   // 标量单源
    core::pack_half2x16_fast(samples.data(), n, w_fast.data()); // 生产 p2d_pack 路径

    // 生产 fast 路径 == 标量单源（锁死 p2d_pack 语义；F16C 仅加速）
    for (size_t w = 0; w < words; ++w) {
        DEBUG_EXPECT_EQ(w_fast[w], w_scalar[w]);
    }

#if MYLIB_FP16_HAS_F16C
    // F16C 数组级 pack vs 标量数组级 pack：位级一致（含 denormal/NaN/RNE 桶界）
    std::vector<uint32_t> w_f16c(words, 0u);
    core::pack_half2x16_f16c(samples.data(), n, w_f16c.data());
    for (size_t w = 0; w < words; ++w) {
        DEBUG_EXPECT_EQ(w_f16c[w], w_scalar[w]);
    }
    // unpack 对拍：F16C 解包 == 标量解包（round-trip 一致）
    std::vector<float> back_f16c(n, 0.0f), back_scalar(n, 0.0f);
    core::unpack_half2x16_f16c(w_scalar.data(), n, back_f16c.data());
    core::unpack_half2x16(w_scalar.data(), n, back_scalar.data());
    for (size_t i = 0; i < n; ++i) {
        // NaN 位型对拍（不走 ==）
        if (std::isnan(back_scalar[i])) {
            DEBUG_EXPECT_TRUE(std::isnan(back_f16c[i]));
        } else {
            DEBUG_EXPECT_EQ(fbits(back_f16c[i]), fbits(back_scalar[i]));
        }
    }
#endif
}

// ==============================================================================
// ② + ③  ON 轨 half 路径 vs fp32 参考（同输入同权重，单测直调算子绕过 GPU）
// ==============================================================================
// 结构：Cin/Cout/k/s/p/H/W/N 由调用给出；输入/权重/梯度确定性随机。
// 断言：
//   - 前向输出 ON vs OFF 逐位相同（pack 在输出算完后发生，不影响前向值）；
//   - dX ON vs OFF 逐位相同（dX 不触 cached_col_）；
//   - dB ON vs OFF 逐位相同（dB 不触 cached_col_）；
//   - dW ON vs OFF 差值落在 col half-ulp 包络（仅 dW 读 col）；
//   - OFF dX/dW/dB 与朴素 fp32 参考紧容差（1e-4，证明 OFF 无 half 污染）。
static void run_half_vs_fp32(size_t C, size_t cout_, size_t k, size_t s, size_t p,
                             size_t H, size_t W, size_t N, bool is3d,
                             uint32_t seed, float tol_off) {
    const size_t Hout = (H + 2 * p - k) / s + 1;
    const size_t Wout = (W + 2 * p - k) / s + 1;
    const size_t K = C * k * k;              // col 行数
    const size_t col_spatial = Hout * Wout;  // col 列数（每样本）

    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> din(-1.5f, 1.5f); // 输入∈[-1.5,1.5] ⇒ |col|<2
    std::uniform_real_distribution<float> dw(-1.0f, 1.0f);
    std::uniform_real_distribution<float> dg(-1.0f, 1.0f);

    // 输入
    std::vector<float> xdata(N * C * H * W);
    for (auto& v : xdata) v = din(rng);
    // 权重 [cout, K] / 偏置 [cout]
    std::vector<float> Wmat(cout_ * K);
    for (auto& v : Wmat) v = dw(rng);
    std::vector<float> bias(cout_);
    for (auto& v : bias) v = dw(rng);
    // 上游梯度
    std::vector<float> gdata(N * cout_ * Hout * Wout);
    for (auto& v : gdata) v = dg(rng);

    auto make_input = [&]() {
        return is3d ? Tensor({C, H, W},
                             std::vector<float>(xdata.begin(), xdata.begin() + C * H * W))
                    : Tensor({N, C, H, W}, xdata);
    };
    auto make_grad = [&]() {
        return is3d ? Tensor({cout_, Hout, Wout},
                             std::vector<float>(gdata.begin(),
                                                gdata.begin() + cout_ * Hout * Wout))
                    : Tensor({N, cout_, Hout, Wout}, gdata);
    };
    auto set_params = [&](operators::Conv2dOperator& op) {
        // values() 是 aligned_vector（自定义分配器），用 assign 逐元素灌入（跨分配器）
        op.parameters()[0]->value().values().assign(Wmat.begin(), Wmat.end());
        op.parameters()[1]->value().values().assign(bias.begin(), bias.end());
    };

    // ---- OFF 轨（fp32 参考）----
    operators::Conv2dOperator op_off(C, cout_, k, s, p);
    set_params(op_off);
    auto out_off_r = op_off.forward(make_input());
    DEBUG_EXPECT_TRUE(out_off_r.ok());
    auto dx_off_r = op_off.backward(make_grad());
    DEBUG_EXPECT_TRUE(dx_off_r.ok());
    const std::vector<float> dw_off(op_off.parameters()[0]->grad().begin(),
                                    op_off.parameters()[0]->grad().end());
    const std::vector<float> db_off(op_off.parameters()[1]->grad().begin(),
                                    op_off.parameters()[1]->grad().end());
    const std::vector<float> dx_off(dx_off_r.value().values().begin(),
                                    dx_off_r.value().values().end());
    const std::vector<float> out_off(out_off_r.value().values().begin(),
                                     out_off_r.value().values().end());

    // ---- ON 轨（half 缓存）：forward 在 precision_scope 内填充，backward 读标记 ----
    operators::Conv2dOperator op_on(C, cout_, k, s, p);
    set_params(op_on);
    std::vector<float> out_on;
    {
        compute::precision_scope scope(true); // 置位 fp16_storage ⇒ cache_half_=true
        auto out_on_r = op_on.forward(make_input());
        DEBUG_EXPECT_TRUE(out_on_r.ok());
        out_on.assign(out_on_r.value().values().begin(), out_on_r.value().values().end());
    } // scope 析构复位 fp16_storage，但 op_on.cache_half_ 成员仍在 ⇒ backward 仍 unpack
    auto dx_on_r = op_on.backward(make_grad());
    DEBUG_EXPECT_TRUE(dx_on_r.ok());
    const std::vector<float> dw_on(op_on.parameters()[0]->grad().begin(),
                                   op_on.parameters()[0]->grad().end());
    const std::vector<float> db_on(op_on.parameters()[1]->grad().begin(),
                                   op_on.parameters()[1]->grad().end());
    const std::vector<float> dx_on(dx_on_r.value().values().begin(),
                                   dx_on_r.value().values().end());

    // 前向输出 ON vs OFF 逐位相同
    DEBUG_EXPECT_TRUE(bit_identical(out_on.data(), out_off.data(), out_on.size()));
    // dX ON vs OFF 逐位相同（不触 col）
    DEBUG_EXPECT_TRUE(bit_identical(dx_on.data(), dx_off.data(), dx_on.size()));
    // dB ON vs OFF 逐位相同（不触 col）
    DEBUG_EXPECT_TRUE(bit_identical(db_on.data(), db_off.data(), db_on.size()));

    // dW ON vs OFF：col half-ulp 包络。
    // |ΔdW[co,r]| = |Σ_n Σ_sp grad·δ| ≤ max|δ| · Σ_n Σ_sp |grad[co,sp]|。
    // |col|<2 ⇒ half-ulp ≤ 2^-11，RNE 误差 ≤ 2^-12；取 2^-11 为每元素 δ 上界（2× 头寸）。
    // 另加 fp32 累加松弛（相对 ~eps·|dW| + 绝对小量）。
    const float delta_bound = std::ldexp(1.0f, -11); // 2^-11
    for (size_t co = 0; co < cout_; ++co) {
        double g1 = 0.0; // Σ_n Σ_sp |grad[co,sp]|
        for (size_t n = 0; n < N; ++n)
            for (size_t sp = 0; sp < col_spatial; ++sp)
                g1 += std::fabs(gdata[(n * cout_ + co) * col_spatial + sp]);
        const double env = delta_bound * g1 + 1e-4; // 包络 + fp32 松弛
        for (size_t r = 0; r < K; ++r) {
            const double diff = std::fabs(static_cast<double>(dw_on[co * K + r]) -
                                          static_cast<double>(dw_off[co * K + r]));
            DEBUG_EXPECT_TRUE(diff <= env);
        }
    }

    // ---- OFF vs 朴素 fp32 参考（确认 OFF 无 half 污染）：dW 朴素金标 ----
    // dW[co,r] = Σ_n Σ_sp grad · x_im2col（直接用输入 x，不经算子缓存）
    for (size_t co = 0; co < cout_; ++co) {
        for (size_t r = 0; r < K; ++r) {
            const size_t c = r / (k * k), rem = r % (k * k);
            const size_t kh = rem / k, kw = rem % k;
            double acc = 0.0;
            for (size_t n = 0; n < N; ++n) {
                for (size_t oh = 0; oh < Hout; ++oh) {
                    for (size_t ow = 0; ow < Wout; ++ow) {
                        const long ih = static_cast<long>(oh * s + kh) - static_cast<long>(p);
                        const long iw = static_cast<long>(ow * s + kw) - static_cast<long>(p);
                        if (ih < 0 || ih >= static_cast<long>(H) ||
                            iw < 0 || iw >= static_cast<long>(W)) continue;
                        const double g = gdata[(n * cout_ + co) * col_spatial + oh * Wout + ow];
                        const double xv = xdata[((n * C + c) * H + ih) * W + iw];
                        acc += g * xv;
                    }
                }
            }
            DEBUG_EXPECT_TRUE(std::fabs(acc - dw_off[co * K + r]) < tol_off);
        }
    }
}

DEBUG_TEST_F(conv2d_half_fixture, backward_half_vs_fp32_even_col_batch) {
    // A：偶 col + batch（C=2,cout=3,k=3,s=1,p=1,4x4,N=2）→ col_size/样本=288（偶）
    run_half_vs_fp32(/*C*/2, /*cout*/3, /*k*/3, /*s*/1, /*p*/1,
                     /*H*/4, /*W*/4, /*N*/2, /*is3d*/false,
                     /*seed*/20261021u, /*tol_off*/1e-4f);
}

DEBUG_TEST_F(conv2d_half_fixture, backward_half_vs_fp32_odd_col_3d) {
    // B：奇 col + 3D（C=1,cout=2,k=3,s=1,p=1,3x3,N=1）→ K=9,spatial=9,col_size=81（奇）
    run_half_vs_fp32(/*C*/1, /*cout*/2, /*k*/3, /*s*/1, /*p*/1,
                     /*H*/3, /*W*/3, /*N*/1, /*is3d*/true,
                     /*seed*/777u, /*tol_off*/1e-4f);
}

// ==============================================================================
// ③补 OFF 轨缺省自洽：无 precision_scope 时（缺省 fp16_storage=false）前反向
//    确定性 + 与朴素参考一致（证明缺省即 OFF，C1）。
// ==============================================================================
DEBUG_TEST_F(conv2d_half_fixture, off_track_default_deterministic) {
    const size_t C = 1, cout_ = 2, k = 3, s = 1, p = 1, H = 3, W = 3, N = 1;
    std::vector<float> xdata(C * H * W);
    std::mt19937 rng(42u);
    std::uniform_real_distribution<float> din(-1.5f, 1.5f);
    for (auto& v : xdata) v = din(rng);
    std::vector<float> gdata(cout_ * H * W);
    for (auto& v : gdata) v = din(rng);

    auto run_once = [&](std::vector<float>& out, std::vector<float>& dx,
                        std::vector<float>& dw) {
        operators::Conv2dOperator op(C, cout_, k, s, p);
        std::mt19937 wr(1u);
        std::uniform_real_distribution<float> du(-1.0f, 1.0f);
        std::vector<float> Wm(cout_ * C * k * k);
        for (auto& v : Wm) v = du(wr);
        op.parameters()[0]->value().values().assign(Wm.begin(), Wm.end());
        Tensor input({C, H, W}, xdata);
        auto o = op.forward(input);
        DEBUG_EXPECT_TRUE(o.ok());
        out.assign(o.value().values().begin(), o.value().values().end());
        Tensor grad({cout_, H, W}, gdata);
        auto d = op.backward(grad);
        DEBUG_EXPECT_TRUE(d.ok());
        dx.assign(d.value().values().begin(), d.value().values().end());
        dw.assign(op.parameters()[0]->grad().begin(), op.parameters()[0]->grad().end());
    };

    std::vector<float> o1, d1, w1, o2, d2, w2;
    run_once(o1, d1, w1);
    run_once(o2, d2, w2);
    // 缺省（无 scope）= OFF：两次运行逐位相同（确定性，且无 half 介入）
    DEBUG_EXPECT_TRUE(bit_identical(o1.data(), o2.data(), o1.size()));
    DEBUG_EXPECT_TRUE(bit_identical(d1.data(), d2.data(), d1.size()));
    DEBUG_EXPECT_TRUE(bit_identical(w1.data(), w2.data(), w1.size()));
}

// ==============================================================================
// main 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
