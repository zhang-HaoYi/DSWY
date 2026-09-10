// test_gpu_concat_layout.cpp - Concat + LayoutAdaptor GPU/CPU 数值对拍测试
//
// 验证：
// - Concat GPU 前向输出与 CPU 前向输出一致
// - LayoutAdaptor image→seq / seq→image GPU 输出与 CPU 一致
// - GPU 不可用时静默回退 CPU，结果仍正确
//
// 编译：
//   cmake --build build --target test_gpu_concat_layout

#include "rhi/force_register_all.h"
#include "debug/test.hpp"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/operators/layout_adaptor_operator.h"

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
        t.data()[i] = static_cast<float>(rng() % 1000) / 100.0f;
    }
    return t;
}

// 计算最大绝对差（支持 aligned_allocator）
template<typename Alloc>
static float max_abs_diff(const Tensor& a, const std::vector<float, Alloc>& b) {
    float max_d = 0.0f;
    size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i) {
        float d = std::fabs(a.data()[i] - b[i]);
        if (d > max_d) max_d = d;
    }
    return max_d;
}

// ==============================================================================
// 测试夹具
// ==============================================================================
class gpu_concat_layout_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        compute::compute_context::instance().initialize(rhi::backend_type::opengl);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

// ==============================================================================
// Concat GPU 对拍：2 个输入沿 dim=1 拼接
// ==============================================================================
DEBUG_TEST_F(gpu_concat_layout_fixture, concat_2inputs_dim1_gpu_vs_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::ConcatOperator op(1);

    auto in0 = make_input({1, 3, 4, 4}, 10);
    auto in1 = make_input({1, 5, 4, 4}, 20);

    // CPU 前向
    auto cpu_r = op.forward_multi({in0, in1});
    DEBUG_EXPECT_TRUE(cpu_r.ok());

    // GPU 前向：全部输入放 GPU，触发 GPU 路径
    gpu::ComputeInput ci0 = gpu::ComputeInput::from_cpu(in0, LayoutKind::image);
    gpu::ComputeInput ci1 = gpu::ComputeInput::from_cpu(in1, LayoutKind::image);
    auto gpu_r = op.forward_multi_device({ci0, ci1});
    DEBUG_EXPECT_TRUE(gpu_r.ok());

    // 下载结果对比
    if (gpu_r.value().has_gpu()) {
        auto gt = gpu_r.value().gpu.share_buffer();
        DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gt));
        float max_diff = max_abs_diff(cpu_r.value(), gt.host_data());
        std::cout << "concat_2inputs_dim1: max_diff=" << max_diff << std::endl;
        DEBUG_EXPECT_LT(max_diff, k_diff_threshold);
    } else {
        // GPU 不可用时应走 CPU 回退
        float max_diff = max_abs_diff(cpu_r.value(), gpu_r.value().cpu.values());
        std::cout << "concat_2inputs_dim1 (CPU fallback): max_diff=" << max_diff << std::endl;
        DEBUG_EXPECT_LT(max_diff, k_diff_threshold);
    }
}

// ==============================================================================
// Concat GPU 对拍：3 个输入沿 dim=1 拼接
// ==============================================================================
DEBUG_TEST_F(gpu_concat_layout_fixture, concat_3inputs_dim1_gpu_vs_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::ConcatOperator op(1);

    auto in0 = make_input({1, 2, 3, 3}, 10);
    auto in1 = make_input({1, 4, 3, 3}, 20);
    auto in2 = make_input({1, 3, 3, 3}, 30);

    auto cpu_r = op.forward_multi({in0, in1, in2});
    DEBUG_EXPECT_TRUE(cpu_r.ok());

    auto gpu_r = op.forward_multi_device({
        gpu::ComputeInput::from_cpu(in0, LayoutKind::image),
        gpu::ComputeInput::from_cpu(in1, LayoutKind::image),
        gpu::ComputeInput::from_cpu(in2, LayoutKind::image)
    });
    DEBUG_EXPECT_TRUE(gpu_r.ok());

    if (gpu_r.value().has_gpu()) {
        auto gt = gpu_r.value().gpu.share_buffer();
        DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gt));
        float max_diff = max_abs_diff(cpu_r.value(), gt.host_data());
        std::cout << "concat_3inputs_dim1: max_diff=" << max_diff << std::endl;
        DEBUG_EXPECT_LT(max_diff, k_diff_threshold);
    }
}

// ==============================================================================
// LayoutAdaptor image→seq GPU 对拍
// ==============================================================================
DEBUG_TEST_F(gpu_concat_layout_fixture, layout_image_to_seq_gpu_vs_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::LayoutAdaptorOperator op(operators::LayoutAdaptorKind::IMAGE_TO_SEQ);

    // 输入: [1, 3, 2, 2] → 输出 [1, 4, 3]（T=H*W=4, C=3）
    auto in = make_input({1, 3, 2, 2}, 42);

    auto cpu_r = op.forward(in);
    DEBUG_EXPECT_TRUE(cpu_r.ok());

    gpu::ComputeInput ci = gpu::ComputeInput::from_cpu(in, LayoutKind::image);
    auto gpu_r = op.forward_device(ci);
    DEBUG_EXPECT_TRUE(gpu_r.ok());

    if (gpu_r.value().has_gpu()) {
        auto gt = gpu_r.value().gpu.share_buffer();
        DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gt));
        float max_diff = max_abs_diff(cpu_r.value(), gt.host_data());
        std::cout << "layout_image_to_seq: max_diff=" << max_diff << std::endl;
        DEBUG_EXPECT_LT(max_diff, k_diff_threshold);
    }
}

// ==============================================================================
// LayoutAdaptor seq→image GPU 对拍
// ==============================================================================
DEBUG_TEST_F(gpu_concat_layout_fixture, layout_seq_to_image_gpu_vs_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::LayoutAdaptorOperator op(operators::LayoutAdaptorKind::SEQ_TO_IMAGE);
    op.set_spatial(2, 2);

    auto in = make_input({1, 4, 3}, 42);

    auto cpu_r = op.forward(in);
    DEBUG_EXPECT_TRUE(cpu_r.ok());

    gpu::ComputeInput ci = gpu::ComputeInput::from_cpu(in, LayoutKind::sequence);
    auto gpu_r = op.forward_device(ci);
    DEBUG_EXPECT_TRUE(gpu_r.ok());

    if (gpu_r.value().has_gpu()) {
        auto gt = gpu_r.value().gpu.share_buffer();
        DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gt));
        float max_diff = max_abs_diff(cpu_r.value(), gt.host_data());
        std::cout << "layout_seq_to_image: max_diff=" << max_diff << std::endl;
        DEBUG_EXPECT_LT(max_diff, k_diff_threshold);
    }
}

// ==============================================================================
// LayoutAdaptor 往返对拍：image→seq→image 应还原
// ==============================================================================
DEBUG_TEST_F(gpu_concat_layout_fixture, layout_roundtrip_gpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    auto in = make_input({1, 3, 2, 2}, 99);

    // CPU 往返
    operators::LayoutAdaptorOperator op1(operators::LayoutAdaptorKind::IMAGE_TO_SEQ);
    auto seq_cpu = op1.forward(in);
    DEBUG_EXPECT_TRUE(seq_cpu.ok());

    operators::LayoutAdaptorOperator op2(operators::LayoutAdaptorKind::SEQ_TO_IMAGE);
    op2.set_spatial(2, 2);
    auto img_cpu = op2.forward(seq_cpu.value());
    DEBUG_EXPECT_TRUE(img_cpu.ok());

    // GPU 往返：先上传输入到 GPU
    gpu::GpuTensor gpu_in;
    ctx.allocate_gpu_tensor(gpu_in, in.size(), LayoutKind::image);
    gpu_in.set_host(in.values(), LayoutKind::image);
    gpu_in.set_shape({1, 3, 2, 2});  // [B,C,H,W]
    ctx.upload_to_gpu(gpu_in);

    auto seq_gpu = op1.forward_device(gpu::ComputeInput::from_gpu(gpu_in, LayoutKind::image));
    if (!seq_gpu.ok()) {
        std::cerr << "image_to_seq forward_device 失败: " << seq_gpu.message() << std::endl;
    }
    DEBUG_EXPECT_TRUE(seq_gpu.ok());

    auto img_gpu = op2.forward_device(
        gpu::ComputeInput::from_gpu(seq_gpu.value().gpu, LayoutKind::sequence));
    if (!img_gpu.ok()) {
        std::cerr << "seq_to_image forward_device 失败: " << img_gpu.message() << std::endl;
    }
    DEBUG_EXPECT_TRUE(img_gpu.ok());

    if (img_gpu.value().has_gpu()) {
        auto gt = img_gpu.value().gpu.share_buffer();
        DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gt));
        float max_diff = max_abs_diff(img_cpu.value(), gt.host_data());
        std::cout << "layout_roundtrip: max_diff=" << max_diff << std::endl;
        DEBUG_EXPECT_LT(max_diff, k_diff_threshold);
    }
}

// ==============================================================================
// main 入口
// ==============================================================================
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
