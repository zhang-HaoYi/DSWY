// test_gpu_dense.cpp - 全连接算子 GPU/CPU 数值对拍测试
//
// 验证：
// - Dense(GPU) forward 输出与 CPU forward 一致（max_diff < 阈值）
// - GPU 不可用 / 设备=CPU 时静默回退 CPU
//
// 编译：cmake --build build --target test_gpu_dense

#include "rhi/force_register_all.h"
#include "debug/test.hpp"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/operators/dense_operator.h"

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

class gpu_dense_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        compute::compute_context::instance().initialize(rhi::backend_type::opengl);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

// ==============================================================================
// Dense forward GPU 对拍
// ==============================================================================
DEBUG_TEST_F(gpu_dense_fixture, dense_forward_gpu_vs_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::DenseOperator op(8, 4);  // in=8, out=4
    std::mt19937 rng(123);
    op.init_params(rng);

    auto in = make_input({2, 8});  // batch=2, in=8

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
    std::cout << "[Dense Forward] max_diff=" << max_diff << std::endl;
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
}

// ==============================================================================
// Dense CPU 设备回退
// ==============================================================================
DEBUG_TEST_F(gpu_dense_fixture, dense_cpu_fallback) {
    operators::DenseOperator op(8, 4);
    std::mt19937 rng(123);
    op.init_params(rng);
    op.set_compute_device(compute::compute_device::CPU);

    auto in = make_input({2, 8});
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
