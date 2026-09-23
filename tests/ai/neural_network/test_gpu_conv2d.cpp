// test_gpu_conv2d.cpp - 卷积算子 GPU/CPU 数值对拍测试
//
// 验证：
// - Conv2d(GPU) forward 输出与 CPU forward 一致
// - GPU 不可用 / 设备=CPU 时静默回退 CPU
//
// 编译：cmake --build build --target test_gpu_conv2d

#include "rhi/force_register_all.h"
#include "debug/test.hpp"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/gpu/gpu_operator.h"
#include "AI/neural_network/basic/parameter.h"

#include <iostream>
#include <vector>
#include <random>
#include <cmath>

using namespace AI::neural_network;

static constexpr float k_diff_threshold = 1e-4f;

static Tensor make_input(const std::vector<size_t>& shape, unsigned seed = 42) {
    Tensor t(shape);
    std::mt19937 rng(seed);
    for (size_t i = 0; i < t.size(); ++i) {
        t.data()[i] = (static_cast<float>(rng() % 2000) / 1000.0f) - 1.0f;
    }
    return t;
}

class gpu_conv2d_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        compute::compute_context::instance().initialize(rhi::backend_type::opengl);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

// ==============================================================================
// Conv2d forward GPU 对拍（3x3 kernel）
// ==============================================================================
DEBUG_TEST_F(gpu_conv2d_fixture, conv2d_3x3_gpu_vs_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::Conv2dOperator op(3, 8, 3, 1, 1);  // in=3, out=8, k=3, s=1, p=1
    std::mt19937 rng(123);
    op.init_params(rng);

    auto in = make_input({1, 3, 8, 8});  // [B=1,C=3,H=8,W=8]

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
    std::cout << "[Conv2d 3x3] max_diff=" << max_diff << std::endl;
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
}

// ==============================================================================
// Conv2d forward GPU 对拍（1x1 kernel）
// ==============================================================================
DEBUG_TEST_F(gpu_conv2d_fixture, conv2d_1x1_gpu_vs_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::Conv2dOperator op(8, 16, 1, 1, 0);  // in=8, out=16, k=1, s=1, p=0
    std::mt19937 rng(456);
    op.init_params(rng);

    auto in = make_input({1, 8, 4, 4});

    auto cpu_r = op.forward(in);
    DEBUG_EXPECT_TRUE(cpu_r.ok());
    auto& cpu = cpu_r.value();

    op.set_compute_device(compute::compute_device::RHI);
    gpu::ComputeInput ci = gpu::ComputeInput::from_cpu(in, LayoutKind::image);
    auto gpu_r = op.forward_device(ci);
    DEBUG_EXPECT_TRUE(gpu_r.ok());

    auto gt = gpu_r.value().gpu.share_buffer();
    DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gt));
    auto& gpu_out = gt.host_data();

    float max_diff = 0.0f;
    for (size_t i = 0; i < cpu.size(); ++i) {
        max_diff = std::max(max_diff, std::fabs(gpu_out[i] - cpu.data()[i]));
    }
    std::cout << "[Conv2d 1x1] max_diff=" << max_diff << std::endl;
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
}

// ==============================================================================
// Conv2d backward GPU 对拍（BC=3>1 且 B=2，验证 grad_input 批量分解 + grad_weights 解 IC）
// ==============================================================================
DEBUG_TEST_F(gpu_conv2d_fixture, conv2d_backward_gpu_vs_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::Conv2dOperator op_c(3, 8, 3, 1, 1);  // in=3,out=8,k=3,s=1,p=1
    operators::Conv2dOperator op_g(3, 8, 3, 1, 1);
    std::mt19937 crng(2024);
    op_c.init_params(crng);
    std::mt19937 grng(2024);   // 同种子 → 参数一致
    op_g.init_params(grng);

    auto in = make_input({2, 3, 8, 8}, 55);    // B=2, C=3>1
    auto grad = make_input({2, 8, 8, 8}, 9);   // [B,OC,OH,OW]

    // CPU 参考
    DEBUG_EXPECT_TRUE(op_c.forward(in).ok());
    auto cpu_dx = op_c.backward(grad);
    DEBUG_EXPECT_TRUE(cpu_dx.ok());

    // GPU：先 CPU forward 填 cached_input_/cached_batch_n_，再 GPU backward
    DEBUG_EXPECT_TRUE(op_g.forward(in).ok());
    op_g.set_compute_device(compute::compute_device::RHI);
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
    std::cout << "[Conv backward] grad_input max_diff=" << max_dx << std::endl;
    DEBUG_EXPECT_TRUE(max_dx < k_diff_threshold);

    // 对比 weight / bias 梯度（GPU 反向已累积到 op_g，CPU 到 op_c）
    auto& gw = op_g.parameters()[0]->grad();   // weight
    auto& cw = op_c.parameters()[0]->grad();
    auto& gb = op_g.parameters()[1]->grad();   // bias
    auto& cb = op_c.parameters()[1]->grad();
    DEBUG_EXPECT_EQ(gw.size(), cw.size());
    float max_dw = 0.0f, max_db = 0.0f;
    for (size_t i = 0; i < cw.size(); ++i) {
        max_dw = std::max(max_dw, std::fabs(gw[i] - cw[i]));
    }
    for (size_t i = 0; i < cb.size(); ++i) {
        max_db = std::max(max_db, std::fabs(gb[i] - cb[i]));
    }
    std::cout << "[Conv backward] grad_weights max_diff=" << max_dw
              << ", grad_bias max_diff=" << max_db << std::endl;
    DEBUG_EXPECT_TRUE(max_dw < k_diff_threshold);
    DEBUG_EXPECT_TRUE(max_db < k_diff_threshold);
}

// ==============================================================================
// Conv2d CPU 设备回退
// ==============================================================================
DEBUG_TEST_F(gpu_conv2d_fixture, conv2d_cpu_fallback) {
    operators::Conv2dOperator op(3, 8, 3, 1, 1);
    std::mt19937 rng(123);
    op.init_params(rng);
    op.set_compute_device(compute::compute_device::CPU);

    auto in = make_input({1, 3, 8, 8});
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
