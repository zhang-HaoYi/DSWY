// test_conv_backward.cpp — 数值梯度验证单个 conv2d backward
// 排除 C2f 复杂性，直接验证 conv2d_layer::backward 是否正确

#include "../../include/AI/network/layers/conv_layer.h"
#include <cmath>
#include <cstdio>
#include <random>

using namespace AI::network::layers;

static float cosine_sim(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.size() != b.size()) return 0.0f;
    float dot_ab = 0, dot_aa = 0, dot_bb = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        dot_ab += a[i] * b[i];
        dot_aa += a[i] * a[i];
        dot_bb += b[i] * b[i];
    }
    float denom = std::sqrt(dot_aa) * std::sqrt(dot_bb);
    if (denom < 1e-12f) return 0.0f;
    return dot_ab / denom;
}

static float simple_loss(const std::vector<float>& output) {
    float sum = 0;
    for (float v : output) sum += v * v;
    return sum;
}

int main() {
    printf("=== Conv2d Backward Numerical Gradient Test ===\n\n");
    int failures = 0;

    // Test 1: grad_input (dL/dx)
    {
        printf("[TEST 1] conv2d grad_input...\n");
        const int in_ch = 8, out_ch = 16, H = 4, W = 4, k = 3, s = 1, p = 1;
        const int batch = 1;
        const float eps = 1e-4f;

        conv2d_layer conv(in_ch, out_ch, k, s, p, AI::network::core::_LEAKY_RELU);
        conv.init_weights();
        conv.set_input_shape(H, W);

        int in_size = batch * in_ch * H * W;
        int out_size = batch * out_ch * H * W;
        std::mt19937 rng(42);
        std::normal_distribution<float> dist(0.0f, 0.5f);
        std::vector<float> input(in_size);
        for (auto& v : input) v = dist(rng);

        // Forward
        conv.full_input = input;
        conv.forward(input, batch);
        conv.full_output = conv.output;

        float loss_center = simple_loss(conv.output);
        printf("  forward output sum_abs = %.6f\n",
               [&]{ float s=0; for(float v:conv.output) s+=std::abs(v); return s; }());

        // Analytical backward
        std::vector<float> dout(out_size, 1.0f);
        std::vector<float> din_ana;
        conv.backward(dout, &din_ana, batch);

        // Numerical backward
        std::vector<float> din_num(in_size, 0.0f);
        int test_count = std::min(in_size, 50);
        for (int i = 0; i < test_count; ++i) {
            std::vector<float> inp_plus = input;
            inp_plus[i] += eps;
            conv2d_layer conv_p(in_ch, out_ch, k, s, p, AI::network::core::_LEAKY_RELU);
            conv_p.init_weights();
            conv_p.weights = conv.weights;
            conv_p.bias = conv.bias;
            conv_p.set_input_shape(H, W);
            conv_p.full_input = inp_plus;
            conv_p.forward(inp_plus, batch);
            din_num[i] = (simple_loss(conv_p.output) - loss_center) / eps;
        }

        std::vector<float> ana_sub(din_ana.begin(), din_ana.begin() + test_count);
        std::vector<float> num_sub(din_num.begin(), din_num.begin() + test_count);
        float cos = cosine_sim(ana_sub, num_sub);
        printf("  cosine similarity = %.8f\n", cos);
        printf("  ana[:5]=[%.6f,%.6f,%.6f,%.6f,%.6f]\n",
               din_ana[0],din_ana[1],din_ana[2],din_ana[3],din_ana[4]);
        printf("  num[:5]=[%.6f,%.6f,%.6f,%.6f,%.6f]\n",
               din_num[0],din_num[1],din_num[2],din_num[3],din_num[4]);
        if (cos > 0.99f) printf("  PASS\n\n");
        else { printf("  FAIL\n\n"); failures++; }
    }

    // Test 2: weight gradient (dL/dw)
    {
        printf("[TEST 2] conv2d weight gradient...\n");
        const int in_ch = 4, out_ch = 4, H = 3, W = 3, k = 3, s = 1, p = 1;
        const int batch = 1;
        const float eps = 1e-4f;

        conv2d_layer conv(in_ch, out_ch, k, s, p, AI::network::core::_LEAKY_RELU);
        conv.init_weights();
        conv.set_input_shape(H, W);

        int in_size = batch * in_ch * H * W;
        std::mt19937 rng(42);
        std::normal_distribution<float> dist(0.0f, 0.5f);
        std::vector<float> input(in_size);
        for (auto& v : input) v = dist(rng);

        conv.full_input = input;
        conv.forward(input, batch);
        conv.full_output = conv.output;
        float loss_center = simple_loss(conv.output);

        // Analytical backward
        std::vector<float> dout(batch * out_ch * H * W, 1.0f);
        std::vector<float> din;
        conv.backward(dout, &din, batch);

        // Numerical weight gradient (test first 50 weights)
        int w_size = static_cast<int>(conv.weights.size());
        int test_count = std::min(w_size, 50);
        std::vector<float> dw_ana(conv.dw.begin(), conv.dw.begin() + test_count);
        std::vector<float> dw_num(test_count, 0.0f);

        for (int i = 0; i < test_count; ++i) {
            conv.weights[i] += eps;
            conv2d_layer conv_p(in_ch, out_ch, k, s, p, AI::network::core::_LEAKY_RELU);
            conv_p.init_weights();
            conv_p.weights = conv.weights;
            conv_p.bias = conv.bias;
            conv_p.set_input_shape(H, W);
            conv_p.full_input = input;
            conv_p.forward(input, batch);
            dw_num[i] = (simple_loss(conv_p.output) - loss_center) / eps;
            conv.weights[i] -= eps;
        }

        float cos = cosine_sim(dw_ana, dw_num);
        printf("  cosine similarity = %.8f\n", cos);
        printf("  ana[:5]=[%.6f,%.6f,%.6f,%.6f,%.6f]\n",
               dw_ana[0],dw_ana[1],dw_ana[2],dw_ana[3],dw_ana[4]);
        printf("  num[:5]=[%.6f,%.6f,%.6f,%.6f,%.6f]\n",
               dw_num[0],dw_num[1],dw_num[2],dw_num[3],dw_num[4]);
        if (cos > 0.99f) printf("  PASS\n\n");
        else { printf("  FAIL\n\n"); failures++; }
    }

    printf("=== Results: %d failures ===\n", failures);
    return failures;
}
