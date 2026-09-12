// test_gpu_conv2d_gemm.cpp - Conv2d GEMM 路径正确性测试
//
// 验证：
// - 小输入（低于 GEMM 阈值 IC*K*K*OH*OW ≤ 1024）：朴素 GPU 路径仍正确
// - 大输入（高于阈值）：GEMM GPU 路径与 CPU forward 结果一致
// - 多 batch（B=2, B=4）大输入：GEMM 路径批量正确性
//
// 编译：cmake --build build --target test_gpu_conv2d_gemm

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
#include <algorithm>

using namespace AI::neural_network;

static constexpr float k_diff_threshold = 1e-4f;

// 生成随机输入张量
static Tensor make_input(const std::vector<size_t>& shape, unsigned seed = 42) {
    Tensor t(shape);
    std::mt19937 rng(seed);
    for (size_t i = 0; i < t.size(); ++i) {
        t.data()[i] = (static_cast<float>(rng() % 2000) / 1000.0f) - 1.0f;
    }
    return t;
}

class gpu_conv2d_gemm_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        compute::compute_context::instance().initialize(rhi::backend_type::opengl);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

// ============================================================================
// 辅助：运行 CPU→GPU 对拍并返回 max_diff（-1 表示 GPU 不可用）
// ============================================================================
static float run_cpu_gpu_compare(operators::Conv2dOperator& op, const Tensor& input) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) return -1.0f;

    // CPU forward
    auto cpu_r = op.forward(input);
    if (!cpu_r.ok()) return -1.0f;
    auto& cpu = cpu_r.value();

    // GPU forward
    op.set_compute_device(compute::compute_device::RHI);
    gpu::ComputeInput ci = gpu::ComputeInput::from_cpu(input, LayoutKind::image);
    auto gpu_r = op.forward_device(ci);
    if (!gpu_r.ok()) return -1.0f;

    auto gt = gpu_r.value().gpu.share_buffer();
    if (!ctx.download_from_gpu(gt)) return -1.0f;
    auto& gpu_out = gt.host_data();

    if (gpu_out.size() != cpu.size()) return -1.0f;

    float max_diff = 0.0f;
    for (size_t i = 0; i < cpu.size(); ++i) {
        max_diff = std::max(max_diff, std::fabs(gpu_out[i] - cpu.data()[i]));
    }
    return max_diff;
}

// ============================================================================
// Test 1: 小输入（低于 GEMM 阈值）—— 验证朴素 GPU 路径正确
//
// IC=1, K=3, H=4, W=4, OC=2
// compute_volume = IC*K*K*OH*OW = 1*3*3*4*4 = 144 < 1024 → 朴素路径
// ============================================================================
DEBUG_TEST_F(gpu_conv2d_gemm_fixture, small_input_naive_path) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::Conv2dOperator op(1, 2, 3, 1, 1);  // IC=1, OC=2, K=3, S=1, P=1
    std::mt19937 rng(42);
    op.init_params(rng);

    // OH = (4 + 2*1 - 3) / 1 + 1 = 4,  compute_volume = 1*9*4*4 = 144 < 1024
    auto in = make_input({1, 1, 4, 4});  // [B=1, C=1, H=4, W=4]

    float max_diff = run_cpu_gpu_compare(op, in);
    std::cout << "[Small input (naive path)] max_diff=" << max_diff << std::endl;
    DEBUG_EXPECT_TRUE(max_diff >= 0.0f);  // GPU 可用
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
}

// ============================================================================
// Test 2: 大输入（高于 GEMM 阈值）—— 验证 GEMM GPU 路径与 CPU 一致
//
// IC=3, K=3, H=32, W=32, OC=8
// compute_volume = 3*3*3*32*32 = 27648 > 1024 → GEMM 路径
// ============================================================================
DEBUG_TEST_F(gpu_conv2d_gemm_fixture, large_input_gemm_path) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::Conv2dOperator op(3, 8, 3, 1, 1);  // IC=3, OC=8, K=3, S=1, P=1
    std::mt19937 rng(123);
    op.init_params(rng);

    // OH = (32 + 2*1 - 3) / 1 + 1 = 32,  compute_volume = 3*9*32*32 = 27648 > 1024
    auto in = make_input({1, 3, 32, 32});  // [B=1, C=3, H=32, W=32]

    float max_diff = run_cpu_gpu_compare(op, in);
    std::cout << "[Large input (GEMM path)] max_diff=" << max_diff << std::endl;
    DEBUG_EXPECT_TRUE(max_diff >= 0.0f);
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
}

// ============================================================================
// Test 3: 多 batch（B=2）大输入 —— 验证 GEMM 路径批量正确
// ============================================================================
DEBUG_TEST_F(gpu_conv2d_gemm_fixture, batch2_gemm_path) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::Conv2dOperator op(3, 8, 3, 1, 1);  // IC=3, OC=8, K=3, S=1, P=1
    std::mt19937 rng(256);
    op.init_params(rng);

    // B=2, compute_volume per sample = 3*9*32*32 = 27648 > 1024
    auto in = make_input({2, 3, 32, 32});

    float max_diff = run_cpu_gpu_compare(op, in);
    std::cout << "[Batch=2 (GEMM path)] max_diff=" << max_diff << std::endl;
    DEBUG_EXPECT_TRUE(max_diff >= 0.0f);
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
}

// ============================================================================
// Test 4: 多 batch（B=4）大输入 —— 验证 GEMM 路径批量正确
// ============================================================================
DEBUG_TEST_F(gpu_conv2d_gemm_fixture, batch4_gemm_path) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::Conv2dOperator op(3, 8, 3, 1, 1);  // IC=3, OC=8, K=3, S=1, P=1
    std::mt19937 rng(512);
    op.init_params(rng);

    // B=4
    auto in = make_input({4, 3, 32, 32});

    float max_diff = run_cpu_gpu_compare(op, in);
    std::cout << "[Batch=4 (GEMM path)] max_diff=" << max_diff << std::endl;
    DEBUG_EXPECT_TRUE(max_diff >= 0.0f);
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
}

// ============================================================================
// Test 5: 边界——恰好在阈值附近的小输入（1x1 kernel，通道数低）
//
// IC=2, K=1, H=4, W=4, OC=2
// compute_volume = 2*1*1*4*4 = 32 < 1024 → 朴素路径
// ============================================================================
DEBUG_TEST_F(gpu_conv2d_gemm_fixture, small_1x1_naive_path) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::Conv2dOperator op(2, 2, 1, 1, 0);  // IC=2, OC=2, K=1, S=1, P=0
    std::mt19937 rng(77);
    op.init_params(rng);

    auto in = make_input({1, 2, 4, 4});

    float max_diff = run_cpu_gpu_compare(op, in);
    std::cout << "[Small 1x1 (naive path)] max_diff=" << max_diff << std::endl;
    DEBUG_EXPECT_TRUE(max_diff >= 0.0f);
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
}

// ============================================================================
// Test 6: 中等输入——刚好低于阈值，确保阈值边界行为正确
//
// IC=1, K=3, H=6, W=6, OC=1
// compute_volume = 1*3*3*6*6 = 324 < 1024 → 朴素路径
// ============================================================================
DEBUG_TEST_F(gpu_conv2d_gemm_fixture, medium_input_below_threshold) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::Conv2dOperator op(1, 1, 3, 1, 1);  // IC=1, OC=1, K=3, S=1, P=1
    std::mt19937 rng(88);
    op.init_params(rng);

    // OH = OW = 6, compute_volume = 1*9*6*6 = 324 < 1024
    auto in = make_input({1, 1, 6, 6});

    float max_diff = run_cpu_gpu_compare(op, in);
    std::cout << "[Medium below threshold] max_diff=" << max_diff << std::endl;
    DEBUG_EXPECT_TRUE(max_diff >= 0.0f);
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
}

// ============================================================================
// Test 7: YOLOv8 首层大图复现（B=16, 640x640, S=2）—— 大图切分保护回归
//
// 模拟 train_yolov8 batch=16 训练首层：IC=3, OC=16, K=3, S=2, P=1
// col 全量大小 = R*S_total = 27*16*320*320 ≈ 1.7GB（修复前全量分配必炸）
// 切分后 col 单块 = R*tile_max ≈ 27*(16M/27) ≈ 64MB，循环复用
// 验证：GPU 前向成功 + 与 B=1 CPU 前向抽样对拍一致
// ============================================================================
DEBUG_TEST_F(gpu_conv2d_gemm_fixture, yolo_first_layer_batch16_tile) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::Conv2dOperator op(3, 16, 3, 2, 1);  // IC=3, OC=16, K=3, S=2, P=1
    std::mt19937 rng(1024);
    op.init_params(rng);

    // GPU 大图前向：B=16, 640x640 → out [16,16,320,320] ≈ 419MB
    auto in = make_input({16, 3, 640, 640}, 2048);
    gpu::ComputeInput ci = gpu::ComputeInput::from_cpu(in, LayoutKind::image);
    op.set_compute_device(compute::compute_device::RHI);
    auto gpu_r = op.forward_device(ci);
    DEBUG_EXPECT_TRUE(gpu_r.ok());
    if (!gpu_r.ok()) {
        std::cout << "[FAIL] GPU forward 失败: " << gpu_r.message() << std::endl;
        return;
    }

    auto gt = gpu_r.value().gpu.share_buffer();
    DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gt));
    auto& gpu_out = gt.host_data();

    // 抽样对拍：B=1 CPU 前向（同一算子同权重），与批输出第 0 张与最后一张对比
    op.set_compute_device(compute::compute_device::CPU);
    auto one = make_input({1, 3, 640, 640}, 2048);   // 与批内第 0 张同种子
    auto cpu_r = op.forward(one);
    DEBUG_EXPECT_TRUE(cpu_r.ok());
    if (!cpu_r.ok()) return;

    float max_diff = 0.0f;
    const size_t plane = 16 * 320 * 320;        // 单样本输出元素数
    for (size_t i = 0; i < cpu_r.value().size(); ++i) {
        max_diff = std::max(max_diff, std::fabs(gpu_out[i] - cpu_r.value().data()[i]));
    }
    // 最后一张（批内第 15 张）：从批输入中切出该样本构造 B=1 输入，保证数据一致
    const size_t in_plane = 3 * 640 * 640;
    Tensor one_last({1, 3, 640, 640});
    std::copy(in.data() + 15 * in_plane, in.data() + 16 * in_plane, one_last.data());
    auto cpu_last = op.forward(one_last);
    DEBUG_EXPECT_TRUE(cpu_last.ok());
    if (cpu_last.ok()) {
        for (size_t i = 0; i < cpu_last.value().size(); ++i) {
            max_diff = std::max(max_diff,
                std::fabs(gpu_out[15 * plane + i] - cpu_last.value().data()[i]));
        }
    }
    std::cout << "[Yolo first layer B=16 640x640] max_diff=" << max_diff << std::endl;
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
}

// ============================================================================
// 入口
// ============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
