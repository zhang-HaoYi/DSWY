// test_shader_individual.cpp - 逐个测试每个着色器
// 先用最简单着色器验证RHI管线，再逐个测backward着色器
#include "AI/network/gpu/gpu_backend.h"
#include "AI/network/gpu/shaders/shader_registry.h"
#include "debug/test.hpp"
#include <vector>
#include <cmath>
#include <iostream>
#include <numeric>

using namespace AI::network;
using namespace AI::network::gpu::shaders;

// 简单的"乘2"着色器验证RHI管线是否正常
// 【约束】uniform 必须命名为 push_constant_1_N，且全部为 int 类型
static const char* SIMPLE_DOUBLE_SHADER = R"(
#version 430
layout(local_size_x = 256) in;
layout(std430, binding = 0) buffer InBuf { float data_in[]; };
layout(std430, binding = 1) buffer OutBuf { float data_out[]; };
uniform int push_constant_1_0; // count
void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx >= uint(push_constant_1_0)) return;
    data_out[idx] = data_in[idx] * 2.0;
}
)";

// 通过RHI dispatch一个着色器并读回结果
static bool test_shader_dispatch(
    gpu::gpu_device_manager& device_mgr,
    rhi::compute_shader_dispatcher& dispatcher,
    const std::string& shader_source,
    const std::string& name,
    const std::vector<uint32_t>& push_constants,
    const std::vector<rhi::descriptor_binding>& bindings,
    std::vector<gpu::gpu_tensor*>& buffers,
    uint32_t group_x, uint32_t group_y, uint32_t group_z,
    int local_x = 256, int local_y = 1, int local_z = 1)
{
    rhi::compute_shader_config config;
    config.shader_source = shader_source;
    config.entry_point = "main";
    config.local_size_x = local_x;
    config.local_size_y = local_y;
    config.local_size_z = local_z;
    config.name = name;
    config.push_constants = push_constants;

    if (!dispatcher.set_shader(config)) {
        print(MES::_err, "<ShaderTest> set_shader失败: {}", name);
        return false;
    }

    if (!dispatcher.create_and_bind_descriptor_set(bindings)) {
        print(MES::_err, "<ShaderTest> descriptor_set失败: {}", name);
        return false;
    }

    for (size_t i = 0; i < buffers.size() && i < bindings.size(); i++) {
        dispatcher.bind_buffer(static_cast<uint32_t>(i), &buffers[i]->buffer);
    }

    dispatcher.set_push_constants(push_constants);

    rhi::compute_dispatch_dims dims;
    dims.group_count_x = group_x;
    dims.group_count_y = group_y;
    dims.group_count_z = group_z;

    auto result = dispatcher.dispatch(dims);
    if (!result.is_valid()) {
        print(MES::_err, "<ShaderTest> dispatch失败: {} - {}", name, result.error_message);
        return false;
    }
    return true;
}

// ==================== 测试1: 最简单的着色器（乘2） ====================
DEBUG_TEST(Shader_Individual, 01_simple_double) {
    print(MES::_inf, "<ShaderTest> === 测试1: 简单乘2着色器 ===");

    gpu::gpu_device_manager device_mgr;
    auto r = device_mgr.initialize(gpu::gpu_backend_type::opengl);
    if (!r.ok()) { print(MES::_war, "<ShaderTest> GPU不可用"); return; }

    rhi::compute_shader_dispatcher dispatcher;
    if (!dispatcher.initialize(device_mgr.get_device_shared())) {
        print(MES::_err, "<ShaderTest> dispatcher初始化失败");
        return;
    }

    const int N = 1024;
    std::vector<float> input_data(N);
    std::iota(input_data.begin(), input_data.end(), 1.0f);

    auto input_buf = device_mgr.create_buffer(N);
    input_buf.host_data = input_data;
    device_mgr.upload_to_gpu(input_buf);

    auto output_buf = device_mgr.create_buffer(N);

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };

    std::vector<gpu::gpu_tensor*> bufs = {&input_buf, &output_buf};
    bool ok = test_shader_dispatch(device_mgr, dispatcher,
        SIMPLE_DOUBLE_SHADER, "simple_double",
        {static_cast<uint32_t>(N)}, bindings, bufs,
        (N + 255) / 256, 1, 1);

    DEBUG_EXPECT_TRUE(ok);

    if (ok) {
        device_mgr.download_from_gpu(output_buf);
        float sum = 0;
        for (int i = 0; i < N; i++) sum += output_buf.host_data[i];
        float expected_sum = (1.0f + N) * N;
        print(MES::_inf, "<ShaderTest>   output[0]={} (期望2.0)", output_buf.host_data[0]);
        print(MES::_inf, "<ShaderTest>   output[1]={} (期望4.0)", output_buf.host_data[1]);
        print(MES::_inf, "<ShaderTest>   sum={} (期望{})", sum, expected_sum);
        DEBUG_EXPECT_FLOAT_EQ(sum, expected_sum, 1.0f);
    }
}

// ==================== 测试2: COPY_TENSOR ====================
DEBUG_TEST(Shader_Individual, 02_copy_tensor) {
    print(MES::_inf, "<ShaderTest> === 测试2: COPY_TENSOR ===");

    gpu::gpu_device_manager device_mgr;
    if (!device_mgr.initialize(gpu::gpu_backend_type::opengl).ok()) return;

    rhi::compute_shader_dispatcher dispatcher;
    dispatcher.initialize(device_mgr.get_device_shared());

    const int N = 4096;
    std::vector<float> src_data(N, 3.14f);

    auto src_buf = device_mgr.create_buffer(N);
    src_buf.host_data = src_data;
    device_mgr.upload_to_gpu(src_buf);

    auto dst_buf = device_mgr.create_buffer(N);

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };

    std::vector<gpu::gpu_tensor*> bufs = {&src_buf, &dst_buf};
    bool ok = test_shader_dispatch(device_mgr, dispatcher,
        get_copy_tensor_shader(), "copy_tensor",
        {static_cast<uint32_t>(N)}, bindings, bufs,
        (N + 255) / 256, 1, 1);

    DEBUG_EXPECT_TRUE(ok);

    if (ok) {
        device_mgr.download_from_gpu(dst_buf);
        float sum = 0;
        for (auto v : dst_buf.host_data) sum += v;
        print(MES::_inf, "<ShaderTest>   sum={} (期望{})", sum, N * 3.14f);
        DEBUG_EXPECT_FLOAT_EQ(sum, N * 3.14f, 1.0f);
    }
}

// ==================== 测试3: ACTIVATION_BACKWARD (ReLU6) ====================
DEBUG_TEST(Shader_Individual, 03_activation_backward_relu) {
    print(MES::_inf, "<ShaderTest> === 测试3: ACTIVATION_BACKWARD (ReLU6) ===");

    gpu::gpu_device_manager device_mgr;
    if (!device_mgr.initialize(gpu::gpu_backend_type::opengl).ok()) return;

    rhi::compute_shader_dispatcher dispatcher;
    dispatcher.initialize(device_mgr.get_device_shared());

    const int N = 4096;
    std::vector<float> input_data(N);
    std::vector<float> grad_output_data(N, 1.0f);
    // 输入范围 [-2048, 2047]，覆盖 ReLU6 的 (0,6) 激活区与 y>=6 饱和区
    for (int i = 0; i < N; i++) input_data[i] = (float)(i - N / 2);

    auto input_buf = device_mgr.create_buffer(N);
    input_buf.host_data = input_data;
    device_mgr.upload_to_gpu(input_buf);

    auto grad_out_buf = device_mgr.create_buffer(N);
    grad_out_buf.host_data = grad_output_data;
    device_mgr.upload_to_gpu(grad_out_buf);

    auto grad_in_buf = device_mgr.create_buffer(N);

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };

    uint32_t alpha_bits;
    float alpha = 0.01f;
    std::memcpy(&alpha_bits, &alpha, sizeof(float));

    // act_type=0 (ReLU6)
    std::vector<gpu::gpu_tensor*> bufs = {&input_buf, &grad_out_buf, &grad_in_buf};
    bool ok = test_shader_dispatch(device_mgr, dispatcher,
        get_activation_backward_shader(), "activation_backward_relu",
        {static_cast<uint32_t>(N), 0u, alpha_bits, 0u},
        bindings, bufs,
        (N + 255) / 256, 1, 1);

    DEBUG_EXPECT_TRUE(ok);

    if (ok) {
        device_mgr.download_from_gpu(grad_in_buf);
        float active_sum = 0, sat_sum = 0, neg_sum = 0;
        int active_count = 0, sat_count = 0, neg_count = 0;
        for (int i = 0; i < N; i++) {
            float v = input_data[i];
            if (v > 0.0f && v < 6.0f) {  // ReLU6 激活区：导数=1
                active_sum += grad_in_buf.host_data[i];
                active_count++;
            } else if (v >= 6.0f) {  // ReLU6 饱和区（y>=6）：导数=0
                sat_sum += grad_in_buf.host_data[i];
                sat_count++;
            } else {  // 负半区：导数=0
                neg_sum += grad_in_buf.host_data[i];
                neg_count++;
            }
        }
        print(MES::_inf, "<ShaderTest>   激活区(0,6): count={}, avg={}", active_count,
            active_count > 0 ? active_sum / active_count : 0.0f);
        print(MES::_inf, "<ShaderTest>   饱和区(>=6): count={}, avg={}", sat_count,
            sat_count > 0 ? sat_sum / sat_count : 0.0f);
        print(MES::_inf, "<ShaderTest>   负半区(<0): count={}, avg={}", neg_count,
            neg_count > 0 ? neg_sum / neg_count : 0.0f);
        if (active_count > 0)
            DEBUG_EXPECT_FLOAT_EQ(active_sum / active_count, 1.0f, 0.01f);
        if (sat_count > 0)
            DEBUG_EXPECT_FLOAT_EQ(sat_sum / sat_count, 0.0f, 0.01f);
        if (neg_count > 0)
            DEBUG_EXPECT_FLOAT_EQ(neg_sum / neg_count, 0.0f, 0.01f);
    }
}

// ==================== 测试4: MAXPOOL_BACKWARD ====================
DEBUG_TEST(Shader_Individual, 04_maxpool_backward) {
    print(MES::_inf, "<ShaderTest> === 测试4: MAXPOOL_BACKWARD ===");

    gpu::gpu_device_manager device_mgr;
    if (!device_mgr.initialize(gpu::gpu_backend_type::opengl).ok()) return;

    rhi::compute_shader_dispatcher dispatcher;
    dispatcher.initialize(device_mgr.get_device_shared());

    const int C = 1, H = 8, W = 8, PS = 2, S = 2;
    const int OH = H / S, OW = W / S;
    const int in_size = C * H * W;
    const int out_size = C * OH * OW;

    std::vector<float> input_data(in_size);
    for (int i = 0; i < in_size; i++) input_data[i] = (float)i;

    std::vector<float> grad_output_data(out_size, 1.0f);

    auto input_buf = device_mgr.create_buffer(in_size);
    input_buf.host_data = input_data;
    device_mgr.upload_to_gpu(input_buf);

    auto grad_out_buf = device_mgr.create_buffer(out_size);
    grad_out_buf.host_data = grad_output_data;
    device_mgr.upload_to_gpu(grad_out_buf);

    auto grad_in_buf = device_mgr.create_buffer(in_size);

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };

    // stride=2 == pool_size，不重叠，无竞争
    std::vector<gpu::gpu_tensor*> bufs = {&input_buf, &grad_out_buf, &grad_in_buf};
    bool ok = test_shader_dispatch(device_mgr, dispatcher,
        get_pool_backward_shader(true), "maxpool_backward",
        {static_cast<uint32_t>(C), static_cast<uint32_t>(H), static_cast<uint32_t>(W),
         static_cast<uint32_t>(PS), static_cast<uint32_t>(S),
         static_cast<uint32_t>(OH), static_cast<uint32_t>(OW),
         static_cast<uint32_t>(in_size)},
        bindings, bufs,
        (OW + 15) / 16, (OH + 15) / 16, C,
        16, 16);

    DEBUG_EXPECT_TRUE(ok);

    if (ok) {
        device_mgr.download_from_gpu(grad_in_buf);
        float sum = 0;
        int nonzero = 0;
        for (auto v : grad_in_buf.host_data) {
            sum += std::abs(v);
            if (std::abs(v) > 0.001f) nonzero++;
        }
        print(MES::_inf, "<ShaderTest>   |grad_in| sum={}, nonzero={}/{}", sum, nonzero, in_size);
        DEBUG_EXPECT_GT(sum, 0.0f);
    }
}

// ==================== 测试5: CONV2D_BACKWARD (mode=0, grad_input) ====================
DEBUG_TEST(Shader_Individual, 05_conv2d_backward_grad_input) {
    print(MES::_inf, "<ShaderTest> === 测试5: CONV2D_BACKWARD (grad_input) ===");

    gpu::gpu_device_manager device_mgr;
    if (!device_mgr.initialize(gpu::gpu_backend_type::opengl).ok()) return;

    rhi::compute_shader_dispatcher dispatcher;
    dispatcher.initialize(device_mgr.get_device_shared());

    const int B = 1, IC = 1, OC = 1, H = 4, W = 4, K = 3, S = 1, P = 1;
    const int OH = H, OW = W;

    std::vector<float> input_data(B * IC * H * W, 1.0f);
    std::vector<float> weights_data(OC * IC * K * K, 0.5f);
    std::vector<float> grad_output_data(B * OC * OH * OW, 1.0f);

    auto input_buf = device_mgr.create_buffer(input_data.size());
    input_buf.host_data = input_data;
    device_mgr.upload_to_gpu(input_buf);

    auto weights_buf = device_mgr.create_buffer(weights_data.size());
    weights_buf.host_data = weights_data;
    device_mgr.upload_to_gpu(weights_buf);

    auto grad_out_buf = device_mgr.create_buffer(grad_output_data.size());
    grad_out_buf.host_data = grad_output_data;
    device_mgr.upload_to_gpu(grad_out_buf);

    auto grad_in_buf = device_mgr.create_buffer(input_data.size());
    auto grad_w_buf = device_mgr.create_buffer(weights_data.size());
    auto grad_b_buf = device_mgr.create_buffer(OC);

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {3, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {4, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {5, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };

    std::vector<gpu::gpu_tensor*> bufs = {
        &input_buf, &weights_buf, &grad_out_buf,
        &grad_in_buf, &grad_w_buf, &grad_b_buf};

    bool ok = test_shader_dispatch(device_mgr, dispatcher,
        get_conv2d_backward_shader(), "conv2d_backward_gi",
        {B, IC, OC, (uint32_t)H, (uint32_t)W, (uint32_t)K, (uint32_t)S, (uint32_t)P,
         (uint32_t)OH, (uint32_t)OW, 0u},
        bindings, bufs,
        (W + 15) / 16, (H + 15) / 16, IC,
        16, 16);

    DEBUG_EXPECT_TRUE(ok);

    if (ok) {
        device_mgr.download_from_gpu(grad_in_buf);
        float sum = 0;
        for (auto v : grad_in_buf.host_data) sum += std::abs(v);
        print(MES::_inf, "<ShaderTest>   |grad_input| sum={} (期望>0)", sum);
        DEBUG_EXPECT_GT(sum, 0.0f);
    }
}

// ==================== 测试6: CONV2D_BACKWARD (mode=2, grad_bias) ====================
DEBUG_TEST(Shader_Individual, 06_conv2d_backward_grad_bias) {
    print(MES::_inf, "<ShaderTest> === 测试6: CONV2D_BACKWARD (grad_bias) ===");

    gpu::gpu_device_manager device_mgr;
    if (!device_mgr.initialize(gpu::gpu_backend_type::opengl).ok()) return;

    rhi::compute_shader_dispatcher dispatcher;
    dispatcher.initialize(device_mgr.get_device_shared());

    const int B = 1, IC = 1, OC = 4, H = 4, W = 4, K = 3, S = 1, P = 1;
    const int OH = H, OW = W;

    std::vector<float> input_data(B * IC * H * W, 1.0f);
    std::vector<float> weights_data(OC * IC * K * K, 0.5f);
    std::vector<float> grad_output_data(B * OC * OH * OW, 1.0f);

    auto input_buf = device_mgr.create_buffer(input_data.size());
    input_buf.host_data = input_data;
    device_mgr.upload_to_gpu(input_buf);

    auto weights_buf = device_mgr.create_buffer(weights_data.size());
    weights_buf.host_data = weights_data;
    device_mgr.upload_to_gpu(weights_buf);

    auto grad_out_buf = device_mgr.create_buffer(grad_output_data.size());
    grad_out_buf.host_data = grad_output_data;
    device_mgr.upload_to_gpu(grad_out_buf);

    auto grad_in_buf = device_mgr.create_buffer(input_data.size());
    auto grad_w_buf = device_mgr.create_buffer(weights_data.size());
    auto grad_b_buf = device_mgr.create_buffer(OC);

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {3, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {4, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {5, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };

    // mode=2: grad_bias
    std::vector<gpu::gpu_tensor*> bufs = {
        &input_buf, &weights_buf, &grad_out_buf,
        &grad_in_buf, &grad_w_buf, &grad_b_buf};

    bool ok = test_shader_dispatch(device_mgr, dispatcher,
        get_conv2d_backward_shader(), "conv2d_backward_gb",
        {B, IC, OC, (uint32_t)H, (uint32_t)W, (uint32_t)K, (uint32_t)S, (uint32_t)P,
         (uint32_t)OH, (uint32_t)OW, 2u},
        bindings, bufs,
        (OC + 255) / 256, 1, 1);

    DEBUG_EXPECT_TRUE(ok);

    if (ok) {
        device_mgr.download_from_gpu(grad_b_buf);
        print(MES::_inf, "<ShaderTest>   grad_bias = [{}, {}, {}, {}]",
            grad_b_buf.host_data[0], grad_b_buf.host_data[1],
            grad_b_buf.host_data[2], grad_b_buf.host_data[3]);
        float sum = 0;
        for (auto v : grad_b_buf.host_data) sum += std::abs(v);
        DEBUG_EXPECT_GT(sum, 0.0f);
    }
}

int main() {
    return debug::test::run_all_tests();
}
