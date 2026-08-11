// test_gpu_backward_tiling.cpp - GPU backward tiling单元测试
#include "debug/test.hpp"
#include "AI/network/gpu/gpu_backward_dispatcher.h"
#include <vector>
#include <cmath>
#include <iostream>

using namespace AI::network;

DEBUG_TEST(GPU_Backward_Tiling, Conv2d_backward_basic) {
    // 1. 初始化
    gpu::gpu_device_manager device_mgr;
    auto init_result = device_mgr.initialize(gpu::gpu_backend_type::opengl);
    if (!init_result.ok()) {
        print(MES::_war, "<GPU_Backward_Test> GPU不可用，跳过测试");
        return;
    }
    
    gpu::gpu_backward_dispatcher dispatcher;
    if (!dispatcher.initialize(device_mgr)) {
        print(MES::_war, "<GPU_Backward_Test> dispatcher初始化失败，跳过测试");
        return;
    }
    
    // 2. 测试数据
    int batch = 1, in_ch = 3, out_ch = 16;
    int h = 32, w = 32, k = 3, s = 1, p = 1;
    int out_h = h, out_w = w;
    
    std::vector<float> input(batch * in_ch * h * w, 1.0f);
    std::vector<float> weights(out_ch * in_ch * k * k, 0.1f);
    std::vector<float> grad_output(batch * out_ch * out_h * out_w, 1.0f);
    
    std::vector<float> grad_input(input.size(), 0.0f);
    std::vector<float> grad_weights(weights.size(), 0.0f);
    std::vector<float> grad_bias(out_ch, 0.0f);
    
    // 3. 执行backward
    auto result = dispatcher.dispatch_conv2d_backward(
        input, weights, grad_output,
        grad_input, grad_weights, grad_bias,
        batch, in_ch, out_ch, h, w, k, s, p, out_h, out_w);
    
    DEBUG_EXPECT_TRUE(result.ok());
    
    // 4. 验证结果非零
    float grad_input_sum = 0.0f;
    for (auto v : grad_input) grad_input_sum += std::abs(v);
    DEBUG_EXPECT_GT(grad_input_sum, 0.0f);
    
    float grad_weights_sum = 0.0f;
    for (auto v : grad_weights) grad_weights_sum += std::abs(v);
    DEBUG_EXPECT_GT(grad_weights_sum, 0.0f);
    
    // 5. 打印统计
    auto& stats = dispatcher.get_stats();
    print(MES::_inf, "<GPU_Backward_Test> Conv2d backward统计:");
    print(MES::_inf, "<GPU_Backward_Test>   dispatches: {}", stats.total_dispatches);
    print(MES::_inf, "<GPU_Backward_Test>   tiles: {}", stats.total_tiles);
    print(MES::_inf, "<GPU_Backward_Test>   gpu_time: {:.2f} ms", stats.total_gpu_time_ms);
}

DEBUG_TEST(GPU_Backward_Tiling, MaxPool_backward_basic) {
    gpu::gpu_device_manager device_mgr;
    if (!device_mgr.initialize(gpu::gpu_backend_type::opengl).ok()) {
        print(MES::_war, "<GPU_Backward_Test> GPU不可用，跳过MaxPool测试");
        return;
    }
    
    gpu::gpu_backward_dispatcher dispatcher;
    if (!dispatcher.initialize(device_mgr)) return;
    
    int channels = 16, h = 64, w = 64;
    int pool_size = 2, stride = 2;
    int out_h = h / stride, out_w = w / stride;
    
    std::vector<float> input(channels * h * w);
    for (auto& v : input) v = static_cast<float>(rand()) / RAND_MAX;
    
    std::vector<float> grad_output(channels * out_h * out_w, 1.0f);
    std::vector<float> grad_input(input.size(), 0.0f);
    
    auto result = dispatcher.dispatch_maxpool_backward(
        input, grad_output, grad_input,
        channels, h, w, pool_size, stride, out_h, out_w);
    
    DEBUG_EXPECT_TRUE(result.ok());
    
    float sum = 0.0f;
    for (auto v : grad_input) sum += std::abs(v);
    DEBUG_EXPECT_GT(sum, 0.0f);
}

DEBUG_TEST(GPU_Backward_Tiling, Activation_backward_basic) {
    gpu::gpu_device_manager device_mgr;
    if (!device_mgr.initialize(gpu::gpu_backend_type::opengl).ok()) {
        print(MES::_war, "<GPU_Backward_Test> GPU不可用，跳过Activation测试");
        return;
    }
    
    gpu::gpu_backward_dispatcher dispatcher;
    if (!dispatcher.initialize(device_mgr)) return;
    
    int element_count = 1024 * 1024; // 1M元素
    std::vector<float> input(element_count);
    std::vector<float> grad_output(element_count, 1.0f);
    std::vector<float> grad_input(element_count, 0.0f);
    
    for (auto& v : input) v = static_cast<float>(rand()) / RAND_MAX;
    
    auto result = dispatcher.dispatch_activation_backward(
        input, grad_output, grad_input, element_count, 0, 0.01f); // ReLU
    
    DEBUG_EXPECT_TRUE(result.ok());
    
    float sum = 0.0f;
    for (auto v : grad_input) sum += std::abs(v);
    DEBUG_EXPECT_GT(sum, 0.0f);
}

DEBUG_TEST(GPU_Backward_Tiling, Large_image_no_TDR) {
    // 测试大图像不会触发TDR
    gpu::gpu_device_manager device_mgr;
    if (!device_mgr.initialize(gpu::gpu_backend_type::opengl).ok()) {
        print(MES::_war, "<GPU_Backward_Test> GPU不可用，跳过大图像测试");
        return;
    }
    
    gpu::gpu_backward_dispatcher dispatcher;
    if (!dispatcher.initialize(device_mgr)) return;
    
    // 1920x1080, 3通道
    int channels = 3, h = 1080, w = 1920;
    int pool_size = 2, stride = 2;
    int out_h = h / stride, out_w = w / stride;
    
    std::vector<float> input(channels * h * w);
    std::vector<float> grad_output(channels * out_h * out_w, 1.0f);
    std::vector<float> grad_input(input.size(), 0.0f);
    
    // 填充随机值
    for (auto& v : input) v = static_cast<float>(rand()) / RAND_MAX;
    
    auto result = dispatcher.dispatch_maxpool_backward(
        input, grad_output, grad_input,
        channels, h, w, pool_size, stride, out_h, out_w);
    
    // 应该成功，不应超时
    DEBUG_EXPECT_TRUE(result.ok());
    
    auto& stats = dispatcher.get_stats();
    print(MES::_inf, "<GPU_Backward_Test> 大图像测试统计:");
    print(MES::_inf, "<GPU_Backward_Test>   tiles: {}", stats.total_tiles);
    print(MES::_inf, "<GPU_Backward_Test>   gpu_time: {:.2f} ms", stats.total_gpu_time_ms);
}

DEBUG_TEST(GPU_Backward_Tiling, Elementwise_add_backward) {
    gpu::gpu_device_manager device_mgr;
    if (!device_mgr.initialize(gpu::gpu_backend_type::opengl).ok()) return;

    gpu::gpu_backward_dispatcher dispatcher;
    if (!dispatcher.initialize(device_mgr)) return;

    size_t element_count = 1024 * 256;
    std::vector<float> grad_output(element_count, 1.0f);
    std::vector<float> grad_a(element_count, 0.0f);
    std::vector<float> grad_b(element_count, 0.0f);

    auto result = dispatcher.dispatch_elementwise_add_backward(
        grad_output, grad_a, grad_b, element_count);

    DEBUG_EXPECT_TRUE(result.ok());

    // sum验证：grad_a和grad_b的sum应等于element_count
    float sum_a = 0.0f, sum_b = 0.0f;
    for (size_t i = 0; i < element_count; i++) {
        sum_a += grad_a[i];
        sum_b += grad_b[i];
    }
    DEBUG_EXPECT_FLOAT_EQ(sum_a, static_cast<float>(element_count), 1.0f);
    DEBUG_EXPECT_FLOAT_EQ(sum_b, static_cast<float>(element_count), 1.0f);
}

int main() {
    return debug::test::run_all_tests();
}
