// ==============================================================================
// test_rhi_dx12.cpp
// DX12 计算着色器集成测试 —— 使用 debug::test 框架（崩溃时输出调用堆栈）
// ==============================================================================

#include "debug/test.hpp"
#include "rhi/context.h"
#include "rhi/compute_shader.h"
#include "rhi/backend_registry.h"
#include "message/print.hpp"

#include <cmath>
#include <iostream>
#include <memory>
#include <vector>

// ── DX12 后端注册函数前向声明 ──
namespace rhi { namespace directx12 { void force_register(); } }

// ==============================================================================
// 测试夹具：初始化 DX12 上下文和设备，供多个测试用例复用
// ==============================================================================
class dx12_compute_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        context_ = nullptr;
        device_ = nullptr;
        dispatcher_ = nullptr;

        // 注册 DX12 后端
        rhi::directx12::force_register();

        // 创建并初始化 DX12 上下文
        context_ = rhi::context_factory::create(rhi::backend_type::directx12);
        DEBUG_ASSERT_TRUE(context_ != nullptr);
        DEBUG_ASSERT_TRUE(context_->initialize());

        // 获取设备（get_device 返回 unique_ptr，需转为 shared_ptr）
        auto dev = context_->get_device();
        DEBUG_ASSERT_TRUE(dev != nullptr);
        device_.reset(dev.release());

        // 初始化计算着色器调度器
        dispatcher_ = std::make_unique<rhi::compute_shader_dispatcher>();
        DEBUG_ASSERT_TRUE(dispatcher_->initialize(device_));
    }

    void tear_down() override {
        dispatcher_.reset();
        device_.reset();
        context_.reset();
    }

    std::shared_ptr<rhi::context>   context_;
    std::shared_ptr<rhi::device>    device_;
    std::unique_ptr<rhi::compute_shader_dispatcher> dispatcher_;
};

// ==============================================================================
// 测试：基本向量加法 (a[i] + b[i] = c[i])
// ==============================================================================
DEBUG_TEST_F(dx12_compute_fixture, vector_add) {
    const uint32_t count = 64;

    // 准备输入数据
    std::vector<float> a(count), b(count);
    for (uint32_t i = 0; i < count; ++i) {
        a[i] = static_cast<float>(i);
        b[i] = static_cast<float>(count - i);
    }

    // 创建双向暂存缓冲区（CPU ↔ GPU）
    auto buf_a   = device_->create_staging_buffer(count * sizeof(float), rhi::buffer_type::storage, rhi::staging_direction::bidirectional);
    auto buf_b   = device_->create_staging_buffer(count * sizeof(float), rhi::buffer_type::storage, rhi::staging_direction::bidirectional);
    auto buf_out = device_->create_staging_buffer(count * sizeof(float), rhi::buffer_type::storage, rhi::staging_direction::bidirectional);
    DEBUG_ASSERT_TRUE(buf_a   != nullptr);
    DEBUG_ASSERT_TRUE(buf_b   != nullptr);
    DEBUG_ASSERT_TRUE(buf_out != nullptr);

    // 上传输入数据到 GPU（通过 device 统一接口）
    DEBUG_ASSERT_TRUE(device_->upload_buffer_to_gpu(buf_a.get(), a.data(), a.size() * sizeof(float)));
    DEBUG_ASSERT_TRUE(device_->upload_buffer_to_gpu(buf_b.get(), b.data(), b.size() * sizeof(float)));

    // 配置 compute shader（GLSL 源码，框架自动转 HLSL）
    rhi::compute_shader_config config;
    config.shader_source = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer InputA  { float data_a[];  };
layout(std430, binding = 1) buffer InputB  { float data_b[];  };
layout(std430, binding = 2) buffer Output  { float data_out[]; };

uniform uint element_count;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx >= element_count) return;
    data_out[idx] = data_a[idx] + data_b[idx];
}
)";
    config.name = "vector_add";

    // 设置着色器并创建描述符集
    DEBUG_ASSERT_TRUE(dispatcher_->set_shader(config));
    DEBUG_ASSERT_TRUE(dispatcher_->create_and_bind_descriptor_set({
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0},
        {2, rhi::descriptor_type::storage_buffer, 1, 0},
    }));
    dispatcher_->bind_buffer(0, &buf_a);
    dispatcher_->bind_buffer(1, &buf_b);
    dispatcher_->bind_buffer(2, &buf_out);

    // 设置推送常量（element_count）
    dispatcher_->set_push_constants({count});

    // 计算工作组维度并调度
    auto dims = rhi::compute_dispatch_dims::from_global(count, 256);
    auto result = dispatcher_->dispatch(dims);
    DEBUG_ASSERT_TRUE(result.is_valid());

    // 读回结果（通过 device 统一接口）
    std::vector<float> out(count, -1.0f);
    DEBUG_ASSERT_TRUE(device_->download_buffer_from_gpu(buf_out.get(), out.data(), out.size() * sizeof(float)));

    // 验证每个元素: a[i] + b[i] = count = 64.0
    for (uint32_t i = 0; i < count; ++i) {
        float expected = static_cast<float>(count);
        DEBUG_EXPECT_FLOAT_EQ(out[i], expected, 1e-5f);
    }
}

// ==============================================================================
// 测试：灰度转换 (vec4 rgba → float gray = dot(rgb, vec3(0.299, 0.587, 0.114)))
// ==============================================================================
DEBUG_TEST_F(dx12_compute_fixture, grayscale_conversion) {
    const uint32_t pixel_count = 256;

    // 准备 RGBA 像素数据（每个像素4个 float: r, g, b, a）
    std::vector<float> rgba(pixel_count * 4);
    for (uint32_t i = 0; i < pixel_count; ++i) {
        rgba[i * 4 + 0] = static_cast<float>(i % 256) / 255.0f;      // r
        rgba[i * 4 + 1] = static_cast<float>((i * 2) % 256) / 255.0f; // g
        rgba[i * 4 + 2] = static_cast<float>((i * 3) % 256) / 255.0f; // b
        rgba[i * 4 + 3] = 1.0f;                                        // a
    }

    auto buf_rgba = device_->create_staging_buffer(rgba.size() * sizeof(float), rhi::buffer_type::storage, rhi::staging_direction::bidirectional);
    auto buf_gray = device_->create_staging_buffer(pixel_count * sizeof(float), rhi::buffer_type::storage, rhi::staging_direction::bidirectional);
    DEBUG_ASSERT_TRUE(buf_rgba != nullptr);
    DEBUG_ASSERT_TRUE(buf_gray != nullptr);

    DEBUG_ASSERT_TRUE(device_->upload_buffer_to_gpu(buf_rgba.get(), rgba.data(), rgba.size() * sizeof(float)));

    // 灰度计算 shader
    rhi::compute_shader_config config;
    config.shader_source = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer InputRGBA { float in_rgba[]; };
layout(std430, binding = 1) buffer OutputGray { float out_gray[]; };

uniform uint element_count;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx >= element_count) return;

    float r = in_rgba[idx * 4 + 0];
    float g = in_rgba[idx * 4 + 1];
    float b = in_rgba[idx * 4 + 2];
    out_gray[idx] = 0.299 * r + 0.587 * g + 0.114 * b;
}
)";
    config.name = "grayscale";

    DEBUG_ASSERT_TRUE(dispatcher_->set_shader(config));
    DEBUG_ASSERT_TRUE(dispatcher_->create_and_bind_descriptor_set({
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0},
    }));
    dispatcher_->bind_buffer(0, &buf_rgba);
    dispatcher_->bind_buffer(1, &buf_gray);
    dispatcher_->set_push_constants({pixel_count});

    auto dims = rhi::compute_dispatch_dims::from_global(pixel_count, 256);
    auto result = dispatcher_->dispatch(dims);
    DEBUG_ASSERT_TRUE(result.is_valid());

    std::vector<float> gray(pixel_count, -1.0f);
    DEBUG_ASSERT_TRUE(device_->download_buffer_from_gpu(buf_gray.get(), gray.data(), gray.size() * sizeof(float)));

    // 验证灰度值
    for (uint32_t i = 0; i < pixel_count; ++i) {
        float r = rgba[i * 4 + 0];
        float g = rgba[i * 4 + 1];
        float b = rgba[i * 4 + 2];
        float expected = 0.299f * r + 0.587f * g + 0.114f * b;
        DEBUG_EXPECT_FLOAT_EQ(gray[i], expected, 1e-5f);
    }
}

// ==============================================================================
// 测试：直接使用 HLSL（跳过 GLSL→HLSL 转换）
// ==============================================================================
DEBUG_TEST_F(dx12_compute_fixture, direct_hlsl) {
    const uint32_t count = 64;
    std::vector<float> a(count), b(count);
    for (uint32_t i = 0; i < count; ++i) {
        a[i] = static_cast<float>(i);
        b[i] = static_cast<float>(count - i);
    }

    auto buf_a   = device_->create_staging_buffer(count * sizeof(float), rhi::buffer_type::storage, rhi::staging_direction::bidirectional);
    auto buf_b   = device_->create_staging_buffer(count * sizeof(float), rhi::buffer_type::storage, rhi::staging_direction::bidirectional);
    auto buf_out = device_->create_staging_buffer(count * sizeof(float), rhi::buffer_type::storage, rhi::staging_direction::bidirectional);
    DEBUG_ASSERT_TRUE(buf_a != nullptr && buf_b != nullptr && buf_out != nullptr);
    DEBUG_ASSERT_TRUE(device_->upload_buffer_to_gpu(buf_a.get(), a.data(), a.size() * sizeof(float)));
    DEBUG_ASSERT_TRUE(device_->upload_buffer_to_gpu(buf_b.get(), b.data(), b.size() * sizeof(float)));

    // 直接使用 HLSL（跳过 GLSL→HLSL 转换）
    rhi::compute_shader_config config;
    config.shader_source = R"(
cbuffer Constants {
    uint element_count;
}

RWStructuredBuffer<float> InputA : register(u0);
RWStructuredBuffer<float> InputB : register(u1);
RWStructuredBuffer<float> Output : register(u2);

[numthreads(256, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    uint idx = tid.x;
    if (idx >= element_count) return;
    Output[idx] = InputA[idx] + InputB[idx];
}
)";
    config.name = "direct_hlsl";

    DEBUG_ASSERT_TRUE(dispatcher_->set_shader(config));
    DEBUG_ASSERT_TRUE(dispatcher_->create_and_bind_descriptor_set({
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0},
        {2, rhi::descriptor_type::storage_buffer, 1, 0},
    }));
    dispatcher_->bind_buffer(0, &buf_a);
    dispatcher_->bind_buffer(1, &buf_b);
    dispatcher_->bind_buffer(2, &buf_out);
    // HLSL cbuffer 实际编译为 16 字节 (4 个 32-bit 值)，必须填满
    dispatcher_->set_push_constants({count, 0, 0, 0});

    auto dims = rhi::compute_dispatch_dims::from_global(count, 256);
    auto result = dispatcher_->dispatch(dims);
    DEBUG_ASSERT_TRUE(result.is_valid());

    std::vector<float> out(count, -1.0f);
    DEBUG_ASSERT_TRUE(device_->download_buffer_from_gpu(buf_out.get(), out.data(), out.size() * sizeof(float)));

    for (uint32_t i = 0; i < count; ++i) {
        DEBUG_EXPECT_FLOAT_EQ(out[i], a[i] + b[i], 1e-5f);
    }
}

// ==============================================================================
// 诊断测试：仅写常量值（不读任何输入、不使用根常量）
// 目的：验证 UAV 输出绑定 + GPU 执行是否正常
// ==============================================================================
DEBUG_TEST_F(dx12_compute_fixture, write_constant_only) {
    const uint32_t count = 64;

    // 只创建输出缓冲区
    auto buf_out = device_->create_staging_buffer(count * sizeof(float), rhi::buffer_type::storage, rhi::staging_direction::bidirectional);
    DEBUG_ASSERT_TRUE(buf_out != nullptr);

    // HLSL：不依赖任何输入或根常量
    rhi::compute_shader_config config;
    config.shader_source = R"(
RWStructuredBuffer<float> Output : register(u0);

[numthreads(256, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    Output[tid.x] = 42.0f;
}
)";
    config.name = "write_constant";

    DEBUG_ASSERT_TRUE(dispatcher_->set_shader(config));
    DEBUG_ASSERT_TRUE(dispatcher_->create_and_bind_descriptor_set({
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
    }));
    dispatcher_->bind_buffer(0, &buf_out);
    // 无 cbuffer，不设任何根常量

    auto dims = rhi::compute_dispatch_dims::from_global(count, 256);
    auto result = dispatcher_->dispatch(dims);
    DEBUG_ASSERT_TRUE(result.is_valid());

    std::vector<float> out(count, -1.0f);
    DEBUG_ASSERT_TRUE(device_->download_buffer_from_gpu(buf_out.get(), out.data(), out.size() * sizeof(float)));

    for (uint32_t i = 0; i < count; ++i) {
        DEBUG_EXPECT_FLOAT_EQ(out[i], 42.0f, 1e-5f);
    }
}

// ==============================================================================
// 测试：纯上传/下载（不涉及 shader）
// ==============================================================================
DEBUG_TEST_F(dx12_compute_fixture, upload_download_roundtrip) {
    const uint32_t count = 16;
    std::vector<float> src(count);
    for (uint32_t i = 0; i < count; ++i) src[i] = static_cast<float>(i * 10);

    auto buf = device_->create_staging_buffer(count * sizeof(float), rhi::buffer_type::storage, rhi::staging_direction::bidirectional);
    DEBUG_ASSERT_TRUE(buf != nullptr);

    // 上传
    DEBUG_ASSERT_TRUE(device_->upload_buffer_to_gpu(buf.get(), src.data(), src.size() * sizeof(float)));

    // 下载
    std::vector<float> dst(count, -1.0f);
    DEBUG_ASSERT_TRUE(device_->download_buffer_from_gpu(buf.get(), dst.data(), dst.size() * sizeof(float)));

    // 验证
    for (uint32_t i = 0; i < count; ++i) {
        DEBUG_EXPECT_FLOAT_EQ(dst[i], src[i], 1e-5f);
    }
}

// ==============================================================================
// main: 使用 debug::test 框架运行（自动捕获崩溃并输出调用堆栈）
// ==============================================================================
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
