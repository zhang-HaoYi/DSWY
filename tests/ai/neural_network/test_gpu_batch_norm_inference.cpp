// test_gpu_batch_norm_inference.cpp - BatchNorm 推理态 GPU 核与 CPU 对拍测试
//
// 验证：
// - BatchNorm inference GPU forward 输出与 CPU forward 一致
// - 推理态使用 running_mean/running_var 的单 pass GPU 路径正确
//
// 编译：cmake --build build --target test_gpu_batch_norm_inference

#include "rhi/force_register_all.h"
#include "debug/test.hpp"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/gpu/gpu_operator.h"

#include <iostream>
#include <vector>
#include <random>
#include <cmath>
#include <cstring>

using namespace AI::neural_network;

static constexpr float k_diff_threshold = 1e-5f;

// 生成固定随机输入
static Tensor make_input(const std::vector<size_t>& shape, unsigned seed = 42) {
    Tensor t(shape);
    std::mt19937 rng(seed);
    for (size_t i = 0; i < t.size(); ++i) {
        t.data()[i] = (static_cast<float>(rng() % 2000) / 1000.0f) - 1.0f;
    }
    return t;
}

class gpu_batch_norm_inference_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        compute::compute_context::instance().initialize(rhi::backend_type::opengl);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

// ==============================================================================
// BatchNorm 推理态 forward GPU 对拍（B=1）
// ==============================================================================
DEBUG_TEST_F(gpu_batch_norm_inference_fixture, bn_inference_forward_gpu_vs_cpu_b1) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    constexpr size_t C = 3;
    operators::BatchNormOperator op(C);
    op.set_training(false);

    // 设置非平凡的 gamma/beta/running_mean/running_var
    // gamma = [0.5, 1.5, 2.0], beta = [0.1, -0.2, 0.3]
    // running_mean = [0.1, -0.5, 0.0], running_var = [1.0, 2.0, 0.5]
    core::aligned_vector<float> gamma_vals = {0.5f, 1.5f, 2.0f};
    core::aligned_vector<float> beta_vals  = {0.1f, -0.2f, 0.3f};
    core::aligned_vector<float> rm_vals    = {0.1f, -0.5f, 0.0f};
    core::aligned_vector<float> rv_vals    = {1.0f, 2.0f, 0.5f};

    // 通过 Parameter 接口设置 gamma/beta
    auto& gv = op.parameters()[0]->value().values();
    auto& bv = op.parameters()[1]->value().values();
    gv = gamma_vals;
    bv = beta_vals;

    auto sr = op.set_running(rm_vals, rv_vals);
    DEBUG_EXPECT_TRUE(sr.ok());

    // [B=1, C=3, H=4, W=2] 输入
    auto in = make_input({1, C, 4, 2}, 123);

    // CPU forward 参考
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
    std::cout << "[BN Inference B=1] max_diff=" << max_diff << std::endl;
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
}

// ==============================================================================
// BatchNorm 推理态 forward GPU 对拍（B=2，多 batch）
// ==============================================================================
DEBUG_TEST_F(gpu_batch_norm_inference_fixture, bn_inference_forward_gpu_vs_cpu_b2) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    constexpr size_t C = 4;
    operators::BatchNormOperator op(C);
    op.set_training(false);

    // gamma = [1.0, 0.5, 2.0, 0.8]
    // beta = [0.0, 0.1, -0.1, 0.05]
    // running_mean = [0.2, -0.3, 0.0, 0.5]
    // running_var = [1.0, 0.5, 2.0, 1.5]
    core::aligned_vector<float> gamma_vals = {1.0f, 0.5f, 2.0f, 0.8f};
    core::aligned_vector<float> beta_vals  = {0.0f, 0.1f, -0.1f, 0.05f};
    core::aligned_vector<float> rm_vals    = {0.2f, -0.3f, 0.0f, 0.5f};
    core::aligned_vector<float> rv_vals    = {1.0f, 0.5f, 2.0f, 1.5f};

    auto& gv = op.parameters()[0]->value().values();
    auto& bv = op.parameters()[1]->value().values();
    gv = gamma_vals;
    bv = beta_vals;
    auto sr = op.set_running(rm_vals, rv_vals);
    DEBUG_EXPECT_TRUE(sr.ok());

    // [B=2, C=4, H=3, W=3]
    auto in = make_input({2, C, 3, 3}, 456);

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
    std::cout << "[BN Inference B=2] max_diff=" << max_diff << std::endl;
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
}

// ==============================================================================
// BatchNorm 推理态：GPU 保持在 GPU 上（不回退 CPU）
// ==============================================================================
DEBUG_TEST_F(gpu_batch_norm_inference_fixture, bn_inference_stays_on_gpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    constexpr size_t C = 2;
    operators::BatchNormOperator op(C);
    op.set_training(false);

    // 默认 gamma=1, beta=0, running_mean=0, running_var=1
    auto in = make_input({1, C, 4, 4}, 789);

    // 未调用 CPU forward，直接走 GPU 路径
    op.set_compute_device(compute::compute_device::RHI);
    gpu::ComputeInput ci = gpu::ComputeInput::from_cpu(in, LayoutKind::image);
    auto gpu_r = op.forward_device(ci);
    DEBUG_EXPECT_TRUE(gpu_r.ok());
    // 推理态应成功返回 GPU 结果（不再回退 CPU）
    DEBUG_EXPECT_TRUE(gpu_r.value().has_gpu());

    std::cout << "[BN Inference stays-on-GPU] output is GPU: true" << std::endl;
}

// ==============================================================================
// 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
