// test_gpu_channel_slice.cpp - 通道区间拷贝算子 GPU/CPU 数值对拍测试
//
// 验证：
// - ChannelSlice(GPU) 与 CPU 切片结果一致（含 batch>1、偏移非零）
// - GPU 不可用 / 设备=CPU 时静默回退 CPU
//
// 编译：cmake --build build --config Release --target test_gpu_channel_slice

#include "rhi/force_register_all.h"
#include "debug/test.hpp"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/operators/channel_slice_operator.h"
#include "AI/neural_network/gpu/gpu_operator.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/operator_registry.h"

#include <iostream>
#include <vector>
#include <random>
#include <cmath>

using namespace AI::neural_network;

static constexpr float k_diff_threshold = 1e-6f;

class gpu_channel_slice_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        compute::compute_context::instance().initialize(rhi::backend_type::opengl);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

// 构造 [B, C, H, W] 序列化填充（值 = 线性索引，便于校验拷贝位置正确）
static Tensor make_seq(const std::vector<size_t>& shape) {
    Tensor t(shape);
    for (size_t i = 0; i < t.size(); ++i) t.data()[i] = static_cast<float>(i);
    return t;
}

DEBUG_TEST_F(gpu_channel_slice_fixture, slice_gpu_vs_cpu_with_offset) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    // src [2, 6, 2, 2] → 取 [src_off=2, count=3) 写入 dst [2, 4, 2, 2] 的 [dst_off=1, ...)
    operators::ChannelSliceOperator op;
    op.set_slice(2, 1, 3);

    auto in = make_seq({2, 6, 2, 2});

    auto cpu_r = op.forward(in);
    DEBUG_EXPECT_TRUE(cpu_r.ok());

    op.set_compute_device(compute::compute_device::RHI);
    auto gpu_r = op.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    DEBUG_EXPECT_TRUE(gpu_r.ok());
    DEBUG_EXPECT_TRUE(gpu_r.value().has_gpu());

    auto gt = gpu_r.value().gpu.share_buffer();
    DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gt));
    auto& gpu_out = gt.host_data();

    DEBUG_EXPECT_EQ(gpu_out.size(), cpu_r.value().size());
    float max_diff = 0.0f;
    for (size_t i = 0; i < cpu_r.value().size(); ++i) {
        max_diff = std::max(max_diff, std::fabs(gpu_out[i] - cpu_r.value().data()[i]));
    }
    std::cout << "[ChannelSlice offset] max_diff=" << max_diff << std::endl;
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);

    // 位置级锚定：CPU/GPU 对拍只能证明二者一致，若两边索引映射同时错则仍会通过；
    // 故按手算索引钉住语义（src [2,6,2,2]，src_off=2, count=3, dst_off=1 → dst [2,4,2,2]）：
    //   dst[b, 1+c, s] = src[b, 2+c, s]（c ∈ [0,3)），dst[b, 0, s] 未写入保持 0
    DEBUG_EXPECT_FLOAT_EQ(gpu_out[0], 0.0f, k_diff_threshold);    // dst[b0,c0,s0] 未写入
    DEBUG_EXPECT_FLOAT_EQ(gpu_out[4], 8.0f, k_diff_threshold);    // dst[b0,c1,s0] ← src[b0,c2,s0]
    DEBUG_EXPECT_FLOAT_EQ(gpu_out[15], 19.0f, k_diff_threshold);  // dst[b0,c3,s3] ← src[b0,c4,s3]
    DEBUG_EXPECT_FLOAT_EQ(gpu_out[16], 0.0f, k_diff_threshold);   // dst[b1,c0,s0] 未写入
    DEBUG_EXPECT_FLOAT_EQ(gpu_out[20], 32.0f, k_diff_threshold);  // dst[b1,c1,s0] ← src[b1,c2,s0]
    DEBUG_EXPECT_FLOAT_EQ(gpu_out[31], 43.0f, k_diff_threshold);  // dst[b1,c3,s3] ← src[b1,c4,s3]
}

// 用例 2：配置驱动合规（经 registry 注册）+ 设备=CPU 时静默回退
DEBUG_TEST_F(gpu_channel_slice_fixture, slice_cpu_fallback) {
    // 注册生效："_channel_slice" 由 builtin_registry 经 OperatorRegistry 注册，可被 create 构造
    ensure_built_in_registered();
    DEBUG_EXPECT_TRUE(registry::OperatorRegistry::is_registered("_channel_slice"));
    auto created = registry::OperatorRegistry::create("_channel_slice");
    DEBUG_EXPECT_TRUE(created.ok());
    if (created.ok()) {
        DEBUG_EXPECT_STREQ(created.value()->type().c_str(), "_channel_slice");
    }

    operators::ChannelSliceOperator op;
    op.set_slice(0, 0, 2);
    op.set_compute_device(compute::compute_device::CPU);

    auto in = make_seq({1, 4, 2, 2});
    auto res = op.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    DEBUG_EXPECT_TRUE(res.ok());
    DEBUG_EXPECT_TRUE(res.value().has_cpu());
    DEBUG_EXPECT_FALSE(res.value().has_gpu());
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
