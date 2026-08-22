// test_one_step_train.cpp — 单步训练验证：手动前向+手动loss+手动 backward+权重更新
// 验证整个训练链路是否正确
#include "../../include/AI/network/layers/conv_layer.h"
#include <cmath>
#include <cstdio>
#include <random>

using namespace AI::network::layers;

int main() {
    printf("=== One-Step Training Verification ===\n\n");

    // 极简网络：1x1 conv, 2->1 channels, LEAKY_RELU
    // 目标：输入 [1, 0] 时输出 [1]，输入 [0, 1] 时输出 [0]
    const int in_ch = 2, out_ch = 1, k = 1, s = 1, p = 0;
    const int H = 1, W = 1, batch = 2;
    const float lr = 0.01f;

    conv2d_layer conv(in_ch, out_ch, k, s, p, AI::network::core::_LEAKY_RELU);
    conv.init_weights();
    conv.set_input_shape(H, W);

    printf("Initial weights: w=[%.4f, %.4f] b=[%.4f]\n",
           conv.weights[0], conv.weights[1], conv.bias[0]);

    // 训练 100 步
    std::vector<float> input_batch = {1.0f, 0.0f, 0.0f, 1.0f};  // [2, 2, 1, 1]
    std::vector<float> target = {1.0f, 0.0f};  // [2, 1]

    for (int step = 0; step < 100; ++step) {
        // Forward
        conv.full_input = input_batch;
        conv.forward(input_batch, batch);
        conv.full_output = conv.output;

        // Loss = 0.5 * (output - target)^2
        float loss = 0;
        for (int i = 0; i < batch * out_ch; ++i) {
            float diff = conv.output[i] - target[i];
            loss += 0.5f * diff * diff;
        }

        // dout = output - target (for MSE loss)
        std::vector<float> dout(batch * out_ch);
        for (int i = 0; i < batch * out_ch; ++i)
            dout[i] = conv.output[i] - target[i];

        // Backward
        std::vector<float> din;
        conv.backward(dout, &din, batch);

        // Print diagnostics every 10 steps
        if (step % 10 == 0) {
            printf("Step %3d: loss=%.6f output=[%.4f, %.4f] dw=[%.6f, %.6f] db=[%.6f] din=[%.4f, %.4f, %.4f, %.4f]\n",
                   step, loss, conv.output[0], conv.output[1],
                   conv.dw[0], conv.dw[1], conv.db[0],
                   din[0], din[1], din[2], din[3]);
        }

        // Update weights
        for (size_t i = 0; i < conv.weights.size(); ++i)
            conv.weights[i] -= lr * conv.dw[i];
        for (size_t i = 0; i < conv.bias.size(); ++i)
            conv.bias[i] -= lr * conv.db[i];
    }

    printf("\nFinal weights: w=[%.4f, %.4f] b=[%.4f]\n",
           conv.weights[0], conv.weights[1], conv.bias[0]);

    // Final forward
    conv.full_input = input_batch;
    conv.forward(input_batch, batch);
    printf("Final output: [%.4f, %.4f] (target: [1.0, 0.0])\n",
           conv.output[0], conv.output[1]);

    float final_loss = 0;
    for (int i = 0; i < batch * out_ch; ++i) {
        float diff = conv.output[i] - target[i];
        final_loss += 0.5f * diff * diff;
    }
    printf("Final loss: %.6f\n", final_loss);

    if (final_loss < 0.1f) {
        printf("\nPASS: Network learned the task\n");
        return 0;
    } else {
        printf("\nFAIL: Network did not converge\n");
        return 1;
    }
}
