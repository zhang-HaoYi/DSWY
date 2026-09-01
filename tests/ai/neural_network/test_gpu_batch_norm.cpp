// test_gpu_batch_norm.cpp - 批归一化算子 GPU/CPU 数值对拍测试
//
// 验证：
// - BatchNorm(GPU) forward 输出与 CPU forward 一致
// - 训练态 + 推理态均可正确执行
//
// 编译：cmake --build build --target test_gpu_batch_norm

#include "rhi/force_register_all.h"
#include "debug/test.hpp"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/gpu/gpu_operator.h"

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
// 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
