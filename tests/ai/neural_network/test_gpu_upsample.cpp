// test_gpu_upsample.cpp - 上采样算子 GPU/CPU 数值对拍测试
//
// 验证（N1：upsample GPU 核 / 消 neck 拆批）：
// - nearest 前向 GPU vs CPU max_diff < 阈值（4D 与 3D）
// - nearest 反向（run_gpu_backward 通道）GPU vs CPU max_diff < 阈值
// - backward_gpu_tensor（dX 不出 GPU）与 CPU 参考一致
// - CPU 设备回退：device=CPU 时走纯 CPU，结果正确
// - 非 nearest（bilinear）：GPU 核拒绝 → 回退/失败响亮（不静默错值）
// - 多轮 from_gpu 输入：形状供源不依赖上一轮缓存
//
// 编译：cmake --build build --config Release --target test_gpu_upsample

#include "rhi/force_register_all.h"
#include "debug/test.hpp"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/compute/gpu_path_telemetry.h"
#include "AI/neural_network/operators/upsample_operator.h"
#include "AI/neural_network/gpu/gpu_operator.h"

#include <iostream>
#include <vector>
#include <random>
#include <cmath>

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

// 计算 max_diff + 非有限计数
static void compare_tensors(const Tensor& a, const Tensor& b,
                            float& max_diff, int& nonfinite) {
    max_diff = 0.0f;
    nonfinite = 0;
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i) {
        const float va = a.data()[i];
        const float vb = b.data()[i];
        if (!std::isfinite(va) || !std::isfinite(vb)) { ++nonfinite; continue; }
        max_diff = std::max(max_diff, std::fabs(va - vb));
    }
}

// ==============================================================================
// 测试夹具
// ==============================================================================
class gpu_upsample_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        compute::compute_context::instance().initialize(rhi::backend_type::opengl);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

// DX12 夹具（HLSL 核真机覆盖）
class gpu_upsample_dx12_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        compute::compute_context::instance().initialize(rhi::backend_type::directx12);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

// ==============================================================================
// 前向对拍辅助
// ==============================================================================
static void run_forward_compare(const char* tag,
                                int scale,
                                const std::vector<size_t>& shape,
                                unsigned seed = 42) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[" << tag << "] [跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    auto in = make_input(shape, seed);

    // CPU 参考
    operators::UpsampleOperator op_cpu(scale, "nearest");
    auto cpu_r = op_cpu.forward(in);
    DEBUG_EXPECT_TRUE(cpu_r.ok());
    if (!cpu_r.ok()) return;

    // GPU 前向
    operators::UpsampleOperator op_gpu(scale, "nearest");
    op_gpu.set_compute_device(compute::compute_device::RHI);
    gpu::ComputeInput ci = gpu::ComputeInput::from_cpu(in, LayoutKind::image);
    auto gpu_r = op_gpu.forward_device(ci);
    DEBUG_EXPECT_TRUE(gpu_r.ok());
    DEBUG_EXPECT_TRUE(gpu_r.value().has_gpu());

    auto gt = gpu_r.value().gpu.share_buffer();
    DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gt));
    DEBUG_EXPECT_EQ(gt.host_data().size(), cpu_r.value().size());

    float max_diff = 0.0f;
    int nonfinite = 0;
    Tensor gpu_t(cpu_r.value().shape(),
                 std::vector<float>(gt.host_data().begin(), gt.host_data().end()));
    compare_tensors(cpu_r.value(), gpu_t, max_diff, nonfinite);
    std::cout << "[" << tag << "] max_diff=" << max_diff
              << " nonfinite=" << nonfinite
              << " out_size=" << cpu_r.value().size() << std::endl;
    DEBUG_EXPECT_TRUE(nonfinite == 0);
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
}

// ==============================================================================
// 反向对拍辅助（run_gpu_backward：CPU dy 进 / CPU dX 出）
// ==============================================================================
static void run_backward_compare(const char* tag,
                                 int scale,
                                 const std::vector<size_t>& shape,
                                 unsigned seed = 42, unsigned grad_seed = 99) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[" << tag << "] [跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    auto in = make_input(shape, seed);

    // CPU 参考
    operators::UpsampleOperator op_cpu(scale, "nearest");
    auto cpu_fwd = op_cpu.forward(in);
    DEBUG_EXPECT_TRUE(cpu_fwd.ok());
    auto grad_out = make_input(cpu_fwd.value().shape(), grad_seed);
    auto cpu_bwd = op_cpu.backward(grad_out);
    DEBUG_EXPECT_TRUE(cpu_bwd.ok());

    // GPU 路径：forward_device → run_gpu_backward
    operators::UpsampleOperator op_gpu(scale, "nearest");
    op_gpu.set_compute_device(compute::compute_device::RHI);
    gpu::ComputeInput ci = gpu::ComputeInput::from_cpu(in, LayoutKind::image);
    auto gpu_fwd = op_gpu.forward_device(ci);
    DEBUG_EXPECT_TRUE(gpu_fwd.ok());

    auto* gop = dynamic_cast<gpu::GpuOperator*>(&op_gpu);
    DEBUG_EXPECT_TRUE(gop != nullptr);
    auto gpu_bwd = gop->run_gpu_backward(grad_out);
    DEBUG_EXPECT_TRUE(gpu_bwd.ok());
    if (!gpu_bwd.ok()) return;

    float max_diff = 0.0f;
    int nonfinite = 0;
    compare_tensors(cpu_bwd.value(), gpu_bwd.value(), max_diff, nonfinite);
    std::cout << "[" << tag << "] max_diff=" << max_diff
              << " nonfinite=" << nonfinite << std::endl;
    DEBUG_EXPECT_TRUE(nonfinite == 0);
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
}

// ==============================================================================
// backward_gpu_tensor 对拍（dX 不出 GPU）
// ==============================================================================
static void run_backward_tensor_compare(const char* tag,
                                        int scale,
                                        const std::vector<size_t>& shape) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[" << tag << "] [跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    auto in = make_input(shape, 7);

    // CPU 参考
    operators::UpsampleOperator op_cpu(scale, "nearest");
    auto cpu_fwd = op_cpu.forward(in);
    DEBUG_EXPECT_TRUE(cpu_fwd.ok());
    auto grad_out = make_input(cpu_fwd.value().shape(), 55);
    auto cpu_bwd = op_cpu.backward(grad_out);
    DEBUG_EXPECT_TRUE(cpu_bwd.ok());

    // GPU：前向驻留 → 上传 dy → backward_gpu_tensor → 下载 dX
    operators::UpsampleOperator op_gpu(scale, "nearest");
    op_gpu.set_compute_device(compute::compute_device::RHI);
    gpu::ComputeInput ci = gpu::ComputeInput::from_cpu(in, LayoutKind::image);
    auto gpu_fwd = op_gpu.forward_device(ci);
    DEBUG_EXPECT_TRUE(gpu_fwd.ok());
    DEBUG_EXPECT_TRUE(gpu_fwd.value().has_gpu());

    gpu::GpuTensor gpu_dy;
    DEBUG_EXPECT_TRUE(ctx.allocate_gpu_tensor(gpu_dy, grad_out.size(), LayoutKind::image));
    gpu_dy.set_host(grad_out.values(), LayoutKind::image);
    gpu_dy.set_shape(grad_out.shape());
    DEBUG_EXPECT_TRUE(ctx.upload_to_gpu(gpu_dy));

    auto dx = op_gpu.backward_gpu_tensor(gpu_dy);
    DEBUG_EXPECT_TRUE(dx.ok());
    if (!dx.ok()) {
        std::cout << "[" << tag << "] backward_gpu_tensor 失败: "
                  << dx.message() << std::endl;
        return;
    }

    auto dl = dx.value().share_buffer();
    DEBUG_EXPECT_TRUE(ctx.download_from_gpu(dl));
    Tensor got(cpu_bwd.value().shape(),
               std::vector<float>(dl.host_data().begin(), dl.host_data().end()));

    float max_diff = 0.0f;
    int nonfinite = 0;
    compare_tensors(cpu_bwd.value(), got, max_diff, nonfinite);
    std::cout << "[" << tag << "] max_diff=" << max_diff
              << " nonfinite=" << nonfinite << std::endl;
    DEBUG_EXPECT_TRUE(nonfinite == 0);
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
    // 非全零（防「返回全零也绿」）
    float max_abs = 0.0f;
    for (size_t i = 0; i < got.size(); ++i) max_abs = std::max(max_abs, std::fabs(got.data()[i]));
    DEBUG_EXPECT_TRUE(max_abs > 0.0f);
}

// ==============================================================================
// GL 夹具用例
// ==============================================================================
DEBUG_TEST_F(gpu_upsample_fixture, forward_4d_scale2_gpu_vs_cpu) {
    run_forward_compare("GL forward 4D sf=2", 2, {2, 4, 6, 6});
}

DEBUG_TEST_F(gpu_upsample_fixture, forward_3d_scale2_gpu_vs_cpu) {
    run_forward_compare("GL forward 3D sf=2", 2, {4, 5, 5});
}

DEBUG_TEST_F(gpu_upsample_fixture, forward_4d_scale3_gpu_vs_cpu) {
    run_forward_compare("GL forward 4D sf=3", 3, {1, 3, 4, 4});
}

DEBUG_TEST_F(gpu_upsample_fixture, forward_from_gpu_second_round) {
    // 多轮：第 2 轮用 from_gpu 输入（形状供源不依赖上一轮 CPU 缓存）
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    auto in1 = make_input({1, 2, 4, 4}, 11);
    operators::UpsampleOperator op(2, "nearest");
    op.set_compute_device(compute::compute_device::RHI);
    auto r1 = op.forward_device(gpu::ComputeInput::from_cpu(in1, LayoutKind::image));
    DEBUG_EXPECT_TRUE(r1.ok());
    DEBUG_EXPECT_TRUE(r1.value().has_gpu());

    auto in2 = make_input({1, 2, 4, 4}, 99);
    operators::UpsampleOperator op2(2, "nearest");
    op2.set_compute_device(compute::compute_device::RHI);
    auto r2 = op2.forward_device(gpu::ComputeInput::from_cpu(in2, LayoutKind::image));
    DEBUG_EXPECT_TRUE(r2.ok());

    // CPU 参考（独立实例、同 seed）
    operators::UpsampleOperator op_cpu(2, "nearest");
    auto cpu = op_cpu.forward(in2);
    DEBUG_EXPECT_TRUE(cpu.ok());

    auto gt = r2.value().gpu.share_buffer();
    DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gt));
    float max_diff = 0.0f;
    int nonfinite = 0;
    Tensor gpu_t(cpu.value().shape(),
                 std::vector<float>(gt.host_data().begin(), gt.host_data().end()));
    compare_tensors(cpu.value(), gpu_t, max_diff, nonfinite);
    std::cout << "[GL forward 2nd round] max_diff=" << max_diff << std::endl;
    DEBUG_EXPECT_TRUE(nonfinite == 0);
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);

    // 断言两轮结果不同（防静默复用第 1 轮）
    auto gt1 = r1.value().gpu.share_buffer();
    DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gt1));
    float round_diff = 0.0f;
    for (size_t i = 0; i < gt1.host_data().size() && i < gt.host_data().size(); ++i) {
        round_diff = std::max(round_diff, std::fabs(gt1.host_data()[i] - gt.host_data()[i]));
    }
    std::cout << "[GL forward 2nd round] round_diff=" << round_diff << std::endl;
    DEBUG_EXPECT_TRUE(round_diff > 1e-3f);
}

DEBUG_TEST_F(gpu_upsample_fixture, backward_4d_scale2_gpu_vs_cpu) {
    run_backward_compare("GL backward 4D sf=2", 2, {2, 4, 5, 5});
}

DEBUG_TEST_F(gpu_upsample_fixture, backward_3d_scale2_gpu_vs_cpu) {
    run_backward_compare("GL backward 3D sf=2", 2, {3, 4, 4});
}

DEBUG_TEST_F(gpu_upsample_fixture, backward_tensor_4d_scale2) {
    run_backward_tensor_compare("GL backward_gpu_tensor 4D sf=2", 2, {1, 3, 5, 5});
}

DEBUG_TEST_F(gpu_upsample_fixture, backward_tensor_scale3) {
    run_backward_tensor_compare("GL backward_gpu_tensor sf=3", 3, {2, 2, 3, 3});
}

// CPU 设备回退：device=CPU 时 forward_device 走纯 CPU（C1）
DEBUG_TEST_F(gpu_upsample_fixture, cpu_device_fallback_correct) {
    operators::UpsampleOperator op(2, "nearest");
    op.set_compute_device(compute::compute_device::CPU);
    auto in = make_input({1, 2, 4, 4});

    gpu::ComputeInput ci = gpu::ComputeInput::from_cpu(in, LayoutKind::image);
    auto res = op.forward_device(ci);
    DEBUG_EXPECT_TRUE(res.ok());
    DEBUG_EXPECT_TRUE(res.value().has_cpu());
    DEBUG_EXPECT_FALSE(res.value().has_gpu());

    auto expected_r = op.forward(in);
    DEBUG_EXPECT_TRUE(expected_r.ok());
    float max_diff = 0.0f;
    int nonfinite = 0;
    compare_tensors(expected_r.value(), res.value().cpu, max_diff, nonfinite);
    DEBUG_EXPECT_TRUE(nonfinite == 0);
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
}

// 非 nearest：gpu_kernel_supported=false → run_gpu_forward 入口失败 →
// forward_device 回退 CPU；CPU 同样响亮拒绝 bilinear（语义一致，不静默错值）
DEBUG_TEST_F(gpu_upsample_fixture, bilinear_rejected_loudly) {
    diagnostics::reset_gpu_telemetry();
    operators::UpsampleOperator op(2, "bilinear");
    op.set_compute_device(compute::compute_device::RHI);
    auto in = make_input({1, 2, 4, 4});
    gpu::ComputeInput ci = gpu::ComputeInput::from_cpu(in, LayoutKind::image);
    auto res = op.forward_device(ci);
    // 回退到 CPU 后 forward 也拒绝 bilinear ⇒ 整体 failure（响亮）
    DEBUG_EXPECT_FALSE(res.ok());
    const uint64_t fb = diagnostics::gpu_fallback_count(
        "upsample", "forward_device 回退 → CPU 前向");
    std::cout << "[bilinear] fallback_count=" << fb
              << " ok=" << res.ok() << " msg=" << res.message() << std::endl;
    // 若回退入口被走到则记账；最终必须失败（非静默成功）
    DEBUG_EXPECT_TRUE(!res.ok());
}

// 支持声明：supports_gpu 必须为 true（DAG 分流门）
DEBUG_TEST_F(gpu_upsample_fixture, supports_gpu_true) {
    operators::UpsampleOperator op(2, "nearest");
    DEBUG_EXPECT_TRUE(op.supports_gpu());
    auto* gop = dynamic_cast<gpu::GpuOperator*>(&op);
    DEBUG_EXPECT_TRUE(gop != nullptr);
}

// ==============================================================================
// DX12 夹具用例（HLSL 核）
// ==============================================================================
DEBUG_TEST_F(gpu_upsample_dx12_fixture, dx12_forward_4d_scale2) {
    run_forward_compare("DX12 forward 4D sf=2", 2, {2, 4, 6, 6});
}

DEBUG_TEST_F(gpu_upsample_dx12_fixture, dx12_backward_4d_scale2) {
    run_backward_compare("DX12 backward 4D sf=2", 2, {2, 4, 5, 5});
}

DEBUG_TEST_F(gpu_upsample_dx12_fixture, dx12_backward_tensor) {
    run_backward_tensor_compare("DX12 backward_gpu_tensor", 2, {1, 3, 5, 5});
}

// ==============================================================================
// 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
