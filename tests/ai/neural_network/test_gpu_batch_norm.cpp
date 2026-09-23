// test_gpu_batch_norm.cpp - 批归一化算子 GPU/CPU 数值对拍测试
//
// 验证：
// - BatchNorm(GPU) forward 输出与 CPU forward 一致
// - 训练态 + 推理态均可正确执行
// - **训练态 GPU 前向必须失效自身的 CPU 反向缓存**（P2）：同一实例连续两轮「不同输入」
//   `GPU forward → sync → CPU backward`，两轮都必须用**本轮**的 x̂/统计量求出梯度。
//   反例（第 2 轮沿用第 1 轮输入缓存的陈旧值）实测与本轮 CPU 参考差 ~0.8（本探针实测 0.799752）⇒ 本用例即红。
//   GL 与 DX12 各一条；DX12 侧带缺设备跳过保护。
//
// 编译：cmake --build build --config Release --target test_gpu_batch_norm

#include "rhi/force_register_all.h"
#include "debug/test.hpp"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/gpu/gpu_operator.h"

#include <algorithm>
#include <iostream>
#include <vector>
#include <random>
#include <cmath>

using namespace AI::neural_network;

static constexpr float k_diff_threshold = 1e-3f;

static Tensor make_input(const std::vector<size_t>& shape, unsigned seed = 42) {
    Tensor t(shape);
    std::mt19937 rng(seed);
    for (size_t i = 0; i < t.size(); ++i) {
        t.data()[i] = (static_cast<float>(rng() % 2000) / 1000.0f) - 1.0f;
    }
    return t;
}

class gpu_batch_norm_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        compute::compute_context::instance().initialize(rhi::backend_type::opengl);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

// DX12 夹具（原生 HLSL 路线；无 DX12 设备时用例内安全跳过）
class gpu_batch_norm_dx12_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        compute::compute_context::instance().initialize(rhi::backend_type::directx12);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

// ==============================================================================
// BatchNorm 训练态 forward GPU 对拍
// ==============================================================================
DEBUG_TEST_F(gpu_batch_norm_fixture, bn_train_forward_gpu_vs_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::BatchNormOperator op(4);  // C=4
    op.set_training(true);

    auto in = make_input({1, 4, 6, 3});  // [B=1,C=4,H=6,W=3]（B=1 使 spatial=EC/C 正确）

    // CPU forward
    auto cpu_r = op.forward(in);
    DEBUG_EXPECT_TRUE(cpu_r.ok());
    auto& cpu = cpu_r.value();

    // GPU forward
    op.set_compute_device(compute::compute_device::RHI);
    gpu::ComputeInput ci = gpu::ComputeInput::from_cpu(in, LayoutKind::image);
    auto gpu_r = op.forward_device(ci);
    DEBUG_EXPECT_TRUE(gpu_r.ok());
    DEBUG_EXPECT_TRUE(gpu_r.value().has_gpu());

    auto gt = gpu_r.value().gpu.share_buffer();
    DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gt));
    auto& gpu_out = gt.host_data();

    DEBUG_EXPECT_EQ(gpu_out.size(), cpu.size());
    float max_diff = 0.0f;
    for (size_t i = 0; i < cpu.size(); ++i) {
        max_diff = std::max(max_diff, std::fabs(gpu_out[i] - cpu.data()[i]));
    }
    std::cout << "[BN Train Forward] max_diff=" << max_diff << std::endl;
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
}

// ==============================================================================
// BatchNorm 训练态 backward GPU 对拍（B>1，验证 batch 统计 + x_hat + 批量索引）
// ==============================================================================
DEBUG_TEST_F(gpu_batch_norm_fixture, bn_train_backward_gpu_vs_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    auto in = make_input({2, 4, 6, 3}, 11);   // B=2 触发 batch 索引/统计分支
    auto grad = make_input({2, 4, 6, 3}, 7);

    // CPU 参考：CPU forward(填 x_hat/batch 统计) + CPU backward
    operators::BatchNormOperator op_c(4);
    op_c.set_training(true);
    DEBUG_EXPECT_TRUE(op_c.forward(in).ok());
    auto cpu_dx = op_c.backward(grad);
    DEBUG_EXPECT_TRUE(cpu_dx.ok());

    // GPU：GPU forward(填 batch 统计 + cached_xhat_) + GPU backward
    operators::BatchNormOperator op_g(4);
    op_g.set_training(true);
    op_g.set_compute_device(compute::compute_device::RHI);
    gpu::ComputeInput ci = gpu::ComputeInput::from_cpu(in, LayoutKind::image);
    auto gpu_f = op_g.forward_device(ci);
    DEBUG_EXPECT_TRUE(gpu_f.ok());
    auto* gop = dynamic_cast<gpu::GpuOperator*>(&op_g);
    DEBUG_EXPECT_TRUE(gop != nullptr);
    auto gpu_dx = gop->run_gpu_backward(grad);
    DEBUG_EXPECT_TRUE(gpu_dx.ok());
    // T-P1B：参数梯度批尾 readback —— 检查 Parameter 前先 flush（生产由 trainer Epilogue 调）
    gop->flush_param_grads_to_parameters();

    // 对比 grad_input
    DEBUG_EXPECT_EQ(gpu_dx.value().size(), cpu_dx.value().size());
    float max_dx = 0.0f;
    for (size_t i = 0; i < cpu_dx.value().size(); ++i) {
        max_dx = std::max(max_dx, std::fabs(gpu_dx.value().data()[i] - cpu_dx.value().data()[i]));
    }
    std::cout << "[BN backward] grad_input max_diff=" << max_dx << std::endl;
    DEBUG_EXPECT_TRUE(max_dx < k_diff_threshold);

    // 对比 dgamma / dbeta（GPU 反向已累积到 op_g，CPU 到 op_c）
    auto& g_gamma = op_g.parameters()[0]->grad();   // gamma
    auto& c_gamma = op_c.parameters()[0]->grad();
    auto& g_beta  = op_g.parameters()[1]->grad();   // beta
    auto& c_beta  = op_c.parameters()[1]->grad();
    DEBUG_EXPECT_EQ(g_gamma.size(), c_gamma.size());
    float max_dg = 0.0f, max_db = 0.0f;
    for (size_t c = 0; c < c_gamma.size(); ++c) {
        max_dg = std::max(max_dg, std::fabs(g_gamma[c] - c_gamma[c]));
        max_db = std::max(max_db, std::fabs(g_beta[c] - c_beta[c]));
    }
    std::cout << "[BN backward] dgamma max_diff=" << max_dg
              << ", dbeta max_diff=" << max_db << std::endl;
    DEBUG_EXPECT_TRUE(max_dg < k_diff_threshold);
    DEBUG_EXPECT_TRUE(max_db < k_diff_threshold);
}

// ==============================================================================
// BatchNorm CPU 设备回退
// ==============================================================================
DEBUG_TEST_F(gpu_batch_norm_fixture, bn_cpu_fallback) {
    operators::BatchNormOperator op(4);
    op.set_compute_device(compute::compute_device::CPU);

    auto in = make_input({2, 4, 3, 3});
    gpu::ComputeInput ci = gpu::ComputeInput::from_cpu(in, LayoutKind::image);
    auto res = op.forward_device(ci);
    DEBUG_EXPECT_TRUE(res.ok());
    DEBUG_EXPECT_TRUE(res.value().has_cpu());
    DEBUG_EXPECT_FALSE(res.value().has_gpu());
}

// ==============================================================================
// P2：训练态 GPU 前向必须失效自身的 CPU 反向缓存（同一实例连续两轮「不同输入」）
// ==============================================================================
// 不变量：第 r 轮的 CPU 反向必须用**第 r 轮输入的** x̂ / inv_std / 统计量。
// 旧实现（缺陷）：训练态 GPU 前向成功分支只置 gpu_bwd_buffers_valid_
// （`batch_norm_operator.cpp:471`），**不清** cached_xhat_/cached_inv_std_/
// cached_batch_mean_/cached_batch_var_ ⇒ sync_cpu_backward_cache_from_gpu() 的
// 「CPU 反向缓存已就绪」早退（BASE `46b74321` 时点 `:813`，现 HEAD 为 `:826`）退化为**一次性闩锁** ⇒ 第 2 轮沿用第 1 轮输入的
// x̂/inv_std 却对本轮的 dy 求导 ⇒ 静默错误梯度（实测与本轮参考差 ~0.8，本探针为 0.799752）。
// 区分力：两轮输入 seed 不同 + 逐轮独立的 CPU 参考组 + 「两轮参考组数值必须不同」的元断言
// ⇒「第 2 轮静默复用第 1 轮缓存」必以与本轮参考不符而变红（而非与上轮相同的假绿）。
static void check_bn_two_rounds_own_stats(const char* tag) {
    constexpr size_t kC = 4;
    const std::vector<size_t> shape = {2, kC, 6, 3};   // B=2 触发 batch 统计/索引分支
    const Tensor ins[2] = {make_input(shape, 11), make_input(shape, 29)};  // 两轮输入 seed 不同
    const Tensor grads[2] = {make_input(shape, 13), make_input(shape, 31)};

    // 逐轮独立的 CPU 参考组（全程 CPU）：第 r 轮用**本轮输入**做 forward + backward
    Tensor refs[2];
    for (size_t r = 0; r < 2; ++r) {
        operators::BatchNormOperator op_c(kC);
        op_c.set_training(true);
        auto ref_fwd = op_c.forward(ins[r]);
        DEBUG_EXPECT_TRUE(ref_fwd.ok());
        if (!ref_fwd.ok()) return;
        auto ref_bwd = op_c.backward(grads[r]);
        DEBUG_EXPECT_TRUE(ref_bwd.ok());
        if (!ref_bwd.ok()) {
            std::cout << "[" << tag << "] 第" << (r + 1) << "轮 CPU 参考 backward 失败: "
                      << ref_bwd.message() << std::endl;
            return;
        }
        refs[r] = ref_bwd.value();
    }

    // 元断言：两轮参考组必须**数值不同**，否则「第 2 轮与本轮参考组对比」是空门禁（永不失败）
    DEBUG_EXPECT_EQ(refs[0].size(), refs[1].size());
    float ref_gap = 0.0f;
    const size_t n_ref = std::min(refs[0].size(), refs[1].size());
    for (size_t i = 0; i < n_ref; ++i) {
        ref_gap = std::max(ref_gap, std::fabs(refs[0].data()[i] - refs[1].data()[i]));
    }
    std::cout << "[" << tag << "] 两轮 CPU 参考组差异 max_diff=" << ref_gap
              << "（应远大于阈值，否则门禁无区分力）" << std::endl;
    DEBUG_EXPECT_TRUE(ref_gap > k_diff_threshold);

    // GPU 组：**同一个**算子实例连续两轮（模拟连续两个 batch：每轮 前向 → sync → CPU 反向）
    operators::BatchNormOperator op_g(kC);
    op_g.set_training(true);
    op_g.set_compute_device(compute::compute_device::RHI);
    for (size_t r = 0; r < 2; ++r) {
        auto fwd = op_g.forward_device(gpu::ComputeInput::from_cpu(ins[r], LayoutKind::image));
        DEBUG_EXPECT_TRUE(fwd.ok());
        if (!fwd.ok()) {
            std::cout << "[" << tag << "] 第" << (r + 1) << "轮 GPU 前向失败: "
                      << fwd.message() << std::endl;
            return;
        }
        DEBUG_EXPECT_TRUE(fwd.value().has_gpu());
        // 生产链（dag_trainer）在回退 CPU 反向前调用 sync
        DEBUG_EXPECT_TRUE(op_g.sync_cpu_backward_cache_from_gpu());

        auto bwd = op_g.backward(grads[r]);
        DEBUG_EXPECT_TRUE(bwd.ok());
        if (!bwd.ok()) {
            std::cout << "[" << tag << "] 第" << (r + 1) << "轮 CPU backward 失败: "
                      << bwd.message() << std::endl;
            return;
        }
        // 长度断言：下面逐元素比较用 min(size)，没有它「梯度整体为空」会真空通过
        DEBUG_EXPECT_EQ(bwd.value().size(), refs[r].size());
        float md = 0.0f;
        float max_abs = 0.0f;
        size_t n_nonfinite = 0;
        const size_t n = std::min(bwd.value().size(), refs[r].size());
        for (size_t i = 0; i < n; ++i) {
            const float got = bwd.value().data()[i];
            if (!std::isfinite(got) || !std::isfinite(refs[r].data()[i])) ++n_nonfinite;
            md = std::max(md, std::fabs(got - refs[r].data()[i]));
            max_abs = std::max(max_abs, std::fabs(got));
        }
        std::cout << "[" << tag << "] 第" << (r + 1) << "轮 CPU backward: grad_input n="
                  << bwd.value().size() << " max_abs=" << max_abs
                  << " 非有限=" << n_nonfinite
                  << " 与本轮 CPU 参考 max_diff=" << md << std::endl;
        DEBUG_EXPECT_TRUE(max_abs > 0.0f);                       // 防全零假绿
        DEBUG_EXPECT_EQ(n_nonfinite, static_cast<size_t>(0));    // max_diff 对 NaN 失明 → 单独计数
        DEBUG_EXPECT_TRUE(md < k_diff_threshold);                // 每轮都必须对**本轮**参考达标
    }
}

// ── 用例 4（P2，GL）：两轮不同输入各自用本轮统计 ──
DEBUG_TEST_F(gpu_batch_norm_fixture, bn_two_rounds_different_input_uses_own_stats) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    check_bn_two_rounds_own_stats("BN两轮(GL)");
}

// ── 用例 5（P2，DX12）：同上，走原生 HLSL 路线（缺设备则跳过）──
DEBUG_TEST_F(gpu_batch_norm_dx12_fixture, bn_two_rounds_different_input_uses_own_stats_hlsl) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() || ctx.backend() != rhi::backend_type::directx12) {
        std::cout << "[跳过] DX12 后端不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    check_bn_two_rounds_own_stats("BN两轮(DX12)");
}

// ==============================================================================
// 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
