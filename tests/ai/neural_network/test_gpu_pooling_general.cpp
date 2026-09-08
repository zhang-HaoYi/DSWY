// test_gpu_pooling_general.cpp - 通用池化核 GPU/CPU 数值对拍测试
//
// 验证（在 test_gpu_pooling.cpp 2x2 基础上扩展）：
// - 各种 kernel_size（3x3、5x5、7x7）的 MaxPool / AvgPool GPU 前向输出与 CPU 一致
// - padding 场景的正确性
// - stride != kernel_size 的场景
// - MaxPool 非 2x2 会回退 CPU（gpu_kernel_supported 仅对 2x2 返回 true），
//   但 forward_device 仍应给出与 CPU forward 相同的结果
// - AvgPool 通用核支持任意 kernel_size，GPU 路径使用 k_pooling_general_glsl
//
// 编译：cmake --build build --target test_gpu_pooling_general

#include "rhi/force_register_all.h"
#include "debug/test.hpp"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/operators/pooling_operator.h"

#include <iostream>
#include <vector>
#include <random>
#include <cmath>
#include <functional>

using namespace AI::neural_network;

static constexpr float k_diff_threshold = 1e-5f;

// 生成随机输入张量
static Tensor make_input(const std::vector<size_t>& shape, unsigned seed = 42) {
    Tensor t(shape);
    std::mt19937 rng(seed);
    for (size_t i = 0; i < t.size(); ++i) {
        t.data()[i] = static_cast<float>(rng() % 1000) / 100.0f;  // [0, 10)
    }
    return t;
}

// 计算输出尺寸
static size_t calc_out_dim(size_t in_dim, size_t kernel, size_t stride, size_t padding) {
    return (in_dim + 2 * padding - kernel) / stride + 1;
}

// 通用对拍辅助：运行 CPU forward 和 forward_device，比较输出
static void run_forward_compare(
    const char* test_name,
    std::function<std::unique_ptr<operators::MaxPoolOperator>()> make_max_op,
    std::function<std::unique_ptr<operators::AvgPoolOperator>()> make_avg_op,
    const std::vector<size_t>& shape, bool is_max_pool) {

    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    auto in = make_input(shape, 42);

    if (is_max_pool) {
        // MaxPool
        auto op_cpu = make_max_op();
        auto op_gpu = make_max_op();

        auto cpu_r = op_cpu->forward(in);
        DEBUG_EXPECT_TRUE(cpu_r.ok());
        auto& cpu_out = cpu_r.value();

        op_gpu->set_compute_device(compute::compute_device::RHI);
        gpu::ComputeInput ci = gpu::ComputeInput::from_cpu(in, LayoutKind::image);
        auto gpu_r = op_gpu->forward_device(ci);
        DEBUG_EXPECT_TRUE(gpu_r.ok());

        // 拿到结果（可能是 GPU 或 CPU 回退）
        const Tensor* result = nullptr;
        if (gpu_r.value().has_gpu()) {
            auto gt = gpu_r.value().gpu.share_buffer();
            DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gt));
            result = &gt.host_data();
        } else {
            result = &gpu_r.value().cpu;
        }

        DEBUG_EXPECT_EQ(result->size(), cpu_out.size());
        float max_diff = 0.0f;
        for (size_t i = 0; i < cpu_out.size(); ++i) {
            max_diff = std::max(max_diff, std::fabs(result->data()[i] - cpu_out.data()[i]));
        }
        std::cout << "[" << test_name << " MaxPool] max_diff=" << max_diff << std::endl;
        DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
    } else {
        // AvgPool
        auto op_cpu = make_avg_op();
        auto op_gpu = make_avg_op();

        auto cpu_r = op_cpu->forward(in);
        DEBUG_EXPECT_TRUE(cpu_r.ok());
        auto& cpu_out = cpu_r.value();

        op_gpu->set_compute_device(compute::compute_device::RHI);
        gpu::ComputeInput ci = gpu::ComputeInput::from_cpu(in, LayoutKind::image);
        auto gpu_r = op_gpu->forward_device(ci);
        DEBUG_EXPECT_TRUE(gpu_r.ok());

        const Tensor* result = nullptr;
        if (gpu_r.value().has_gpu()) {
            auto gt = gpu_r.value().gpu.share_buffer();
            DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gt));
            result = &gt.host_data();
        } else {
            result = &gpu_r.value().cpu;
        }

        DEBUG_EXPECT_EQ(result->size(), cpu_out.size());
        float max_diff = 0.0f;
        for (size_t i = 0; i < cpu_out.size(); ++i) {
            max_diff = std::max(max_diff, std::fabs(result->data()[i] - cpu_out.data()[i]));
        }
        std::cout << "[" << test_name << " AvgPool] max_diff=" << max_diff << std::endl;
        DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
    }
}

// ==============================================================================
// 测试夹具
// ==============================================================================
class gpu_pooling_general_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        compute::compute_context::instance().initialize(rhi::backend_type::opengl);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

// ==============================================================================
// 3x3 池化
// ==============================================================================
DEBUG_TEST_F(gpu_pooling_general_fixture, maxpool_3x3_gpu_vs_cpu) {
    // MaxPool 3x3 stride=3 padding=0: 输入 9x9 → 输出 3x3
    run_forward_compare("3x3 s=3 p=0",
        []() { return std::make_unique<operators::MaxPoolOperator>(3, 3, 0); },
        []() { return std::make_unique<operators::AvgPoolOperator>(3, 3, 0); },
        {1, 4, 9, 9}, true);
}

DEBUG_TEST_F(gpu_pooling_general_fixture, avgpool_3x3_gpu_vs_cpu) {
    // AvgPool 3x3 stride=3 padding=0: 输入 9x9 → 输出 3x3
    run_forward_compare("3x3 s=3 p=0",
        []() { return std::make_unique<operators::MaxPoolOperator>(3, 3, 0); },
        []() { return std::make_unique<operators::AvgPoolOperator>(3, 3, 0); },
        {1, 4, 9, 9}, false);
}

// ==============================================================================
// 5x5 池化
// ==============================================================================
DEBUG_TEST_F(gpu_pooling_general_fixture, maxpool_5x5_gpu_vs_cpu) {
    // MaxPool 5x5 stride=5 padding=0: 输入 15x15 → 输出 3x3
    run_forward_compare("5x5 s=5 p=0",
        []() { return std::make_unique<operators::MaxPoolOperator>(5, 5, 0); },
        []() { return std::make_unique<operators::AvgPoolOperator>(5, 5, 0); },
        {1, 2, 15, 15}, true);
}

DEBUG_TEST_F(gpu_pooling_general_fixture, avgpool_5x5_gpu_vs_cpu) {
    run_forward_compare("5x5 s=5 p=0",
        []() { return std::make_unique<operators::MaxPoolOperator>(5, 5, 0); },
        []() { return std::make_unique<operators::AvgPoolOperator>(5, 5, 0); },
        {1, 2, 15, 15}, false);
}

// ==============================================================================
// 7x7 池化
// ==============================================================================
DEBUG_TEST_F(gpu_pooling_general_fixture, maxpool_7x7_gpu_vs_cpu) {
    // MaxPool 7x7 stride=7 padding=0: 输入 14x14 → 输出 2x2
    run_forward_compare("7x7 s=7 p=0",
        []() { return std::make_unique<operators::MaxPoolOperator>(7, 7, 0); },
        []() { return std::make_unique<operators::AvgPoolOperator>(7, 7, 0); },
        {1, 3, 14, 14}, true);
}

DEBUG_TEST_F(gpu_pooling_general_fixture, avgpool_7x7_gpu_vs_cpu) {
    run_forward_compare("7x7 s=7 p=0",
        []() { return std::make_unique<operators::MaxPoolOperator>(7, 7, 0); },
        []() { return std::make_unique<operators::AvgPoolOperator>(7, 7, 0); },
        {1, 3, 14, 14}, false);
}

// ==============================================================================
// 3x3 stride=1 (重叠窗口)
// ==============================================================================
DEBUG_TEST_F(gpu_pooling_general_fixture, avgpool_3x3_stride1) {
    // AvgPool 3x3 stride=1 padding=0: 输入 6x6 → 输出 4x4
    run_forward_compare("3x3 s=1 p=0",
        []() { return std::make_unique<operators::MaxPoolOperator>(3, 1, 0); },
        []() { return std::make_unique<operators::AvgPoolOperator>(3, 1, 0); },
        {1, 4, 6, 6}, false);
}

DEBUG_TEST_F(gpu_pooling_general_fixture, maxpool_3x3_stride1) {
    run_forward_compare("3x3 s=1 p=0",
        []() { return std::make_unique<operators::MaxPoolOperator>(3, 1, 0); },
        []() { return std::make_unique<operators::AvgPoolOperator>(3, 1, 0); },
        {1, 4, 6, 6}, true);
}

// ==============================================================================
// 带 padding 场景
// ==============================================================================
DEBUG_TEST_F(gpu_pooling_general_fixture, avgpool_3x3_padding1) {
    // AvgPool 3x3 stride=1 padding=1: 输入 6x6 → 输出 6x6
    run_forward_compare("3x3 s=1 p=1",
        []() { return std::make_unique<operators::MaxPoolOperator>(3, 1, 1); },
        []() { return std::make_unique<operators::AvgPoolOperator>(3, 1, 1); },
        {1, 4, 6, 6}, false);
}

DEBUG_TEST_F(gpu_pooling_general_fixture, maxpool_3x3_padding1) {
    run_forward_compare("3x3 s=1 p=1",
        []() { return std::make_unique<operators::MaxPoolOperator>(3, 1, 1); },
        []() { return std::make_unique<operators::AvgPoolOperator>(3, 1, 1); },
        {1, 4, 6, 6}, true);
}

DEBUG_TEST_F(gpu_pooling_general_fixture, avgpool_5x5_padding2) {
    // AvgPool 5x5 stride=1 padding=2: 输入 8x8 → 输出 8x8
    run_forward_compare("5x5 s=1 p=2",
        []() { return std::make_unique<operators::MaxPoolOperator>(5, 1, 2); },
        []() { return std::make_unique<operators::AvgPoolOperator>(5, 1, 2); },
        {1, 2, 8, 8}, false);
}

// ==============================================================================
// 5x5 stride=2 padding=1: 输入 10x10 → 输出 5x5
// ==============================================================================
DEBUG_TEST_F(gpu_pooling_general_fixture, avgpool_5x5_stride2_pad1) {
    run_forward_compare("5x5 s=2 p=1",
        []() { return std::make_unique<operators::MaxPoolOperator>(5, 2, 1); },
        []() { return std::make_unique<operators::AvgPoolOperator>(5, 2, 1); },
        {1, 3, 10, 10}, false);
}

DEBUG_TEST_F(gpu_pooling_general_fixture, maxpool_5x5_stride2_pad1) {
    run_forward_compare("5x5 s=2 p=1",
        []() { return std::make_unique<operators::MaxPoolOperator>(5, 2, 1); },
        []() { return std::make_unique<operators::AvgPoolOperator>(5, 2, 1); },
        {1, 3, 10, 10}, true);
}

// ==============================================================================
// 多通道 + 多 batch 场景
// ==============================================================================
DEBUG_TEST_F(gpu_pooling_general_fixture, avgpool_3x3_batch2_channels8) {
    // [B=2, C=8, H=12, W=12], kernel=3, stride=3, padding=0 → [2, 8, 4, 4]
    run_forward_compare("3x3 s=3 p=0 B=2 C=8",
        []() { return std::make_unique<operators::MaxPoolOperator>(3, 3, 0); },
        []() { return std::make_unique<operators::AvgPoolOperator>(3, 3, 0); },
        {2, 8, 12, 12}, false);
}

DEBUG_TEST_F(gpu_pooling_general_fixture, maxpool_3x3_batch2_channels8) {
    run_forward_compare("3x3 s=3 p=0 B=2 C=8",
        []() { return std::make_unique<operators::MaxPoolOperator>(3, 3, 0); },
        []() { return std::make_unique<operators::AvgPoolOperator>(3, 3, 0); },
        {2, 8, 12, 12}, true);
}

// ==============================================================================
// 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
