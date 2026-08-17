// test_gpu_forward.cpp - GPU 前向传播验证
// 手写简单网络，对比 GPU forward vs CPU forward 数值

#include "debug/test.hpp"
#include "AI/network/Compatible/compatible_gpu_backend.h"
#include "AI/network/gpu/gpu_forward_dispatcher.h"
#include <cmath>
#include <vector>
#include <random>

using namespace AI::network;

// 简单 CPU conv2d forward（参考实现）
void cpu_conv2d_forward(
    const float* input, const float* weight, const float* bias, float* output,
    int IC, int OC, int IH, int IW, int K, int S, int P, int OH, int OW) {
    
    for (int oc = 0; oc < OC; oc++) {
        for (int oy = 0; oy < OH; oy++) {
            for (int ox = 0; ox < OW; ox++) {
                float sum = bias[oc];
                for (int ic = 0; ic < IC; ic++) {
                    for (int ky = 0; ky < K; ky++) {
                        for (int kx = 0; kx < K; kx++) {
                            int in_y = oy * S + ky - P;
                            int in_x = ox * S + kx - P;
                            if (in_y >= 0 && in_y < IH && in_x >= 0 && in_x < IW) {
                                float iv = input[(ic * IH + in_y) * IW + in_x];
                                float wv = weight[((oc * IC + ic) * K + ky) * K + kx];
                                sum += iv * wv;
                            }
                        }
                    }
                }
                output[(oc * OH + oy) * OW + ox] = sum;
            }
        }
    }
}

// 测试夹具
class gpu_forward_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        auto& gpu_mgr = compatible::compatible_gpu_manager::instance();
        if (!gpu_mgr.is_initialized()) {
            compatible::compatible_gpu_config cfg;
            cfg.preferred_backend = gpu::gpu_backend_type::opengl;
            cfg.auto_fallback = false;
            gpu_mgr.initialize(cfg);
        }
    }
};

// 测试1: 单层 conv forward GPU vs CPU
DEBUG_TEST_F(gpu_forward_fixture, conv2d_forward_simple) {
    print(MES::_inf, "<GPU_FWD> === 测试1: Conv2d Forward GPU vs CPU ===");
    
    auto& gpu_mgr = compatible::compatible_gpu_manager::instance();
    if (!gpu_mgr.is_initialized() || !gpu_mgr.is_gpu_available()) {
        print(MES::_war, "<GPU_FWD> GPU不可用，跳过");
        return;
    }
    
    gpu::gpu_forward_dispatcher fwd_dispatcher;
    if (!fwd_dispatcher.initialize(gpu_mgr.get_backend())) {
        print(MES::_war, "<GPU_FWD> forward dispatcher初始化失败");
        return;
    }
    
    // 参数
    int IC = 3, OC = 16, K = 3, S = 1, P = 1;
    int IH = 8, IW = 8;
    int OH = IH, OW = IW;
    
    // 初始化权重
    std::mt19937 rng(42);
    std::normal_distribution<float> dist(0.0f, 0.1f);
    
    std::vector<float> weight(OC * IC * K * K);
    for (auto& w : weight) w = dist(rng);
    
    std::vector<float> bias(OC);
    for (auto& b : bias) b = dist(rng);
    
    std::vector<float> input(IC * IH * IW);
    for (auto& v : input) v = dist(rng);
    
    // CPU forward
    std::vector<float> cpu_output(OC * OH * OW);
    cpu_conv2d_forward(input.data(), weight.data(), bias.data(), cpu_output.data(),
                      IC, OC, IH, IW, K, S, P, OH, OW);
    
    // GPU forward
    std::vector<float> gpu_output;
    auto r = fwd_dispatcher.dispatch_conv2d_forward(
        input, weight, bias, gpu_output,
        1, IC, OC, IH, IW, K, S, P, OH, OW);
    
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_EQ(gpu_output.size(), cpu_output.size());
    
    // 数值对比
    float max_diff = 0.0f;
    for (size_t i = 0; i < gpu_output.size(); ++i) {
        float diff = std::abs(gpu_output[i] - cpu_output[i]);
        if (diff > max_diff) max_diff = diff;
    }
    
    print(MES::_inf, "<GPU_FWD> max_diff={:.6f}", max_diff);
    DEBUG_EXPECT_TRUE(max_diff < 1e-4f);
    
    print(MES::_inf, "<GPU_FWD> Conv2d Forward 测试通过!");
}

// 测试2: 多层网络 forward
DEBUG_TEST_F(gpu_forward_fixture, multi_layer_forward) {
    print(MES::_inf, "<GPU_FWD> === 测试2: 多层 Conv Forward ===");
    
    auto& gpu_mgr = compatible::compatible_gpu_manager::instance();
    if (!gpu_mgr.is_initialized() || !gpu_mgr.is_gpu_available()) {
        print(MES::_war, "<GPU_FWD> GPU不可用，跳过");
        return;
    }
    
    gpu::gpu_forward_dispatcher fwd_dispatcher;
    if (!fwd_dispatcher.initialize(gpu_mgr.get_backend())) {
        print(MES::_war, "<GPU_FWD> forward dispatcher初始化失败");
        return;
    }
    
    std::mt19937 rng(42);
    std::normal_distribution<float> dist(0.0f, 0.1f);
    
    // 2 层 conv: [3,8,8] -> [16,8,8] -> [32,8,8]
    int IC1 = 3, OC1 = 16, K = 3, S = 1, P = 1;
    int H = 8, W = 8;
    int IC2 = 16, OC2 = 32;
    
    std::vector<float> w1(OC1 * IC1 * K * K), b1(OC1);
    for (auto& w : w1) w = dist(rng);
    for (auto& b : b1) b = dist(rng);
    
    std::vector<float> w2(OC2 * IC2 * K * K), b2(OC2);
    for (auto& w : w2) w = dist(rng);
    for (auto& b : b2) b = dist(rng);
    
    std::vector<float> input(IC1 * H * W);
    for (auto& v : input) v = dist(rng);
    
    // GPU: layer1
    std::vector<float> hidden;
    auto r1 = fwd_dispatcher.dispatch_conv2d_forward(
        input, w1, b1, hidden, 1, IC1, OC1, H, W, K, S, P, H, W);
    DEBUG_EXPECT_TRUE(r1.ok());
    
    // ReLU（CPU 实现，后续 GPU 化）
    for (auto& v : hidden) v = std::max(0.0f, v);
    
    // GPU: layer2
    std::vector<float> output;
    auto r2 = fwd_dispatcher.dispatch_conv2d_forward(
        hidden, w2, b2, output, 1, IC2, OC2, H, W, K, S, P, H, W);
    DEBUG_EXPECT_TRUE(r2.ok());
    
    // CPU 对比
    std::vector<float> cpu_hidden(OC1 * H * W);
    cpu_conv2d_forward(input.data(), w1.data(), b1.data(), cpu_hidden.data(),
                      IC1, OC1, H, W, K, S, P, H, W);
    for (auto& v : cpu_hidden) v = std::max(0.0f, v);
    
    std::vector<float> cpu_output(OC2 * H * W);
    cpu_conv2d_forward(cpu_hidden.data(), w2.data(), b2.data(), cpu_output.data(),
                      IC2, OC2, H, W, K, S, P, H, W);
    
    float max_diff = 0.0f;
    for (size_t i = 0; i < output.size(); ++i) {
        float diff = std::abs(output[i] - cpu_output[i]);
        if (diff > max_diff) max_diff = diff;
    }
    
    print(MES::_inf, "<GPU_FWD> 多层 max_diff={:.6f}", max_diff);
    DEBUG_EXPECT_TRUE(max_diff < 1e-4f);
    
    print(MES::_inf, "<GPU_FWD> 多层 Forward 测试通过!");
}

int main() {
    debug::test::run_all_tests();
    return 0;
}
