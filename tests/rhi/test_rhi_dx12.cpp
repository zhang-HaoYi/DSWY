// ==============================================================================
// test_rhi_dx12.cpp
// DX12 计算着色器集成测试 —— 使用 debug::test 框架（崩溃时输出调用堆栈）
// ==============================================================================

#include "debug/test.hpp"
#include "rhi/context.h"
#include "rhi/compute_shader.h"
#include "rhi/backend_registry.h"
#include "rhi/directx12/dx12_shader.h"
#include "rhi/directx12/dx12_backend.h"   // dx12_features 特性表（一致性断言基准）
// T2b：多贴图绑定验收所需的具体类型（共享 SRV 表堆 / 根签名反射槽位数 / 命令录制）
#include "rhi/directx12/dx12_command.h"
#include "rhi/directx12/dx12_descriptor_set.h"
#include "rhi/directx12/dx12_device.h"
#include "rhi/directx12/dx12_pipeline.h"
#include "rhi/directx12/dx12_resources.h"
#include "message/print.hpp"

#include <cmath>
#include <cstdlib>
#include <cstring>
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
// 测试：着色器反射（dx12_shader_reflector，独立封装）
// 验证 cbuffer → uniform_buffer_info、RWStructuredBuffer → storage_buffer_info、
// push_constant_size 的反射结果
// ==============================================================================
DEBUG_TEST_F(dx12_compute_fixture, shader_reflection) {
    // 带 cbuffer + 3 个 UAV 的计算着色器（与 direct_hlsl 同构）
    auto shader = device_->create_shader(R"(
cbuffer Constants {
    uint element_count;
    uint pad1;
    uint pad2;
    uint pad3;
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
)", "main");
    DEBUG_ASSERT_TRUE(shader != nullptr);

    auto* dx12_sh = dynamic_cast<rhi::directx12::dx12_shader*>(shader.get());
    DEBUG_ASSERT_TRUE(dx12_sh != nullptr);

    auto reflection = dx12_sh->get_compute_reflection();

    // cbuffer Constants → uniform_buffer_info（binding=0, size=16）
    DEBUG_ASSERT_TRUE(reflection.uniform_buffers.size() == 1);
    if (reflection.uniform_buffers.size() == 1) {
        const auto& ub = reflection.uniform_buffers[0];
        DEBUG_EXPECT_EQ(ub.name, std::string("Constants"));
        DEBUG_EXPECT_EQ(ub.binding, 0u);
        DEBUG_EXPECT_EQ(ub.size, 16u);
        // element_count 成员偏移 0，类型 uint
        DEBUG_ASSERT_TRUE(!ub.members.empty());
        if (!ub.members.empty()) {
            DEBUG_EXPECT_EQ(ub.members[0].name, std::string("element_count"));
            DEBUG_EXPECT_EQ(ub.members[0].offset, 0u);
        }
    }

    // push_constant_size = cbuffer 大小
    DEBUG_EXPECT_EQ(reflection.push_constant_size, 16u);

    // 3 个 RWStructuredBuffer → storage_buffer_info
    DEBUG_EXPECT_EQ(reflection.storage_buffers.size(), 3u);
    DEBUG_EXPECT_EQ(reflection.storage_buffers[2].name, std::string("Output"));
    DEBUG_EXPECT_EQ(reflection.storage_buffers[2].binding, 2u);

    // find_storage_buffer 便捷查询
    const auto* found = reflection.find_storage_buffer("Output");
    DEBUG_ASSERT_TRUE(found != nullptr);
    if (found) {
        DEBUG_EXPECT_EQ(found->binding, 2u);
    }
}

// ==============================================================================
// 测试：supports_feature 与 dx12_features 特性表逐项一致（方案 C14 诚实口径）
// 基准 = rhi::directx12::get_dx12_features()（特性表是唯一基准，不许反向改表）。
// 遍历表全部字段断言 supports_feature(f) == 表值；表外字符串一律 false。
// 本用例是 dx12_device.h 镜像实现与 dx12_backend.h 特性表的防漂移守卫。
// ==============================================================================
DEBUG_TEST_F(dx12_compute_fixture, supports_feature_matches_dx12_features_table) {
    const auto table = rhi::directx12::get_dx12_features();

    struct feature_expect {
        const char* name;
        bool        table_value;
    };
    // 逐字段列出 dx12_features 的全部 10 个字段（与 dx12_backend.h:21-32 对应）
    const feature_expect expected[] = {
        {"compute_shader",              table.compute_shader},
        {"tessellation",                table.tessellation},
        {"geometry_shader",             table.geometry_shader},
        {"raytracing",                  table.raytracing},
        {"mesh_shader",                 table.mesh_shader},
        {"variable_rate_shading",       table.variable_rate_shading},
        {"sampler_feedback",            table.sampler_feedback},
        {"conservative_rasterization",  table.conservative_rasterization},
        {"tiled_resources",             table.tiled_resources},
        {"root_signature_version_1_1",  table.root_signature_version_1_1},
    };

    for (const auto& e : expected) {
        const bool actual = device_->supports_feature(e.name);
        if (actual != e.table_value) {
            // 失败时打印具体漂移项（宏只记录表达式与文件行号）
            std::cout << "[supports_feature 表不一致] feature=" << e.name
                      << " 表值=" << e.table_value
                      << " 实际=" << actual << std::endl;
        }
        DEBUG_EXPECT_EQ(actual, e.table_value);
    }

    // 表外 feature 一律 false（不虚报未知能力）
    DEBUG_EXPECT_FALSE(device_->supports_feature(""));
    DEBUG_EXPECT_FALSE(device_->supports_feature("compute"));
    DEBUG_EXPECT_FALSE(device_->supports_feature("no_such_feature"));
    DEBUG_EXPECT_FALSE(device_->supports_feature("variable_rate_shading_v2"));
}

// ==============================================================================
// T2b：多贴图绑定 —— 默认实现的等价性（纯 CPU，不依赖任何 GPU）
//
// 约束来源：include/rhi/resources.h 的 bind_graphics_texture_table 是「带默认实现
// 的非纯虚函数」，默认体必须逐槽位调用旧接口 bind_graphics_texture。本用例用一个
// 只记录调用的命令缓冲桩，断言「一次表绑定」与「N 次单槽绑定」产生的调用序列
// 逐项相同 —— 这是 GL / WebUI / 调试包装等未覆写后端行为逐位不变的证据。
// ==============================================================================
namespace {

    // 只记录纹理绑定调用序列的命令缓冲桩（其余接口一律空实现）
    class recording_command_buffer : public rhi::command_buffer {
    public:
        struct bind_call {
            uint32_t slot;
            rhi::texture* tex;
        };

        void begin() override {}
        void end() override {}
        void resource_barrier() override {}

        void transition_resource(rhi::texture&, rhi::resource_state, rhi::resource_state) override {}
        void transition_resource(rhi::buffer&, rhi::resource_state, rhi::resource_state) override {}

        void draw(uint32_t, uint32_t) override {}
        void draw_indexed(uint32_t, uint32_t, uint32_t, int32_t, uint32_t) override {}
        void dispatch(uint32_t, uint32_t, uint32_t) override {}

        void bind_compute_pipeline(rhi::compute_pipeline*, rhi::pipeline_layout*) override {}
        void bind_compute_descriptor_set(rhi::descriptor_set*, uint32_t) override {}
        void set_compute_root_constants(uint32_t, uint32_t, const void*) override {}

        bool submit_and_wait() override { return true; }

        void copy_buffer(const rhi::buffer&, const rhi::buffer&, size_t) override {}
        void copy_buffer_to_texture(const rhi::buffer&, rhi::texture&) override {}
        void clear_color(rhi::texture&, const rhi::clear_value&) override {}
        void clear_depth_stencil(rhi::texture&, float, uint32_t) override {}

        void begin_render_pass(const rhi::render_pass&, const rhi::framebuffer&) override {}
        void end_render_pass() override {}

        void bind_graphics_pipeline(rhi::graphics_pipeline*, rhi::pipeline_layout*) override {}
        void bind_vertex_buffer(uint32_t, rhi::buffer&, size_t, size_t) override {}
        void bind_index_buffer(rhi::buffer&, size_t, rhi::index_type) override {}
        void set_viewport(float, float, float, float, float, float) override {}
        void set_scissor(int32_t, int32_t, uint32_t, uint32_t) override {}
        void set_graphics_uniform_matrix4f(uint32_t, const float*) override {}
        void set_graphics_uniform_int(uint32_t, int) override {}

        void bind_graphics_texture(uint32_t slot, rhi::texture* tex) override {
            binds.push_back({slot, tex});
        }

        void set_blend_state(bool, rhi::blend_factor, rhi::blend_factor,
                             rhi::blend_factor, rhi::blend_factor) override {}
        void set_blend_color(float, float, float, float) override {}

        std::vector<bind_call> binds;
    };

    // 纹理桩：表绑定只透传指针，不访问纹理对象，故接口体一律空
    class dummy_texture : public rhi::texture {
    public:
        rhi::texture_type get_type() const override { return rhi::texture_type::texture_2d; }
        rhi::texture_format get_format() const override { return rhi::texture_format::r8g8b8a8_unorm; }
        rhi::extents3d get_extents() const override { return rhi::extents3d{1, 1, 1}; }
        uint32_t get_mip_levels() const override { return 1; }
        uint32_t get_array_layers() const override { return 1; }
        void upload_data(const void*, uint32_t) override {}
        void* get_native_handle() const override { return nullptr; }
        bool readback_pixels(void*, rhi::texture_format, uint32_t, uint32_t,
                             uint32_t, uint32_t, uint32_t) override {
            return false;
        }
    };

} // namespace

DEBUG_TEST(rhi_multi_texture, default_table_bind_equals_sequential_single_binds) {
    dummy_texture tex_a, tex_b, tex_c;
    rhi::texture* table[3] = {&tex_a, &tex_b, &tex_c};

    // 路径 1：一次表绑定（走默认实现）
    recording_command_buffer table_cmd;
    table_cmd.bind_graphics_texture_table(0, table, 3);

    // 路径 2：三次单槽绑定（旧接口）
    recording_command_buffer single_cmd;
    for (uint32_t i = 0; i < 3; ++i) {
        single_cmd.bind_graphics_texture(i, table[i]);
    }

    DEBUG_ASSERT_TRUE(table_cmd.binds.size() == 3);
    DEBUG_ASSERT_TRUE(single_cmd.binds.size() == 3);
    for (size_t i = 0; i < 3; ++i) {
        DEBUG_EXPECT_EQ(table_cmd.binds[i].slot, single_cmd.binds[i].slot);
        DEBUG_EXPECT_TRUE(table_cmd.binds[i].tex == single_cmd.binds[i].tex);
    }

    // 非零起始槽位：槽号按 first_slot 递增（t1/t2/t3），不是恒从 0 开始
    recording_command_buffer offset_cmd;
    offset_cmd.bind_graphics_texture_table(1, table, 2);
    DEBUG_ASSERT_TRUE(offset_cmd.binds.size() == 2);
    DEBUG_EXPECT_EQ(offset_cmd.binds[0].slot, 1u);
    DEBUG_EXPECT_EQ(offset_cmd.binds[1].slot, 2u);
    DEBUG_EXPECT_TRUE(offset_cmd.binds[0].tex == &tex_a);

    // 边界：count=0 与 nullptr 数组均不产生任何绑定调用（不得解引用空数组）
    recording_command_buffer zero_cmd;
    zero_cmd.bind_graphics_texture_table(0, table, 0);
    zero_cmd.bind_graphics_texture_table(0, nullptr, 3);
    DEBUG_EXPECT_TRUE(zero_cmd.binds.empty());
}

// ==============================================================================
// T2b：DX12 设备级共享 shader-visible SRV 表堆（先例 m_dsv_heap）
// T2c-a：容量由 64 扩到 256（按 span 口径复算三槽材质的真实上限）
// ==============================================================================
DEBUG_TEST_F(dx12_compute_fixture, shared_srv_table_heap_lifecycle) {
    auto* dx_dev = dynamic_cast<rhi::directx12::dx12_device*>(device_.get());
    DEBUG_ASSERT_TRUE(dx_dev != nullptr);
    if (!dx_dev) return;
    auto* ctx = dx_dev->get_context();
    DEBUG_ASSERT_TRUE(ctx != nullptr);
    if (!ctx) return;

    // 容量口径：256（与 dx12_context::k_srv_table_capacity 同源）
    DEBUG_EXPECT_EQ(ctx->srv_table_capacity(), 256u);

    // 按需懒建：无论有窗口还是无窗口路径，首次访问后必须就绪
    DEBUG_ASSERT_TRUE(ctx->ensure_srv_table_heap());
    DEBUG_ASSERT_TRUE(ctx->get_srv_table_heap() != nullptr);
    DEBUG_EXPECT_TRUE(ctx->ensure_srv_table_heap());   // 幂等：重复调用仍成功

    // 槽位句柄：第 0 槽有效、逐槽递增一个描述符步长、越界返回空句柄
    const D3D12_CPU_DESCRIPTOR_HANDLE h0 = ctx->get_srv_table_cpu_handle(0);
    const D3D12_CPU_DESCRIPTOR_HANDLE h1 = ctx->get_srv_table_cpu_handle(1);
    DEBUG_EXPECT_TRUE(h0.ptr != 0);
    DEBUG_EXPECT_TRUE(h1.ptr > h0.ptr);
    DEBUG_EXPECT_TRUE(ctx->get_srv_table_cpu_handle(256).ptr == 0);   // == capacity ⇒ 越界
    DEBUG_EXPECT_TRUE(ctx->get_srv_table_cpu_handle(1000).ptr == 0);
    DEBUG_EXPECT_TRUE(ctx->get_srv_table_gpu_handle().ptr != 0);

    // 表堆与回缓冲深度共用「上下文持有、shutdown 释放」的生命周期口径：
    // 此处只断言当前上下文存活期间堆可用（shutdown 后的释放由上下文析构路径覆盖，
    // 夹具 tear_down 会走 shutdown，若堆未释放会在 debug layer 报泄漏）。
}

// ==============================================================================
// T2b：三槽绑定可用 —— 反射自动决定根签名 srv_count（不改根签名构建逻辑）
//
// HLSL 片元着色器声明 t0/t1/t2 三张贴图 ⇒ 反射纹理槽位数 = 3 ⇒ 根签名 SRV
// 描述符表 NumDescriptors = 3，无需任何手工配置。
// ==============================================================================
DEBUG_TEST_F(dx12_compute_fixture, three_slot_reflection_sets_srv_count_three) {
    // 片元着色器声明三张贴图 + 共用静态采样器 s0（不新增采样器）
    static const char* k_vs_hlsl = R"(
struct VSOut {
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};

VSOut main(float3 in_pos : POSITION, float2 in_uv : TEXCOORD0) {
    VSOut o;
    o.pos = float4(in_pos, 1.0);
    o.uv  = in_uv;
    return o;
}
)";
    static const char* k_ps_hlsl = R"(
Texture2D    t0 : register(t0);
Texture2D    t1 : register(t1);
Texture2D    t2 : register(t2);
SamplerState s0 : register(s0);

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    float3 c = t0.Sample(s0, uv).rgb + t1.Sample(s0, uv).rgb + t2.Sample(s0, uv).rgb;
    return float4(c, 1.0);
}
)";

    auto vs = device_->create_shader(k_vs_hlsl, "main");
    auto fs = device_->create_shader(k_ps_hlsl, "main");
    DEBUG_ASSERT_TRUE(vs != nullptr);
    DEBUG_ASSERT_TRUE(fs != nullptr);
    if (!vs || !fs) return;

    // 反射侧独立核对：片元阶段纹理槽位恰为 t0/t1/t2 三个
    auto* dx_fs = dynamic_cast<rhi::directx12::dx12_shader*>(fs.get());
    DEBUG_ASSERT_TRUE(dx_fs != nullptr);
    if (!dx_fs) return;
    const auto refl = dx_fs->get_reflection();
    DEBUG_EXPECT_EQ(refl.textures.size(), 3u);
    if (refl.textures.size() == 3) {
        DEBUG_EXPECT_EQ(refl.textures[0].binding, 0u);
        DEBUG_EXPECT_EQ(refl.textures[1].binding, 1u);
        DEBUG_EXPECT_EQ(refl.textures[2].binding, 2u);
    }

    // 管线布局 + 渲染通道 + 图形管线（根签名在 create_graphics_pipeline 内部构建）
    rhi::render_pass_create_info rp_info;
    rp_info.attachments.push_back({});
    rp_info.attachments[0].format = rhi::texture_format::r8g8b8a8_unorm;
    rp_info.attachments[0].color_load_op = rhi::load_op::load;
    rp_info.attachments[0].color_store_op = rhi::store_op::store;
    auto render_pass = device_->create_render_pass(rp_info);
    auto layout = device_->create_pipeline_layout();
    DEBUG_ASSERT_TRUE(render_pass != nullptr);
    DEBUG_ASSERT_TRUE(layout != nullptr);
    if (!render_pass || !layout) return;

    rhi::graphics_pipeline_create_info info;
    info.name = "t2b_three_slot";
    info.vertex_input.bindings.push_back({0, 20, false});
    info.vertex_input.attributes.push_back(
        {0, 0, rhi::vertex_format::float32x3, 0});
    info.vertex_input.attributes.push_back(
        {1, 0, rhi::vertex_format::float32x2, 12});
    info.input_assembly.topology = rhi::primitive_topology::triangle_list;
    info.viewport_state = {0, 0, 4.0f, 4.0f, 0.0f, 1.0f};
    info.rasterization.cull_mode_ = rhi::cull_mode::none;
    info.rasterization.front_face_ = rhi::front_face::counter_clockwise;
    info.rasterization.polygon_mode_ = rhi::polygon_mode::fill;
    info.rasterization.line_width = 1.0f;
    info.multisample.rasterization_samples = 1;
    rhi::color_blend_attachment_state blend;
    blend.blend_enable = false;
    info.color_blend.attachments.push_back(blend);
    info.rendering.color_attachment_formats.push_back(rhi::texture_format::r8g8b8a8_unorm);

    auto pipeline = device_->create_graphics_pipeline(
        info, vs.get(), fs.get(), layout.get(), render_pass.get());
    DEBUG_ASSERT_TRUE(pipeline != nullptr);
    if (!pipeline) return;

    // 核心断言：根签名 SRV 表描述符数 = 反射纹理槽位数 = 3（无手工配置）
    auto* dx_layout = dynamic_cast<rhi::directx12::dx12_pipeline_layout*>(layout.get());
    DEBUG_ASSERT_TRUE(dx_layout != nullptr);
    if (!dx_layout) return;
    DEBUG_EXPECT_EQ(dx_layout->get_srv_table_descriptor_count(), 3u);
    DEBUG_EXPECT_TRUE(dx_layout->get_root_signature() != nullptr);
    // SRV 表是第 2 个根参数（索引 1）：根常量 b0 在前，与既有构建顺序一致
    DEBUG_EXPECT_EQ(dx_layout->get_srv_table_root_index(), 1u);
}

// ==============================================================================
// T2b：三槽录制链路 —— 表绑定 + 绘制 + 出图读回，三张 1x1 纯色纹理真被采样
//
// 这是「DX12 三槽绑定可用」的端到端证据：三张贴图分别注入 R/G/B 通道，
// 片元着色器把它们相加后输出；读回像素若为 (255,255,255) 即证三个槽位
// 都指向了正确的描述符（任一槽丢失 ⇒ 对应通道为 0）。
// ==============================================================================
DEBUG_TEST_F(dx12_compute_fixture, three_slot_bind_and_sample_end_to_end) {
    auto* dx_dev = dynamic_cast<rhi::directx12::dx12_device*>(device_.get());
    DEBUG_ASSERT_TRUE(dx_dev != nullptr);
    if (!dx_dev) return;
    auto* ctx = dx_dev->get_context();
    DEBUG_ASSERT_TRUE(ctx != nullptr);
    if (!ctx) return;

    // 三张 1x1 纯色纹理：t0 只红、t1 只绿、t2 只蓝
    auto make_solid = [&](uint8_t r, uint8_t g, uint8_t b) -> std::unique_ptr<rhi::texture> {
        auto tex = device_->create_texture(
            rhi::texture_type::texture_2d, rhi::texture_format::r8g8b8a8_unorm,
            rhi::extents3d{1, 1, 1}, 1, 1,
            rhi::texture_usage::sampled | rhi::texture_usage::transfer_dst);
        if (!tex) return nullptr;
        const uint8_t px[4] = {r, g, b, 255};
        tex->upload_data(px);
        return tex;
    };
    auto tex_r = make_solid(255, 0, 0);
    auto tex_g = make_solid(0, 255, 0);
    auto tex_b = make_solid(0, 0, 255);
    // 对照用黑纹理：证明本用例的通道断言具备判别力（非恒真）
    auto tex_k = make_solid(0, 0, 0);
    DEBUG_ASSERT_TRUE(tex_r && tex_g && tex_b && tex_k);
    if (!tex_r || !tex_g || !tex_b || !tex_k) return;

    static const char* k_vs_hlsl = R"(
struct VSOut {
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};

VSOut main(float3 in_pos : POSITION, float2 in_uv : TEXCOORD0) {
    VSOut o;
    o.pos = float4(in_pos, 1.0);
    o.uv  = in_uv;
    return o;
}
)";
    static const char* k_ps_hlsl = R"(
Texture2D    t0 : register(t0);
Texture2D    t1 : register(t1);
Texture2D    t2 : register(t2);
SamplerState s0 : register(s0);

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    float3 c = t0.Sample(s0, uv).rgb + t1.Sample(s0, uv).rgb + t2.Sample(s0, uv).rgb;
    return float4(saturate(c), 1.0);
}
)";

    auto vs = device_->create_shader(k_vs_hlsl, "main");
    auto fs = device_->create_shader(k_ps_hlsl, "main");
    DEBUG_ASSERT_TRUE(vs && fs);
    if (!vs || !fs) return;

    rhi::render_pass_create_info rp_info;
    rp_info.attachments.push_back({});
    rp_info.attachments[0].format = rhi::texture_format::r8g8b8a8_unorm;
    rp_info.attachments[0].color_load_op = rhi::load_op::load;
    rp_info.attachments[0].color_store_op = rhi::store_op::store;
    auto render_pass = device_->create_render_pass(rp_info);
    auto layout = device_->create_pipeline_layout();
    DEBUG_ASSERT_TRUE(render_pass && layout);
    if (!render_pass || !layout) return;

    rhi::graphics_pipeline_create_info info;
    info.name = "t2b_three_slot_draw";
    info.vertex_input.bindings.push_back({0, 20, false});
    info.vertex_input.attributes.push_back({0, 0, rhi::vertex_format::float32x3, 0});
    info.vertex_input.attributes.push_back({1, 0, rhi::vertex_format::float32x2, 12});
    info.input_assembly.topology = rhi::primitive_topology::triangle_list;
    info.viewport_state = {0, 0, 4.0f, 4.0f, 0.0f, 1.0f};
    info.rasterization.cull_mode_ = rhi::cull_mode::none;
    info.rasterization.front_face_ = rhi::front_face::counter_clockwise;
    info.rasterization.polygon_mode_ = rhi::polygon_mode::fill;
    info.rasterization.line_width = 1.0f;
    info.multisample.rasterization_samples = 1;
    rhi::color_blend_attachment_state blend;
    blend.blend_enable = false;
    info.color_blend.attachments.push_back(blend);
    info.rendering.color_attachment_formats.push_back(rhi::texture_format::r8g8b8a8_unorm);

    auto pipeline = device_->create_graphics_pipeline(
        info, vs.get(), fs.get(), layout.get(), render_pass.get());
    DEBUG_ASSERT_TRUE(pipeline != nullptr);
    if (!pipeline) return;

    // 渲染目标 4x4（覆盖满整个视口，读回任意像素都应命中）
    auto target = device_->create_texture(
        rhi::texture_type::texture_2d, rhi::texture_format::r8g8b8a8_unorm,
        rhi::extents3d{4, 4, 1}, 1, 1,
        rhi::texture_usage::color_attachment | rhi::texture_usage::transfer_src |
            rhi::texture_usage::sampled);
    DEBUG_ASSERT_TRUE(target != nullptr);
    if (!target) return;
    auto* dx_target = dynamic_cast<rhi::directx12::dx12_texture*>(target.get());
    DEBUG_ASSERT_TRUE(dx_target != nullptr);
    if (!dx_target) return;
    DEBUG_ASSERT_TRUE(dx_target->has_rtv());

    // 顶点缓冲：两个三角形铺满裁剪空间（NDC 全屏）
    struct vtx { float px, py, pz, u, v; };
    const vtx verts[6] = {
        {-1.0f, -1.0f, 0.5f, 0.0f, 1.0f},
        {-1.0f,  1.0f, 0.5f, 0.0f, 0.0f},
        { 1.0f,  1.0f, 0.5f, 1.0f, 0.0f},
        {-1.0f, -1.0f, 0.5f, 0.0f, 1.0f},
        { 1.0f,  1.0f, 0.5f, 1.0f, 0.0f},
        { 1.0f, -1.0f, 0.5f, 1.0f, 1.0f},
    };
    auto vbuf = device_->create_buffer(sizeof(verts), rhi::buffer_type::vertex,
                                       rhi::buffer_usage::vertex_buffer,
                                       rhi::memory_property::host_visible);
    DEBUG_ASSERT_TRUE(vbuf != nullptr);
    if (!vbuf) return;
    void* vp = vbuf->map();
    DEBUG_ASSERT_TRUE(vp != nullptr);
    if (!vp) return;
    std::memcpy(vp, verts, sizeof(verts));
    vbuf->unmap();

    auto pool = device_->create_command_pool();
    DEBUG_ASSERT_TRUE(pool != nullptr);
    if (!pool) return;
    auto cmd = pool->create_command_buffer();
    DEBUG_ASSERT_TRUE(cmd != nullptr);
    if (!cmd) return;
    auto* dx_cmd = dynamic_cast<rhi::directx12::dx12_command_buffer*>(cmd.get());
    DEBUG_ASSERT_TRUE(dx_cmd != nullptr);
    if (!dx_cmd) return;

    cmd->begin();
    cmd->bind_graphics_pipeline(pipeline.get(), layout.get());
    cmd->set_viewport(0.0f, 0.0f, 4.0f, 4.0f);
    cmd->set_scissor(0, 0, 4, 4);

    // 三张贴图从 COMMON 显式转入 SHADER_RESOURCE（不依赖隐式提升，debug layer 更严）
    for (rhi::texture* t : {tex_r.get(), tex_g.get(), tex_b.get()}) {
        cmd->transition_resource(*t, rhi::resource_state::common,
                                 rhi::resource_state::shader_resource);
    }

    // 渲染目标转入 RENDER_TARGET 并绑定 RTV
    cmd->transition_resource(*target, rhi::resource_state::common,
                             rhi::resource_state::render_target);
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = dx_target->get_rtv_handle();
    dx_cmd->set_render_targets(1, &rtv, FALSE, nullptr);
    const float clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    dx_cmd->clear_render_target_view(rtv, clear);

    // 三槽表绑定（走 T2b 覆写路径）
    rhi::texture* table[3] = {tex_r.get(), tex_g.get(), tex_b.get()};
    cmd->bind_graphics_texture_table(0, table, 3);

    cmd->bind_vertex_buffer(0, *vbuf, 0, sizeof(vtx));
    cmd->draw(6, 1);

    // 转 COPY_SOURCE 后拷进 READBACK 缓冲区（staging 只作回读缓冲容器，
    // 源是本次绘制的目标纹理，故手工构造 CopyTextureRegion）
    cmd->transition_resource(*target, rhi::resource_state::render_target,
                             rhi::resource_state::copy_source);
    rhi::directx12::texture_staging_desc sdesc;
    sdesc.width = 4;
    sdesc.height = 4;
    sdesc.format = rhi::texture_format::r8g8b8a8_unorm;
    sdesc.staging_type = rhi::directx12::texture_staging_type::readback;
    rhi::directx12::dx12_texture_staging staging(ctx->get_dx12_device(), sdesc);
    DEBUG_ASSERT_TRUE(staging.has_readback_buffer());
    if (!staging.has_readback_buffer()) return;

    D3D12_TEXTURE_COPY_LOCATION src_loc = {};
    src_loc.pResource = dx_target->get_resource();
    src_loc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src_loc.SubresourceIndex = 0;
    D3D12_TEXTURE_COPY_LOCATION dst_loc = {};
    dst_loc.pResource = staging.get_readback_buffer();
    dst_loc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst_loc.PlacedFootprint.Offset = 0;
    dst_loc.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    dst_loc.PlacedFootprint.Footprint.Width = 4;
    dst_loc.PlacedFootprint.Footprint.Height = 4;
    dst_loc.PlacedFootprint.Footprint.Depth = 1;
    dst_loc.PlacedFootprint.Footprint.RowPitch =
        static_cast<UINT>(staging.get_readback_row_pitch());
    dx_cmd->get_command_list()->CopyTextureRegion(&dst_loc, 0, 0, 0, &src_loc, nullptr);

    cmd->end();
    DEBUG_ASSERT_TRUE(cmd->submit_and_wait());

    // 读回：全屏三角形铺满 ⇒ 任意像素都应是三通道相加后的白色
    const auto* mapped = static_cast<const uint8_t*>(staging.map_readback_buffer());
    DEBUG_ASSERT_TRUE(mapped != nullptr);
    if (!mapped) return;
    const size_t row_pitch = staging.get_readback_row_pitch();
    const uint8_t* px = mapped + 1 * row_pitch + 1 * 4;   // 内部像素 (1,1)，避开边界
    const uint8_t main_r = px[0], main_g = px[1], main_b = px[2];
    std::cout << "[T2b 三槽读回] 主路径 rgba=" << int(px[0]) << "," << int(px[1]) << ","
              << int(px[2]) << "," << int(px[3]) << std::endl;
    // 三槽各贡献一个通道：任一槽丢失 ⇒ 该通道显著为 0
    DEBUG_EXPECT_TRUE(px[0] > 200);   // t0 红
    DEBUG_EXPECT_TRUE(px[1] > 200);   // t1 绿
    DEBUG_EXPECT_TRUE(px[2] > 200);   // t2 蓝
    staging.unmap_readback_buffer();

    // ── 判别力对照：同一管线，把 t0 换成黑纹理再录一遍 ──
    // 若上一条断言恒真（例如着色器根本没采样），这条对照不会出现「红通道归零」；
    // 反之红通道掉到 ~0 即证 t0 槽位真的绑到了第一张表项上（槽位顺序未被写乱）。
    auto cmd2 = pool->create_command_buffer();
    DEBUG_ASSERT_TRUE(cmd2 != nullptr);
    if (!cmd2) return;
    auto* dx_cmd2 = dynamic_cast<rhi::directx12::dx12_command_buffer*>(cmd2.get());
    DEBUG_ASSERT_TRUE(dx_cmd2 != nullptr);
    if (!dx_cmd2) return;

    cmd2->begin();
    cmd2->bind_graphics_pipeline(pipeline.get(), layout.get());
    cmd2->set_viewport(0.0f, 0.0f, 4.0f, 4.0f);
    cmd2->set_scissor(0, 0, 4, 4);
    // tex_r/tex_g/tex_b 在上一段已停在 SHADER_RESOURCE，重发同态转换是非法屏障
    // （debug layer 报错甚至设备移除）⇒ 只给首次使用的 tex_k 补一次转换
    cmd2->transition_resource(*tex_k, rhi::resource_state::common,
                              rhi::resource_state::shader_resource);
    cmd2->transition_resource(*target, rhi::resource_state::copy_source,
                              rhi::resource_state::render_target);
    dx_cmd2->set_render_targets(1, &rtv, FALSE, nullptr);
    dx_cmd2->clear_render_target_view(rtv, clear);

    rhi::texture* control[3] = {tex_k.get(), tex_g.get(), tex_b.get()};
    cmd2->bind_graphics_texture_table(0, control, 3);
    cmd2->bind_vertex_buffer(0, *vbuf, 0, sizeof(vtx));
    cmd2->draw(6, 1);

    cmd2->transition_resource(*target, rhi::resource_state::render_target,
                              rhi::resource_state::copy_source);
    rhi::directx12::dx12_texture_staging staging2(ctx->get_dx12_device(), sdesc);
    DEBUG_ASSERT_TRUE(staging2.has_readback_buffer());
    if (!staging2.has_readback_buffer()) return;
    D3D12_TEXTURE_COPY_LOCATION dst_loc2 = dst_loc;
    dst_loc2.pResource = staging2.get_readback_buffer();
    dx_cmd2->get_command_list()->CopyTextureRegion(&dst_loc2, 0, 0, 0, &src_loc, nullptr);

    cmd2->end();
    DEBUG_ASSERT_TRUE(cmd2->submit_and_wait());

    const auto* mapped2 = static_cast<const uint8_t*>(staging2.map_readback_buffer());
    DEBUG_ASSERT_TRUE(mapped2 != nullptr);
    if (!mapped2) return;
    const uint8_t* px2 = mapped2 + 1 * row_pitch + 1 * 4;
    std::cout << "[T2b 三槽读回] 对照(t0=黑) rgba=" << int(px2[0]) << "," << int(px2[1])
              << "," << int(px2[2]) << "," << int(px2[3]) << std::endl;
    // 红通道必须随 t0 换成黑而消失 ⇒ 证明主路径的红通道来自 t0 而非恒亮
    DEBUG_EXPECT_TRUE(px2[0] < 40);
    DEBUG_EXPECT_TRUE(px2[1] > 200);
    DEBUG_EXPECT_TRUE(px2[2] > 200);
    // 主路径与对照的红通道必须显著不同（判别力的定量表述）
    DEBUG_EXPECT_TRUE(int(main_r) - int(px2[0]) > 150);
    DEBUG_EXPECT_TRUE(main_g > 200 && main_b > 200);
    staging2.unmap_readback_buffer();
}

// ==============================================================================
// T2b：DX12 表绑定遵循非零 first_slot（与基类默认实现同一槽位契约）
//
// 契约来源：include/rhi/resources.h 的默认实现把 textures[i] 绑到 first_slot + i；
// DX12 覆写必须落到同一组槽位，否则同一调用在 GL 与 DX12 上错位（D15 三槽语义）。
//
// 本用例的判别构造：HLSL 声明 t0/t1/t2，输出 float4(t0.r, t1.g, t2.b, 1)。
// 调用 bind_graphics_texture_table(1, {tex_g, tex_b}, 2) ⇒ 期望落槽
//   t1 = tex_g（绿 255）、t2 = tex_b（蓝 255）；
//   t0 是本批不涉及的低位槽，按契约填本批第一个有效 SRV 占位（= tex_g，红 0）。
// 读回期望 (0, 255, 255)。若覆写忽略 first_slot（把 textures[0] 塞进 t0），
// 则 t1 会是 tex_b 的绿 0 ⇒ 读回 (0, 0, x)，绿通道的 255 与 0 即判别力所在。
// ==============================================================================
DEBUG_TEST_F(dx12_compute_fixture, three_slot_bind_respects_nonzero_first_slot) {
    auto* dx_dev = dynamic_cast<rhi::directx12::dx12_device*>(device_.get());
    DEBUG_ASSERT_TRUE(dx_dev != nullptr);
    if (!dx_dev) return;
    auto* ctx = dx_dev->get_context();
    DEBUG_ASSERT_TRUE(ctx != nullptr);
    if (!ctx) return;

    auto make_solid = [&](uint8_t r, uint8_t g, uint8_t b) -> std::unique_ptr<rhi::texture> {
        auto tex = device_->create_texture(
            rhi::texture_type::texture_2d, rhi::texture_format::r8g8b8a8_unorm,
            rhi::extents3d{1, 1, 1}, 1, 1,
            rhi::texture_usage::sampled | rhi::texture_usage::transfer_dst);
        if (!tex) return nullptr;
        const uint8_t px[4] = {r, g, b, 255};
        tex->upload_data(px);
        return tex;
    };
    // tex_g 的绿通道 = 255（契约下应落在 t1）；tex_b 的绿通道 = 0（旧错位下会占 t1）
    auto tex_g = make_solid(0, 255, 0);
    auto tex_b = make_solid(0, 0, 255);
    DEBUG_ASSERT_TRUE(tex_g && tex_b);
    if (!tex_g || !tex_b) return;

    static const char* k_vs_hlsl = R"(
struct VSOut {
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};

VSOut main(float3 in_pos : POSITION, float2 in_uv : TEXCOORD0) {
    VSOut o;
    o.pos = float4(in_pos, 1.0);
    o.uv  = in_uv;
    return o;
}
)";
    static const char* k_ps_hlsl = R"(
Texture2D    t0 : register(t0);
Texture2D    t1 : register(t1);
Texture2D    t2 : register(t2);
SamplerState s0 : register(s0);

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    return float4(t0.Sample(s0, uv).r,
                  t1.Sample(s0, uv).g,
                  t2.Sample(s0, uv).b,
                  1.0);
}
)";

    auto vs = device_->create_shader(k_vs_hlsl, "main");
    auto fs = device_->create_shader(k_ps_hlsl, "main");
    DEBUG_ASSERT_TRUE(vs && fs);
    if (!vs || !fs) return;

    rhi::render_pass_create_info rp_info;
    rp_info.attachments.push_back({});
    rp_info.attachments[0].format = rhi::texture_format::r8g8b8a8_unorm;
    rp_info.attachments[0].color_load_op = rhi::load_op::load;
    rp_info.attachments[0].color_store_op = rhi::store_op::store;
    auto render_pass = device_->create_render_pass(rp_info);
    auto layout = device_->create_pipeline_layout();
    DEBUG_ASSERT_TRUE(render_pass && layout);
    if (!render_pass || !layout) return;

    rhi::graphics_pipeline_create_info info;
    info.name = "t2b_first_slot_offset";
    info.vertex_input.bindings.push_back({0, 20, false});
    info.vertex_input.attributes.push_back({0, 0, rhi::vertex_format::float32x3, 0});
    info.vertex_input.attributes.push_back({1, 0, rhi::vertex_format::float32x2, 12});
    info.input_assembly.topology = rhi::primitive_topology::triangle_list;
    info.viewport_state = {0, 0, 4.0f, 4.0f, 0.0f, 1.0f};
    info.rasterization.cull_mode_ = rhi::cull_mode::none;
    info.rasterization.front_face_ = rhi::front_face::counter_clockwise;
    info.rasterization.polygon_mode_ = rhi::polygon_mode::fill;
    info.rasterization.line_width = 1.0f;
    info.multisample.rasterization_samples = 1;
    rhi::color_blend_attachment_state blend;
    blend.blend_enable = false;
    info.color_blend.attachments.push_back(blend);
    info.rendering.color_attachment_formats.push_back(rhi::texture_format::r8g8b8a8_unorm);

    auto pipeline = device_->create_graphics_pipeline(
        info, vs.get(), fs.get(), layout.get(), render_pass.get());
    DEBUG_ASSERT_TRUE(pipeline != nullptr);
    if (!pipeline) return;

    auto target = device_->create_texture(
        rhi::texture_type::texture_2d, rhi::texture_format::r8g8b8a8_unorm,
        rhi::extents3d{4, 4, 1}, 1, 1,
        rhi::texture_usage::color_attachment | rhi::texture_usage::transfer_src |
            rhi::texture_usage::sampled);
    DEBUG_ASSERT_TRUE(target != nullptr);
    if (!target) return;
    auto* dx_target = dynamic_cast<rhi::directx12::dx12_texture*>(target.get());
    DEBUG_ASSERT_TRUE(dx_target != nullptr);
    if (!dx_target) return;

    struct vtx { float px, py, pz, u, v; };
    const vtx verts[6] = {
        {-1.0f, -1.0f, 0.5f, 0.0f, 1.0f},
        {-1.0f,  1.0f, 0.5f, 0.0f, 0.0f},
        { 1.0f,  1.0f, 0.5f, 1.0f, 0.0f},
        {-1.0f, -1.0f, 0.5f, 0.0f, 1.0f},
        { 1.0f,  1.0f, 0.5f, 1.0f, 0.0f},
        { 1.0f, -1.0f, 0.5f, 1.0f, 1.0f},
    };
    auto vbuf = device_->create_buffer(sizeof(verts), rhi::buffer_type::vertex,
                                       rhi::buffer_usage::vertex_buffer,
                                       rhi::memory_property::host_visible);
    DEBUG_ASSERT_TRUE(vbuf != nullptr);
    if (!vbuf) return;
    void* vp = vbuf->map();
    DEBUG_ASSERT_TRUE(vp != nullptr);
    if (!vp) return;
    std::memcpy(vp, verts, sizeof(verts));
    vbuf->unmap();

    auto pool = device_->create_command_pool();
    DEBUG_ASSERT_TRUE(pool != nullptr);
    if (!pool) return;
    auto cmd = pool->create_command_buffer();
    DEBUG_ASSERT_TRUE(cmd != nullptr);
    if (!cmd) return;
    auto* dx_cmd = dynamic_cast<rhi::directx12::dx12_command_buffer*>(cmd.get());
    DEBUG_ASSERT_TRUE(dx_cmd != nullptr);
    if (!dx_cmd) return;

    cmd->begin();
    cmd->bind_graphics_pipeline(pipeline.get(), layout.get());
    cmd->set_viewport(0.0f, 0.0f, 4.0f, 4.0f);
    cmd->set_scissor(0, 0, 4, 4);
    for (rhi::texture* t : {tex_g.get(), tex_b.get()}) {
        cmd->transition_resource(*t, rhi::resource_state::common,
                                 rhi::resource_state::shader_resource);
    }
    cmd->transition_resource(*target, rhi::resource_state::common,
                             rhi::resource_state::render_target);
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = dx_target->get_rtv_handle();
    dx_cmd->set_render_targets(1, &rtv, FALSE, nullptr);
    const float clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    dx_cmd->clear_render_target_view(rtv, clear);

    // 关键调用：first_slot = 1 ⇒ textures[0] 落 t1、textures[1] 落 t2
    rhi::texture* table[2] = {tex_g.get(), tex_b.get()};
    cmd->bind_graphics_texture_table(1, table, 2);

    cmd->bind_vertex_buffer(0, *vbuf, 0, sizeof(vtx));
    cmd->draw(6, 1);

    cmd->transition_resource(*target, rhi::resource_state::render_target,
                             rhi::resource_state::copy_source);
    rhi::directx12::texture_staging_desc sdesc;
    sdesc.width = 4;
    sdesc.height = 4;
    sdesc.format = rhi::texture_format::r8g8b8a8_unorm;
    sdesc.staging_type = rhi::directx12::texture_staging_type::readback;
    rhi::directx12::dx12_texture_staging staging(ctx->get_dx12_device(), sdesc);
    DEBUG_ASSERT_TRUE(staging.has_readback_buffer());
    if (!staging.has_readback_buffer()) return;

    D3D12_TEXTURE_COPY_LOCATION src_loc = {};
    src_loc.pResource = dx_target->get_resource();
    src_loc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src_loc.SubresourceIndex = 0;
    D3D12_TEXTURE_COPY_LOCATION dst_loc = {};
    dst_loc.pResource = staging.get_readback_buffer();
    dst_loc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst_loc.PlacedFootprint.Offset = 0;
    dst_loc.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    dst_loc.PlacedFootprint.Footprint.Width = 4;
    dst_loc.PlacedFootprint.Footprint.Height = 4;
    dst_loc.PlacedFootprint.Footprint.Depth = 1;
    dst_loc.PlacedFootprint.Footprint.RowPitch =
        static_cast<UINT>(staging.get_readback_row_pitch());
    dx_cmd->get_command_list()->CopyTextureRegion(&dst_loc, 0, 0, 0, &src_loc, nullptr);

    cmd->end();
    DEBUG_ASSERT_TRUE(cmd->submit_and_wait());

    const auto* mapped = static_cast<const uint8_t*>(staging.map_readback_buffer());
    DEBUG_ASSERT_TRUE(mapped != nullptr);
    if (!mapped) return;
    const size_t row_pitch = staging.get_readback_row_pitch();
    const uint8_t* px = mapped + 1 * row_pitch + 1 * 4;
    std::cout << "[T2b first_slot 读回] first_slot=1 rgba=" << int(px[0]) << ","
              << int(px[1]) << "," << int(px[2]) << "," << int(px[3]) << std::endl;
    // t1 必须是 tex_g（绿 255）。旧实现忽略 first_slot 时 t1 会拿到 tex_b 的绿 0。
    DEBUG_EXPECT_TRUE(px[1] > 200);
    // t2 必须是 tex_b（蓝 255）
    DEBUG_EXPECT_TRUE(px[2] > 200);
    // t0 是本批不涉及的低位槽，按契约填第一个有效 SRV 占位（tex_g，红 0）
    DEBUG_EXPECT_TRUE(px[0] < 40);
    staging.unmap_readback_buffer();
}

// ==============================================================================
// T15 测试：描述符堆 slab 池（共享堆/槽位互异/槽位归还复用/回退开关）
// ==============================================================================
DEBUG_TEST_F(dx12_compute_fixture, descriptor_heap_pool_sharing_and_fallback) {
    auto* dx12_dev = dynamic_cast<rhi::directx12::dx12_device*>(device_.get());
    DEBUG_ASSERT_TRUE(dx12_dev != nullptr);
    ID3D12Device* raw = dx12_dev->get_d3d12_device();
    DEBUG_ASSERT_TRUE(raw != nullptr);

    rhi::descriptor_pool_create_info pool_info;
    pool_info.max_sets = 16;
    auto pool = device_->create_descriptor_pool(pool_info);
    DEBUG_ASSERT_TRUE(pool != nullptr);

    rhi::descriptor_set_layout_create_info layout_info;
    layout_info.set_index = 0;
    layout_info.bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0},
        {2, rhi::descriptor_type::storage_buffer, 1, 0},
    };
    rhi::directx12::dx12_descriptor_set_layout layout(raw, layout_info);

    // 默认（MYLIB_RHI_DESC_HEAP_POOL 未设/开）：同 pool 内 set 共享一个 shader-visible 堆，
    // 槽位偏移不同（GPU 句柄不同）。
    _putenv_s("MYLIB_RHI_DESC_HEAP_POOL", "");
    auto s1 = pool->allocate(&layout);
    auto s2 = pool->allocate(&layout);
    auto s3 = pool->allocate(&layout);
    DEBUG_ASSERT_TRUE(s1 && s2 && s3);
    auto* d1 = dynamic_cast<rhi::directx12::dx12_descriptor_set*>(s1.get());
    auto* d2 = dynamic_cast<rhi::directx12::dx12_descriptor_set*>(s2.get());
    auto* d3 = dynamic_cast<rhi::directx12::dx12_descriptor_set*>(s3.get());
    DEBUG_ASSERT_TRUE(d1 && d2 && d3);
    DEBUG_EXPECT_TRUE(d1->get_cbv_srv_uav_heap() != nullptr);
    DEBUG_EXPECT_TRUE(d1->get_cbv_srv_uav_heap() == d2->get_cbv_srv_uav_heap());
    DEBUG_EXPECT_TRUE(d2->get_cbv_srv_uav_heap() == d3->get_cbv_srv_uav_heap());
    const auto h1 = d1->get_cbv_srv_uav_gpu_handle().ptr;
    const auto h2 = d2->get_cbv_srv_uav_gpu_handle().ptr;
    const auto h3 = d3->get_cbv_srv_uav_gpu_handle().ptr;
    DEBUG_EXPECT_TRUE(h1 != h2 && h2 != h3 && h1 != h3);

    // 归还中间 set 后再次分配：复用同一共享堆（槽位来自空闲区，不新增堆）。
    const auto shared_heap = d1->get_cbv_srv_uav_heap();
    s2.reset();
    auto s4 = pool->allocate(&layout);
    DEBUG_ASSERT_TRUE(s4 != nullptr);
    auto* d4 = dynamic_cast<rhi::directx12::dx12_descriptor_set*>(s4.get());
    DEBUG_ASSERT_TRUE(d4 != nullptr);
    DEBUG_EXPECT_TRUE(d4->get_cbv_srv_uav_heap() == shared_heap);

    // 回退开关精确 "0"：每 set 独立堆（堆指针与共享堆不同，句柄位于堆首）。
    _putenv_s("MYLIB_RHI_DESC_HEAP_POOL", "0");
    auto s5 = pool->allocate(&layout);
    DEBUG_ASSERT_TRUE(s5 != nullptr);
    auto* d5 = dynamic_cast<rhi::directx12::dx12_descriptor_set*>(s5.get());
    DEBUG_ASSERT_TRUE(d5 != nullptr);
    DEBUG_EXPECT_TRUE(d5->get_cbv_srv_uav_heap() != nullptr);
    DEBUG_EXPECT_TRUE(d5->get_cbv_srv_uav_heap() != shared_heap);
    DEBUG_EXPECT_TRUE(d5->get_cbv_srv_uav_gpu_handle().ptr ==
                      d5->get_cbv_srv_uav_heap()->GetGPUDescriptorHandleForHeapStart().ptr);
    _putenv_s("MYLIB_RHI_DESC_HEAP_POOL", "");

    // 作用域逆序析构：先释放各 set，再销毁 layout 与 pool。
    s1.reset();
    s3.reset();
    s4.reset();
    s5.reset();
}

// ==============================================================================
// T18 残留修复测试：deferred 提交后、wait 之前的批内描述符集保活
// 覆盖：deferred + 池纪元清理 + 新建 set 分配（槽位不得被复用）+ wait 后槽位回收。
// 判据（确定性）：set 的 GPU 句柄 ptr 编码了 slab 槽偏移；同一 slab 内槽偏移不同则句柄不同。
//   1) deferred 批命中缓存 set S_A 后 pending；推进池纪元并做非批单算子 dispatch（清理旧纪元）；
//      再做一次新 set 分配：若 S_A 未被 ctx 钉住，其槽位会被复用 ⇒ 句柄相同，测试失败。
//   2) wait 成功后 S_A 引用释放；后续分配应依次回收 S_D 与 S_A 的槽位。
// ==============================================================================
DEBUG_TEST_F(dx12_compute_fixture, deferred_batch_descriptor_sets_pinned_until_wait) {
    auto* dx12_dev = dynamic_cast<rhi::directx12::dx12_device*>(device_.get());
    DEBUG_ASSERT_TRUE(dx12_dev != nullptr);
    if (!dx12_dev) return;

    _putenv_s("MYLIB_RHI_DESC_HEAP_POOL", "");
    _putenv_s("MYLIB_RHI_DESC_CACHE_LARGE", "");  // 缺省 4096，只需少量条目
    auto gen = std::make_shared<uint64_t>(1);
    dispatcher_->set_pool_linkage(
        []() {},
        []() {},
        []() -> size_t { return 0; },  // 有池联动且无退役 ⇒ 批尾保留描述符缓存
        [gen]() -> uint64_t { return *gen; });

    rhi::compute_shader_config config;
    config.shader_source = R"(
cbuffer Constants {
    uint count;
    uint value;
    uint pad0;
    uint pad1;
}

RWStructuredBuffer<float> Output : register(u0);

[numthreads(64, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    if (tid.x < count) Output[tid.x] = (float)value;
}
)";
    config.name = "t15_deferred_pin";
    DEBUG_ASSERT_TRUE(dispatcher_->set_shader(config));

    constexpr uint32_t kCount = 64;
    const rhi::compute_dispatch_dims dims{1, 1, 1};
    std::vector<std::unique_ptr<rhi::buffer>> buffers;
    buffers.reserve(8);
    auto add_buffer = [&]() -> int {
        buffers.push_back(device_->create_staging_buffer(
            kCount * sizeof(float), rhi::buffer_type::storage,
            rhi::staging_direction::bidirectional));
        DEBUG_ASSERT_TRUE(buffers.back() != nullptr);
        return static_cast<int>(buffers.size() - 1);
    };
    auto handle_of = [&]() -> uint64_t {
        auto* set = dynamic_cast<rhi::directx12::dx12_descriptor_set*>(
            dispatcher_->get_descriptor_set());
        DEBUG_ASSERT_TRUE(set != nullptr);
        if (!set) return 0;
        return set->get_cbv_srv_uav_gpu_handle().ptr;
    };
    auto record_one = [&](int idx, uint32_t value) -> bool {
        if (!dispatcher_->create_and_bind_descriptor_set({
                {0, rhi::descriptor_type::storage_buffer, 1, 0}})) {
            return false;
        }
        dispatcher_->bind_buffer(0, &buffers[idx]);
        dispatcher_->set_push_constants({kCount, value, 0u, 0u});
        return dispatcher_->dispatch(dims).is_valid();
    };
    auto single_dispatch = [&](int idx, uint32_t value) -> uint64_t {
        DEBUG_ASSERT_TRUE(record_one(idx, value));
        return handle_of();
    };

    // ---- 1) 同步批种入缓存条目 S_A：批尾无退役（DX12 + 池联动）⇒ 缓存保留 ----
    const int a = add_buffer();
    dispatcher_->begin_batch();
    DEBUG_ASSERT_TRUE(dispatcher_->is_batching());
    DEBUG_ASSERT_TRUE(record_one(a, 11u));
    auto seed = dispatcher_->end_batch_submit();
    DEBUG_ASSERT_TRUE(seed.is_valid());
    const uint64_t h_pin = handle_of();
    DEBUG_ASSERT_TRUE(h_pin != 0);

    // ---- 2) deferred 批命中同一缓存 set S_A，提交后 pending ----
    dispatcher_->begin_batch();
    DEBUG_ASSERT_TRUE(dispatcher_->is_batching());
    DEBUG_ASSERT_TRUE(record_one(a, 11u));
    auto def = dispatcher_->end_batch_submit_deferred();
    DEBUG_ASSERT_TRUE(def.result.is_valid());
    DEBUG_ASSERT_TRUE(def.token != rhi::k_deferred_invalid_token);
    DEBUG_ASSERT_TRUE(def.token != rhi::k_deferred_completed_token);
    DEBUG_ASSERT_TRUE(dispatcher_->is_deferred_pending());
    DEBUG_EXPECT_EQ(handle_of(), h_pin);

    // ---- 3) pending 中推进池纪元 + 两个新 set 分配 ----
    // 第一次单算子 dispatch：ensure 发现纪元变化，清掉旧纪元缓存条目（S_A 的缓存引用），
    // 分配 S_D；B.descriptor_set_ 改指 S_D 后，S_A 只剩 deferred ctx 的 entry.set 引用。
    *gen = 2;
    const int d = add_buffer();
    const uint64_t h_d = single_dispatch(d, 21u);
    DEBUG_ASSERT_TRUE(h_d != h_pin);
    DEBUG_ASSERT_TRUE(dispatcher_->is_deferred_pending());
    // 第二次分配：若 S_A 未被 ctx 钉住，其槽位已空闲并被复用 ⇒ h_e == h_pin（失败）。
    const int e = add_buffer();
    const uint64_t h_e = single_dispatch(e, 22u);
    DEBUG_EXPECT_TRUE(h_e != h_pin);
    DEBUG_ASSERT_TRUE(dispatcher_->is_deferred_pending());

    // ---- 4) wait 成功：ctx 释放，S_A 槽位可回收 ----
    auto wr = dispatcher_->wait_deferred(def.token);
    DEBUG_ASSERT_TRUE(wr.is_valid());
    DEBUG_ASSERT_TRUE(!dispatcher_->is_deferred_pending());

    // 当前空闲表顺序：S_D 槽在前（第二次单算子 ensure 改指 S_E 时归还），S_A 槽在后（wait 时归还）。
    const int f = add_buffer();
    const uint64_t h_f = single_dispatch(f, 23u);
    DEBUG_EXPECT_EQ(h_f, h_d);   // S_D 槽位被优先回收
    const int g = add_buffer();
    const uint64_t h_g = single_dispatch(g, 24u);
    DEBUG_EXPECT_EQ(h_g, h_pin); // wait 后 S_A 槽位可回收

    // GPU 输出校验：deferred 批已正确写入其目标缓冲（未被槽位复用覆盖）。
    std::vector<float> out(kCount, -1.0f);
    DEBUG_ASSERT_TRUE(device_->download_buffer_from_gpu(
        buffers[a].get(), out.data(), out.size() * sizeof(float)));
    for (uint32_t i = 0; i < kCount; ++i) {
        DEBUG_EXPECT_FLOAT_EQ(out[i], 11.0f, 1e-5f);
    }

    _putenv_s("MYLIB_RHI_DESC_HEAP_POOL", "");
    _putenv_s("MYLIB_RHI_DESC_CACHE_LARGE", "");
}

// ==============================================================================
// T18 残留修复测试：pending 期间描述符缓存“容量清空”不得复用批内 set 槽位
// 容量开关 MYLIB_RHI_DESC_CACHE_LARGE=0 ⇒ 256。先以同步批填满 256 个缓存条目，
// 再让 deferred 批命中其中一个 set S_pin。pending 期间用新 key 的单算子 dispatch
// 触发 capacity 清空（ensure 内 count>=256 ⇒ clear）。随后在 pending 期间多次分配新
// set：S_pin 的槽位不得出现；wait 之后继续分配，S_pin 槽位应可被回收。
// ==============================================================================
DEBUG_TEST_F(dx12_compute_fixture, deferred_batch_survives_capacity_clear) {
    auto* dx12_dev = dynamic_cast<rhi::directx12::dx12_device*>(device_.get());
    DEBUG_ASSERT_TRUE(dx12_dev != nullptr);
    if (!dx12_dev) return;

    _putenv_s("MYLIB_RHI_DESC_HEAP_POOL", "");
    _putenv_s("MYLIB_RHI_DESC_CACHE_LARGE", "0");  // DX12 容量回退 256
    auto gen = std::make_shared<uint64_t>(7);
    dispatcher_->set_pool_linkage(
        []() {},
        []() {},
        []() -> size_t { return 0; },
        [gen]() -> uint64_t { return *gen; });

    rhi::compute_shader_config config;
    config.shader_source = R"(
cbuffer Constants {
    uint count;
    uint value;
    uint pad0;
    uint pad1;
}

RWStructuredBuffer<float> Output : register(u0);

[numthreads(64, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    if (tid.x < count) Output[tid.x] = (float)value;
}
)";
    config.name = "t15_deferred_capacity";
    DEBUG_ASSERT_TRUE(dispatcher_->set_shader(config));

    constexpr uint32_t kCount = 64;
    constexpr int kCapacity = 256;
    const rhi::compute_dispatch_dims dims{1, 1, 1};
    std::vector<std::unique_ptr<rhi::buffer>> buffers;
    buffers.reserve(1200);
    auto add_buffer = [&]() -> int {
        buffers.push_back(device_->create_staging_buffer(
            kCount * sizeof(float), rhi::buffer_type::storage,
            rhi::staging_direction::bidirectional));
        DEBUG_ASSERT_TRUE(buffers.back() != nullptr);
        return static_cast<int>(buffers.size() - 1);
    };
    auto handle_of = [&]() -> uint64_t {
        auto* set = dynamic_cast<rhi::directx12::dx12_descriptor_set*>(
            dispatcher_->get_descriptor_set());
        DEBUG_ASSERT_TRUE(set != nullptr);
        if (!set) return 0;
        return set->get_cbv_srv_uav_gpu_handle().ptr;
    };
    auto record_one = [&](int idx, uint32_t value) -> bool {
        if (!dispatcher_->create_and_bind_descriptor_set({
                {0, rhi::descriptor_type::storage_buffer, 1, 0}})) {
            return false;
        }
        dispatcher_->bind_buffer(0, &buffers[idx]);
        dispatcher_->set_push_constants({kCount, value, 0u, 0u});
        return dispatcher_->dispatch(dims).is_valid();
    };
    auto single_dispatch = [&](int idx, uint32_t value) -> uint64_t {
        DEBUG_ASSERT_TRUE(record_one(idx, value));
        return handle_of();
    };

    // ---- 1) 一个同步批填满 256 个描述符缓存条目（每个 buffer 地址唯一 ⇒ key 唯一）----
    std::vector<int> fill_indices;
    fill_indices.reserve(kCapacity);
    for (int i = 0; i < kCapacity; ++i) fill_indices.push_back(add_buffer());
    dispatcher_->begin_batch();
    DEBUG_ASSERT_TRUE(dispatcher_->is_batching());
    for (int i = 0; i < kCapacity; ++i) {
        DEBUG_ASSERT_TRUE(record_one(fill_indices[i], static_cast<uint32_t>(i)));
    }
    auto fill_res = dispatcher_->end_batch_submit();
    DEBUG_ASSERT_TRUE(fill_res.is_valid());

    // ---- 2) deferred 批命中其中一个缓存 set（S_pin），提交后 pending ----
    const int pin_idx = fill_indices[7];
    dispatcher_->begin_batch();
    DEBUG_ASSERT_TRUE(dispatcher_->is_batching());
    DEBUG_ASSERT_TRUE(record_one(pin_idx, 55u));
    auto def = dispatcher_->end_batch_submit_deferred();
    DEBUG_ASSERT_TRUE(def.result.is_valid());
    DEBUG_ASSERT_TRUE(def.token != rhi::k_deferred_invalid_token);
    DEBUG_ASSERT_TRUE(dispatcher_->is_deferred_pending());
    const uint64_t h_pin = handle_of();
    DEBUG_ASSERT_TRUE(h_pin != 0);

    // ---- 3) 新 key 的单算子 dispatch 触发容量清空（同时丢掉 S_pin 的缓存引用）----
    const int trig = add_buffer();
    const uint64_t h_trig = single_dispatch(trig, 66u);
    DEBUG_EXPECT_TRUE(h_trig != h_pin);
    DEBUG_ASSERT_TRUE(dispatcher_->is_deferred_pending());

    // ---- 4) pending 期间持续分配：若 S_pin 未钉住则其槽位会在 ≤256 次内被复用 ----
    bool reused_while_pending = false;
    for (int i = 0; i < 320; ++i) {
        const int idx = add_buffer();
        const uint64_t h = single_dispatch(idx, static_cast<uint32_t>(100 + i));
        if (h == h_pin) reused_while_pending = true;
        DEBUG_ASSERT_TRUE(dispatcher_->is_deferred_pending());
    }
    DEBUG_EXPECT_FALSE(reused_while_pending);

    // ---- 5) wait 成功后 S_pin 槽位应重新出现在可分配集合中 ----
    auto wr = dispatcher_->wait_deferred(def.token);
    DEBUG_ASSERT_TRUE(wr.is_valid());
    DEBUG_ASSERT_TRUE(!dispatcher_->is_deferred_pending());
    bool reused_after_wait = false;
    for (int i = 0; i < 420 && !reused_after_wait; ++i) {
        const int idx = add_buffer();
        const uint64_t h = single_dispatch(idx, static_cast<uint32_t>(500 + i));
        if (h == h_pin) reused_after_wait = true;
    }
    DEBUG_EXPECT_TRUE(reused_after_wait);

    // deferred 批输出校验。
    std::vector<float> out(kCount, -1.0f);
    DEBUG_ASSERT_TRUE(device_->download_buffer_from_gpu(
        buffers[pin_idx].get(), out.data(), out.size() * sizeof(float)));
    for (uint32_t i = 0; i < kCount; ++i) {
        DEBUG_EXPECT_FLOAT_EQ(out[i], 55.0f, 1e-5f);
    }

    _putenv_s("MYLIB_RHI_DESC_HEAP_POOL", "");
    _putenv_s("MYLIB_RHI_DESC_CACHE_LARGE", "");
}

// ==============================================================================
// main: 使用 debug::test 框架运行（自动捕获崩溃并输出调用堆栈）
// ==============================================================================
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
