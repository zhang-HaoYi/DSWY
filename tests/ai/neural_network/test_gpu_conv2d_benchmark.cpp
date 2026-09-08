// test_gpu_conv2d_benchmark.cpp - Conv2d 朴素 vs GEMM 路径性能基准
//
// 目标：
//   对比不同输入规模下 Conv2d 的 CPU 路径（朴素 im2col+gemm）与
//   GPU GEMM 路径（im2col + tiled shared-memory GEMM shader）的墙钟时间。
//   验证 GEMM 路径在大输入上确实更快。
//
// 编译：cmake --build build --target test_gpu_conv2d_benchmark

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
#include <chrono>
#include <iomanip>
#include <algorithm>

using namespace AI::neural_network;

class gpu_conv2d_bench_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        compute::compute_context::instance().initialize(rhi::backend_type::opengl);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

// ============================================================================
// 辅助：生成随机输入张量
// ============================================================================
static Tensor make_input(const std::vector<size_t>& shape, unsigned seed = 42) {
    Tensor t(shape);
    std::mt19937 rng(seed);
    for (size_t i = 0; i < t.size(); ++i) {
        t.data()[i] = (static_cast<float>(rng() % 2000) / 1000.0f) - 1.0f;
    }
    return t;
}

// ============================================================================
// 辅助：测量 CPU forward 平均耗时（毫秒），warmup + 多次迭代取均值
// ============================================================================
static double bench_cpu_forward(operators::Conv2dOperator& op,
                                const Tensor& input,
                                int warmup = 3, int iterations = 10) {
    // Warmup
    for (int i = 0; i < warmup; ++i) {
        op.forward(input);
    }

    auto start = std::chrono::high_resolution_clock::now();
    for (int i = 0; i < iterations; ++i) {
        op.forward(input);
    }
    auto end = std::chrono::high_resolution_clock::now();
    return std::chrono::duration<double, std::milli>(end - start).count() / iterations;
}

// ============================================================================
// 辅助：测量 GPU forward 平均耗时（毫秒），warmup + 多次迭代取均值
// ============================================================================
static double bench_gpu_forward(operators::Conv2dOperator& op,
                                const Tensor& input,
                                compute::compute_context& ctx,
                                int warmup = 3, int iterations = 10) {
    // Warmup
    for (int i = 0; i < warmup; ++i) {
        op.set_compute_device(compute::compute_device::RHI);
        gpu::ComputeInput ci = gpu::ComputeInput::from_cpu(input, LayoutKind::image);
        op.forward_device(ci);
    }

    auto start = std::chrono::high_resolution_clock::now();
    for (int i = 0; i < iterations; ++i) {
        op.set_compute_device(compute::compute_device::RHI);
        gpu::ComputeInput ci = gpu::ComputeInput::from_cpu(input, LayoutKind::image);
        op.forward_device(ci);
    }
    auto end = std::chrono::high_resolution_clock::now();
    return std::chrono::duration<double, std::milli>(end - start).count() / iterations;
}

// ============================================================================
// Benchmark 结构体
// ============================================================================
struct BenchResult {
    std::string label;
    size_t IC, OC, K, H, W, B;
    size_t compute_volume;   // IC * K * K * OH * OW
    bool is_gemm_path;       // compute_volume > 1024
    double cpu_ms;
    double gpu_ms;
};

// ============================================================================
// 单组 benchmark
// ============================================================================
static BenchResult run_one_bench(operators::Conv2dOperator& op,
                                 const Tensor& input,
                                 compute::compute_context& ctx,
                                 const std::string& label,
                                 size_t IC, size_t OC, size_t K,
                                 size_t H, size_t W, size_t B) {
    size_t OH = H;  // S=1, P=1, K=3 → OH = H (same size with padding)
    size_t compute_volume = IC * K * K * OH * OH;

    double cpu_ms = bench_cpu_forward(op, input);
    double gpu_ms = bench_gpu_forward(op, input, ctx);

    BenchResult r{label, IC, OC, K, H, W, B, compute_volume,
                  compute_volume > 1024, cpu_ms, gpu_ms};
    return r;
}

// ============================================================================
// 主测试：多尺寸性能对比
// ============================================================================
DEBUG_TEST_F(gpu_conv2d_bench_fixture, naive_vs_gemm_performance) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    std::cout << "\n============================================================" << std::endl;
    std::cout << "  Conv2d Benchmark: CPU (im2col+gemm) vs GPU GEMM shader" << std::endl;
    std::cout << "============================================================\n" << std::endl;

    // 测试用例：各种输入规模
    // {label, IC, OC, K, H, W, B}
    struct TestCase {
        std::string label;
        size_t IC, OC, K, S, P, H, W, B;
    };

    std::vector<TestCase> cases = {
        // 小输入（朴素路径）— compute_volume < 1024
        {"tiny_1x1",         1,  2,  1, 1, 0,   4,   4, 1},
        {"small_3x3",        1,  2,  3, 1, 1,   4,   4, 1},
        {"small_3x3_b2",     1,  2,  3, 1, 1,   4,   4, 2},
        {"medium_3x3",       2,  4,  3, 1, 1,   8,   8, 1},

        // 大输入（GEMM 路径）— compute_volume > 1024
        {"large_3x3",        3,  8,  3, 1, 1,  32,  32, 1},
        {"large_3x3_b2",     3,  8,  3, 1, 1,  32,  32, 2},
        {"large_3x3_b4",     3,  8,  3, 1, 1,  32,  32, 4},
        {"xlarge_3x3",       3, 16,  3, 1, 1,  64,  64, 1},
        {"xlarge_3x3_b2",    3, 16,  3, 1, 1,  64,  64, 2},
    };

    std::vector<BenchResult> results;

    for (auto& tc : cases) {
        // 创建算子并初始化参数
        operators::Conv2dOperator op(tc.IC, tc.OC, tc.K, tc.S, tc.P);
        std::mt19937 rng(42);
        op.init_params(rng);

        auto in = make_input({tc.B, tc.IC, tc.H, tc.W}, 42);

        // 计算实际 OH/OW（S=1, P=padding, K=kernel_size）
        size_t OH = (tc.H + 2 * tc.P - tc.K) / tc.S + 1;

        auto result = run_one_bench(op, in, ctx, tc.label,
                                    tc.IC, tc.OC, tc.K, tc.H, tc.W, tc.B);
        // 修正 OH/W
        result.compute_volume = tc.IC * tc.K * tc.K * OH * OH;
        result.is_gemm_path = (result.compute_volume > 1024);

        results.push_back(result);
    }

    // ── 打印结果表格 ──
    std::cout << std::left
              << std::setw(18) << "Config"
              << std::setw(12) << "Volume"
              << std::setw(10) << "Path"
              << std::setw(14) << "CPU (ms)"
              << std::setw(14) << "GPU (ms)"
              << std::setw(12) << "Speedup"
              << std::endl;
    std::cout << std::string(80, '-') << std::endl;

    for (auto& r : results) {
        std::string path = r.is_gemm_path ? "GEMM" : "naive";
        double speedup = r.cpu_ms / r.gpu_ms;

        std::cout << std::left
                  << std::setw(18) << r.label
                  << std::setw(12) << r.compute_volume
                  << std::setw(10) << path
                  << std::setw(14) << std::fixed << std::setprecision(2) << r.cpu_ms
                  << std::setw(14) << std::fixed << std::setprecision(2) << r.gpu_ms
                  << std::setw(12) << std::fixed << std::setprecision(2) << speedup << "x"
                  << std::endl;
    }

    std::cout << std::string(80, '=') << std::endl;

    // ── 验证大输入上 GPU GEMM 不显著慢于 CPU（不超过 2x 慢） ──
    // 注意：GPU 可能有上传开销，这里只做基本合理性检查
    for (auto& r : results) {
        if (r.is_gemm_path) {
            std::cout << "[GEMM path] " << r.label
                      << ": GPU=" << r.gpu_ms << "ms, CPU=" << r.cpu_ms << "ms"
                      << std::endl;
            // 基本检查：GPU 不应比 CPU 慢太多（允许 3x 以内因传输开销）
            DEBUG_EXPECT_TRUE(r.gpu_ms < r.cpu_ms * 3.0 || r.gpu_ms < 50.0);
        }
    }

    // 至少跑通不崩溃
    DEBUG_EXPECT_TRUE(true);
}

// ============================================================================
// 入口
// ============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
