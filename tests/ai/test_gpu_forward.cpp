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

// 测试3: GPU 常驻链路 — 中间层不下载，数据全程留在 GPU
DEBUG_TEST_F(gpu_forward_fixture, gpu_resident_pipeline) {
    print(MES::_inf, "<GPU_FWD> === 测试3: GPU 常驻链路 ===");
    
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
    
    // 网络: [3,8,8] -> conv(16) -> ReLU -> conv(32) -> ReLU -> [32,8,8]
    int IC1 = 3, OC1 = 16, K = 3, S = 1, P = 1, H = 8, W = 8;
    int IC2 = 16, OC2 = 32;
    
    std::vector<float> w1(OC1 * IC1 * K * K), b1(OC1);
    for (auto& v : w1) v = dist(rng);
    for (auto& v : b1) v = dist(rng);
    
    std::vector<float> w2(OC2 * IC2 * K * K), b2(OC2);
    for (auto& v : w2) v = dist(rng);
    for (auto& v : b2) v = dist(rng);
    
    std::vector<float> input(IC1 * H * W);
    for (auto& v : input) v = dist(rng);
    
    // --- GPU 常驻路径：只上传1次输入 + 2组权重，只下载1次输出 ---
    auto gpu_input = fwd_dispatcher.upload_tensor(input);
    DEBUG_EXPECT_TRUE(gpu_input.ok());
    
    auto gpu_w1 = fwd_dispatcher.upload_weights_persistent(w1);
    auto gpu_b1 = fwd_dispatcher.upload_tensor(b1);
    auto gpu_w2 = fwd_dispatcher.upload_weights_persistent(w2);
    auto gpu_b2 = fwd_dispatcher.upload_tensor(b2);
    
    // Layer 1: conv + ReLU（全程 GPU）
    auto gpu_hidden = fwd_dispatcher.dispatch_conv2d_forward_gpu(
        gpu_input.value(), gpu_w1.value(), gpu_b1.value(),
        1, IC1, OC1, H, W, K, S, P, H, W);
    DEBUG_EXPECT_TRUE(gpu_hidden.ok());
    
    auto act1 = fwd_dispatcher.dispatch_activation_gpu(gpu_hidden.value(), 0);  // ReLU
    DEBUG_EXPECT_TRUE(act1.ok());
    
    // Layer 2: conv + ReLU（全程 GPU）
    auto gpu_output = fwd_dispatcher.dispatch_conv2d_forward_gpu(
        gpu_hidden.value(), gpu_w2.value(), gpu_b2.value(),
        1, IC2, OC2, H, W, K, S, P, H, W);
    DEBUG_EXPECT_TRUE(gpu_output.ok());
    
    auto act2 = fwd_dispatcher.dispatch_activation_gpu(gpu_output.value(), 0);  // ReLU
    DEBUG_EXPECT_TRUE(act2.ok());
    
    // 只在最后下载1次
    std::vector<float> gpu_result;
    auto dl = fwd_dispatcher.download_tensor(gpu_output.value(), gpu_result);
    DEBUG_EXPECT_TRUE(dl.ok());
    
    // --- CPU 参考路径 ---
    std::vector<float> cpu_hidden(OC1 * H * W);
    cpu_conv2d_forward(input.data(), w1.data(), b1.data(), cpu_hidden.data(),
                      IC1, OC1, H, W, K, S, P, H, W);
    for (auto& v : cpu_hidden) v = std::max(0.0f, v);
    
    std::vector<float> cpu_output(OC2 * H * W);
    cpu_conv2d_forward(cpu_hidden.data(), w2.data(), b2.data(), cpu_output.data(),
                      IC2, OC2, H, W, K, S, P, H, W);
    for (auto& v : cpu_output) v = std::max(0.0f, v);
    
    // 数值对比
    float max_diff = 0.0f;
    for (size_t i = 0; i < gpu_result.size(); ++i) {
        float diff = std::abs(gpu_result[i] - cpu_output[i]);
        if (diff > max_diff) max_diff = diff;
    }
    
    print(MES::_inf, "<GPU_FWD> GPU常驻链路 max_diff={:.6f}", max_diff);
    DEBUG_EXPECT_TRUE(max_diff < 1e-4f);
    
    // 统计
    print(MES::_inf, "<GPU_FWD> GPU dispatches: {}", fwd_dispatcher.get_stats().total_dispatches);
    print(MES::_inf, "<GPU_FWD> CPU fallbacks: {}", fwd_dispatcher.get_stats().cpu_fallbacks);
    print(MES::_inf, "<GPU_FWD> GPU 常驻链路 测试通过!");
}

// 测试4: MaxPool + Concat GPU forward
DEBUG_TEST_F(gpu_forward_fixture, pool_concat_forward) {
    print(MES::_inf, "<GPU_FWD> === 测试4: MaxPool + Concat GPU ===");
    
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
    
    int C = 8, H = 8, W = 8;
    int pool_k = 2, pool_s = 2;
    int out_h = H / pool_s, out_w = W / pool_s;
    
    // 输入
    std::vector<float> input(C * H * W);
    for (auto& v : input) v = dist(rng);
    
    // CPU 参考: maxpool
    std::vector<float> cpu_pooled(C * out_h * out_w);
    for (int c = 0; c < C; c++) {
        for (int oy = 0; oy < out_h; oy++) {
            for (int ox = 0; ox < out_w; ox++) {
                float maxv = -1e30f;
                for (int ky = 0; ky < pool_k; ky++) {
                    for (int kx = 0; kx < pool_k; kx++) {
                        float v = input[(c * H + oy * pool_s + ky) * W + ox * pool_s + kx];
                        maxv = std::max(maxv, v);
                    }
                }
                cpu_pooled[(c * out_h + oy) * out_w + ox] = maxv;
            }
        }
    }
    
    // CPU 参考: concat(pooled, pooled) → [2C, out_h, out_w]
    std::vector<float> cpu_concat(2 * C * out_h * out_w);
    std::copy(cpu_pooled.begin(), cpu_pooled.end(), cpu_concat.begin());
    std::copy(cpu_pooled.begin(), cpu_pooled.end(), cpu_concat.begin() + C * out_h * out_w);
    
    // GPU 路径
    auto gpu_input = fwd_dispatcher.upload_tensor(input);
    DEBUG_EXPECT_TRUE(gpu_input.ok());
    
    auto gpu_pooled = fwd_dispatcher.dispatch_maxpool_forward_gpu(
        gpu_input.value(), C, H, W, pool_k, pool_s, out_h, out_w);
    DEBUG_EXPECT_TRUE(gpu_pooled.ok());
    
    auto gpu_concat = fwd_dispatcher.dispatch_concat2_forward_gpu(
        gpu_pooled.value(), C, gpu_pooled.value(), C, out_h, out_w);
    DEBUG_EXPECT_TRUE(gpu_concat.ok());
    
    std::vector<float> gpu_result;
    auto dl = fwd_dispatcher.download_tensor(gpu_concat.value(), gpu_result);
    DEBUG_EXPECT_TRUE(dl.ok());
    
    // 对比
    float max_diff = 0.0f;
    for (size_t i = 0; i < gpu_result.size(); ++i) {
        float diff = std::abs(gpu_result[i] - cpu_concat[i]);
        if (diff > max_diff) max_diff = diff;
    }
    
    print(MES::_inf, "<GPU_FWD> MaxPool+Concat max_diff={:.6f}", max_diff);
    DEBUG_EXPECT_TRUE(max_diff < 1e-4f);
    
    print(MES::_inf, "<GPU_FWD> MaxPool+Concat 测试通过!");
}

// 测试5: Upsample GPU forward
DEBUG_TEST_F(gpu_forward_fixture, upsample_forward) {
    print(MES::_inf, "<GPU_FWD> === 测试5: Upsample GPU ===");
    
    auto& gpu_mgr = compatible::compatible_gpu_manager::instance();
    if (!gpu_mgr.is_initialized() || !gpu_mgr.is_gpu_available()) return;
    
    gpu::gpu_forward_dispatcher fwd_dispatcher;
    if (!fwd_dispatcher.initialize(gpu_mgr.get_backend())) return;
    
    std::mt19937 rng(42);
    std::normal_distribution<float> dist(0.0f, 0.1f);
    
    int C = 16, IH = 4, IW = 4, scale = 2;
    int OH = IH * scale, OW = IW * scale;
    
    std::vector<float> input(C * IH * IW);
    for (auto& v : input) v = dist(rng);
    
    // CPU 参考：最近邻插值
    std::vector<float> cpu_output(C * OH * OW);
    for (int c = 0; c < C; c++) {
        for (int oy = 0; oy < OH; oy++) {
            for (int ox = 0; ox < OW; ox++) {
                cpu_output[(c * OH + oy) * OW + ox] = input[(c * IH + oy / scale) * IW + ox / scale];
            }
        }
    }
    
    auto gpu_input = fwd_dispatcher.upload_tensor(input);
    DEBUG_EXPECT_TRUE(gpu_input.ok());
    
    auto gpu_output = fwd_dispatcher.dispatch_upsample_forward_gpu(
        gpu_input.value(), C, IH, IW, OH, OW, scale);
    DEBUG_EXPECT_TRUE(gpu_output.ok());
    
    std::vector<float> gpu_result;
    auto dl = fwd_dispatcher.download_tensor(gpu_output.value(), gpu_result);
    DEBUG_EXPECT_TRUE(dl.ok());
    
    float max_diff = 0.0f;
    for (size_t i = 0; i < gpu_result.size(); ++i) {
        max_diff = std::max(max_diff, std::abs(gpu_result[i] - cpu_output[i]));
    }
    
    print(MES::_inf, "<GPU_FWD> Upsample max_diff={:.6f}", max_diff);
    DEBUG_EXPECT_TRUE(max_diff < 1e-4f);
    print(MES::_inf, "<GPU_FWD> Upsample 测试通过!");
}

// 测试6: 模拟 YOLOv8 neck — upsample+concat+conv（全程 GPU 常驻）
DEBUG_TEST_F(gpu_forward_fixture, yolov8_neck_simulation) {
    print(MES::_inf, "<GPU_FWD> === 测试6: YOLOv8 Neck 模拟 ===");
    
    auto& gpu_mgr = compatible::compatible_gpu_manager::instance();
    if (!gpu_mgr.is_initialized() || !gpu_mgr.is_gpu_available()) return;
    
    gpu::gpu_forward_dispatcher fwd_dispatcher;
    if (!fwd_dispatcher.initialize(gpu_mgr.get_backend())) return;
    
    std::mt19937 rng(42);
    std::normal_distribution<float> dist(0.0f, 0.1f);
    
    // Neck: feature_p3(32,8,8) + feature_p4(64,4,4) → upsample p4 → concat → conv(32)
    int C_p3 = 32, H = 8, W = 8;
    int C_p4 = 64, H_p4 = 4, W_p4 = 4;
    int C_cat = C_p3 + C_p4;  // 96
    int C_out = 32;
    int K = 3, S = 1, P = 1;
    
    std::vector<float> p3(C_p3 * H * W), p4(C_p4 * H_p4 * W_p4);
    for (auto& v : p3) v = dist(rng);
    for (auto& v : p4) v = dist(rng);
    
    std::vector<float> conv_w(C_out * C_cat * K * K), conv_b(C_out);
    for (auto& v : conv_w) v = dist(rng);
    for (auto& v : conv_b) v = dist(rng);
    
    // CPU 参考
    // upsample p4 → [64, 8, 8]
    std::vector<float> cpu_p4_up(C_p4 * H * W);
    for (int c = 0; c < C_p4; c++)
        for (int oy = 0; oy < H; oy++)
            for (int ox = 0; ox < W; ox++)
                cpu_p4_up[(c * H + oy) * W + ox] = p4[(c * H_p4 + oy / 2) * W_p4 + ox / 2];
    
    // concat → [96, 8, 8]
    std::vector<float> cpu_cat(C_cat * H * W);
    std::copy(p3.begin(), p3.end(), cpu_cat.begin());
    std::copy(cpu_p4_up.begin(), cpu_p4_up.end(), cpu_cat.begin() + C_p3 * H * W);
    
    // conv → [32, 8, 8]
    std::vector<float> cpu_out(C_out * H * W);
    cpu_conv2d_forward(cpu_cat.data(), conv_w.data(), conv_b.data(), cpu_out.data(),
                      C_cat, C_out, H, W, K, S, P, H, W);
    
    // GPU 路径：全程常驻
    auto gpu_p3 = fwd_dispatcher.upload_tensor(p3);
    auto gpu_p4 = fwd_dispatcher.upload_tensor(p4);
    auto gpu_w = fwd_dispatcher.upload_weights_persistent(conv_w);
    auto gpu_b = fwd_dispatcher.upload_tensor(conv_b);
    
    // upsample p4
    auto gpu_p4_up = fwd_dispatcher.dispatch_upsample_forward_gpu(
        gpu_p4.value(), C_p4, H_p4, W_p4, H, W, 2);
    DEBUG_EXPECT_TRUE(gpu_p4_up.ok());
    
    // concat(p3, p4_up)
    auto gpu_cat = fwd_dispatcher.dispatch_concat2_forward_gpu(
        gpu_p3.value(), C_p3, gpu_p4_up.value(), C_p4, H, W);
    DEBUG_EXPECT_TRUE(gpu_cat.ok());
    
    // conv
    auto gpu_out = fwd_dispatcher.dispatch_conv2d_forward_gpu(
        gpu_cat.value(), gpu_w.value(), gpu_b.value(),
        1, C_cat, C_out, H, W, K, S, P, H, W);
    DEBUG_EXPECT_TRUE(gpu_out.ok());
    
    // 只下载1次
    std::vector<float> gpu_result;
    auto dl = fwd_dispatcher.download_tensor(gpu_out.value(), gpu_result);
    DEBUG_EXPECT_TRUE(dl.ok());
    
    float max_diff = 0.0f;
    for (size_t i = 0; i < gpu_result.size(); ++i) {
        max_diff = std::max(max_diff, std::abs(gpu_result[i] - cpu_out[i]));
    }
    
    print(MES::_inf, "<GPU_FWD> YOLOv8 Neck max_diff={:.6f}", max_diff);
    print(MES::_inf, "<GPU_FWD> dispatches={}, fallbacks={}", 
          fwd_dispatcher.get_stats().total_dispatches, fwd_dispatcher.get_stats().cpu_fallbacks);
    DEBUG_EXPECT_TRUE(max_diff < 1e-4f);
    print(MES::_inf, "<GPU_FWD> YOLOv8 Neck 模拟 测试通过!");
}

int main() {
    debug::test::run_all_tests();
    return 0;
}
