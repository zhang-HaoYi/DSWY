// test_conv_simple.cpp — 逐步定位 conv2d backward 问题
// 测试 1x1/3x3 + LINEAR/LEAKY_RELU 组合

#include "../../include/AI/network/layers/conv_layer.h"
#include <cmath>
#include <cstdio>
#include <random>

using namespace AI::network::layers;

static float test_backward(const char* name, int in_ch, int out_ch, int k, int s, int p,
                           int H, int W, int batch, AI::network::core::activate_type act) {
    printf("=== %s ===\n", name);
    const float eps = 1e-3f;

    conv2d_layer conv(in_ch, out_ch, k, s, p, act);
    conv.init_weights();
    conv.set_input_shape(H, W);

    int in_size = batch * in_ch * H * W;
    int out_size = batch * out_ch * H * W;
    std::mt19937 rng(42);
    std::vector<float> input(in_size);
    std::normal_distribution<float> dist(0.0f, 1.0f);
    for (auto& v : input) v = dist(rng);

    conv.full_input = input;
    conv.forward(input, batch);
    conv.full_output = conv.output;

    float loss_center = 0;
    for (float v : conv.output) loss_center += v * v;

    std::vector<float> dout(out_size);
    for (int i = 0; i < out_size; ++i) dout[i] = 2.0f * conv.output[i];

    std::vector<float> din_ana;
    conv.backward(dout, &din_ana, batch);

    // Weight gradient error
    int w_size = static_cast<int>(conv.weights.size());
    int w_test = std::min(w_size, 30);
    float max_w_err = 0;
    for (int i = 0; i < w_test; ++i) {
        conv.weights[i] += eps;
        conv2d_layer conv_p(in_ch, out_ch, k, s, p, act);
        conv_p.init_weights(); conv_p.weights = conv.weights; conv_p.bias = conv.bias;
        conv_p.set_input_shape(H, W); conv_p.full_input = input;
        conv_p.forward(input, batch);
        float lp = 0; for (float v : conv_p.output) lp += v * v;
        float num = (lp - loss_center) / eps;
        float err = std::abs(conv.dw[i] - num) / (std::abs(num) + 1e-8f);
        if (err > max_w_err) max_w_err = err;
        conv.weights[i] -= eps;
    }

    // Input gradient error
    float max_din_err = 0;
    int din_test = std::min(in_size, 30);
    for (int i = 0; i < din_test; ++i) {
        std::vector<float> inp = input; inp[i] += eps;
        conv2d_layer conv_p(in_ch, out_ch, k, s, p, act);
        conv_p.init_weights(); conv_p.weights = conv.weights; conv_p.bias = conv.bias;
        conv_p.set_input_shape(H, W); conv_p.full_input = inp;
        conv_p.forward(inp, batch);
        float lp = 0; for (float v : conv_p.output) lp += v * v;
        float num = (lp - loss_center) / eps;
        float err = std::abs(din_ana[i] - num) / (std::abs(num) + 1e-8f);
        if (err > max_din_err) max_din_err = err;
    }

    printf("  max dw err: %.6f %s | max din err: %.6f %s\n\n",
           max_w_err, max_w_err < 0.01f ? "PASS" : "FAIL",
           max_din_err, max_din_err < 0.01f ? "PASS" : "FAIL");
    return std::max(max_w_err, max_din_err);
}

int main() {
    printf("=== Conv2d Backward Step-by-Step Test ===\n\n");
    int failures = 0;

    if (test_backward("1x1 + LINEAR", 2, 2, 1, 1, 0, 2, 2, 1, AI::network::core::_LINEAR) >= 0.01f) failures++;
    if (test_backward("3x3 + LINEAR", 2, 2, 3, 1, 1, 4, 4, 1, AI::network::core::_LINEAR) >= 0.01f) failures++;
    if (test_backward("1x1 + LEAKY_RELU", 2, 2, 1, 1, 0, 2, 2, 1, AI::network::core::_LEAKY_RELU) >= 0.01f) failures++;
    if (test_backward("3x3 + LEAKY_RELU", 4, 4, 3, 1, 1, 4, 4, 1, AI::network::core::_LEAKY_RELU) >= 0.01f) failures++;
    if (test_backward("1x1 + LEAKY (neg input)", 2, 2, 1, 1, 0, 2, 2, 1, AI::network::core::_LEAKY_RELU) >= 0.01f) failures++;

    printf("=== Results: %d failures ===\n", failures);
    return failures;
}
