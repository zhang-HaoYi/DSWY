// test_gpu_activation.cpp - 激活算子 GPU/CPU 数值对拍测试
//
// 验证（GPU spec 第 7 节「算子级对拍」）：
// - 激活算子(GPU) 前向输出与 CPU 前向输出一致（max_diff < 阈值）
// - GPU 不可用 / 设备=CPU 时静默回退 CPU，结果仍正确
//
// 依赖：
// - compute_context（RHI 上下文，需后端注册代码） + 激活算子 GPU 路径
// - 后端：链接 rhi_opengl / rhi_dx12（WHOLE_ARCHIVE），并 include force_register_all.h
//
// 编译：
//   cmake --build build --target test_gpu_activation

#include "rhi/force_register_all.h"
#include "debug/test.hpp"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/operators/activation_operator.h"

#include <iostream>
#include <vector>
#include <random>
#include <cmath>

using namespace AI::neural_network;

// 对拍阈值
static constexpr float k_diff_threshold = 1e-3f;

// 计算 CPU 参考结果（复用算子自身 forward 即可）
static Tensor cpu_forward(operators::ActivationOperator& op, const Tensor& in) {
    auto r = op.forward(in);
    return r.ok() ? r.value() : Tensor(in.shape());
}

// 生成随机输入张量
static Tensor make_input(const std::vector<size_t>& shape, unsigned seed = 42) {
    Tensor t(shape);
    std::mt19937 rng(seed);
    for (size_t i = 0; i < t.size(); ++i) {
        t.data()[i] = (static_cast<float>(rng() % 2000) / 1000.0f) - 1.0f;  // [-1,1]
    }
    return t;
}

// GPU 路径前向：从 CPU 输入上传 → forward_device → 读回 host
static bool gpu_forward(operators::ActivationOperator& op, const Tensor& in,
                        std::vector<float>& out_host, std::string& err) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) { err = "GPU 上下文不可用，跳过 GPU 路径"; return false; }

    op.set_compute_device(compute::compute_device::RHI);
    gpu::ComputeInput ci = gpu::ComputeInput::from_cpu(in, LayoutKind::image);
    auto res = op.forward_device(ci);
    if (!res.ok()) { err = "forward_device 失败: " + res.message(); return false; }
    if (!res.value().has_gpu()) { err = "结果未在 GPU（未走最少传输）"; return false; }

    // 从 GPU 读回 host_data（复用计算上下文读回逻辑）
    auto gt = res.value().gpu.share_buffer();
    if (!ctx.download_from_gpu(gt)) { err = "下载失败: " + ctx.last_error(); return false; }
    out_host = gt.host_data();
    return true;
}

// ==============================================================================
// 测试夹具：set_up 初始化 compute_context（OpenGL 优先），tear_down 关闭
// ==============================================================================

class gpu_activation_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        // 初始化 compute_context；失败则后续用例检测 available() 跳过 GPU 路径
        compute::compute_context::instance().initialize(rhi::backend_type::opengl);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

// ==============================================================================
// ReLU GPU 对拍
// ==============================================================================
DEBUG_TEST_F(gpu_activation_fixture, relu_gpu_vs_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::ActivationOperator op(operators::ActivationType::RELU);
    auto in = make_input({2, 3, 4});   // [B,C,H,W] 整批语义

    std::vector<float> gpu_out;
    std::string err;
    if (!gpu_forward(op, in, gpu_out, err)) { 
        std::cout << err << std::endl; 
        DEBUG_EXPECT_TRUE(false); 
        return; 
    }

    auto cpu = cpu_forward(op, in);
    DEBUG_EXPECT_EQ(gpu_out.size(), cpu.size());
    float max_diff = 0.0f;
    for (size_t i = 0; i < cpu.size() && i < gpu_out.size(); ++i) {
        max_diff = std::max(max_diff, std::fabs(gpu_out[i] - cpu.data()[i]));
    }
    std::cout << "[ReLU] max_diff=" << max_diff << std::endl;
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
}

// ==============================================================================
// Sigmoid GPU 对拍
// ==============================================================================
DEBUG_TEST_F(gpu_activation_fixture, sigmoid_gpu_vs_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::ActivationOperator op(operators::ActivationType::SIGMOID);
    auto in = make_input({2, 3, 4});

    std::vector<float> gpu_out;
    std::string err;
    if (!gpu_forward(op, in, gpu_out, err)) { std::cout << err << std::endl; DEBUG_EXPECT_TRUE(false); return; }

    auto cpu = cpu_forward(op, in);
    float max_diff = 0.0f;
    for (size_t i = 0; i < cpu.size() && i < gpu_out.size(); ++i) {
        max_diff = std::max(max_diff, std::fabs(gpu_out[i] - cpu.data()[i]));
    }
    std::cout << "[Sigmoid] max_diff=" << max_diff << std::endl;
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
}

// ==============================================================================
// 设备=CPU（含 GPU 可用但未设 RHI）时回退 CPU，结果仍正确
// ==============================================================================
DEBUG_TEST_F(gpu_activation_fixture, cpu_device_fallback_correct) {
    operators::ActivationOperator op(operators::ActivationType::TANH);
    op.set_compute_device(compute::compute_device::CPU);  // 即使 GPU 可用也不走 GPU
    auto in = make_input({4, 8});

    gpu::ComputeInput ci = gpu::ComputeInput::from_cpu(in, LayoutKind::image);
    auto res = op.forward_device(ci);
    DEBUG_EXPECT_TRUE(res.ok());

    // 设备=CPU 时结果应为 CPU 数据（不持有 GPU buffer）
    DEBUG_EXPECT_TRUE(res.value().has_cpu());
    DEBUG_EXPECT_FALSE(res.value().has_gpu());

    // 与直接 CPU forward 对拍
    auto expected = cpu_forward(op, in);
    const auto& got = res.value().cpu;
    float max_diff = 0.0f;
    for (size_t i = 0; i < expected.size() && i < got.size(); ++i) {
        max_diff = std::max(max_diff, std::fabs(got.data()[i] - expected.data()[i]));
    }
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
}

// ==============================================================================
// 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}