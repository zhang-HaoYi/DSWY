// test_conv_debug2.cpp — 比较设置 vs 不设置 full_output 的 backward 结果
#include "../../include/AI/network/layers/conv_layer.h"
#include <cmath>
#include <cstdio>
#include <random>

using namespace AI::network::layers;

int main() {
    printf("=== Conv Backward Debug 2 ===\n\n");

    const int in_ch = 2, out_ch = 2, k = 1, s = 1, p = 0;
    const int H = 2, W = 2, batch = 1;

    // === Test A: 设置 full_output（正确方式）===
    printf("--- Test A: full_output = conv.output (post-activation) ---\n");
    {
        conv2d_layer conv(in_ch, out_ch, k, s, p, AI::network::core::_LEAKY_RELU);
        conv.init_weights();
        conv.set_input_shape(H, W);
        std::vector<float> input = {1.0f, -2.0f, 3.0f, -4.0f, -5.0f, 6.0f, -7.0f, 8.0f};
        conv.full_input = input;
        conv.forward(input, batch);
        conv.full_output = conv.output;  // 正确：激活后的值

        std::vector<float> dout(8);
        for (int i = 0; i < 8; ++i) dout[i] = 2.0f * conv.output[i];
        std::vector<float> din;
        conv.backward(dout, &din, batch);
        printf("  din: ");
        for (int i = 0; i < 8; ++i) printf("%.6f ", din[i]);
        printf("\n");
    }

    // === Test B: 不设置 full_output（backward 用 conv.output 作为 fallback）===
    printf("\n--- Test B: 不设置 full_output（backward 用 conv.output）---\n");
    {
        conv2d_layer conv(in_ch, out_ch, k, s, p, AI::network::core::_LEAKY_RELU);
        conv.init_weights();
        conv.set_input_shape(H, W);
        std::vector<float> input = {1.0f, -2.0f, 3.0f, -4.0f, -5.0f, 6.0f, -7.0f, 8.0f};
        conv.full_input = input;
        conv.forward(input, batch);
        // 不设置 full_output

        printf("  full_output.empty() = %d\n", (int)conv.full_output.empty());
        printf("  output[0..3] = %.6f %.6f %.6f %.6f\n",
               conv.output[0], conv.output[1], conv.output[2], conv.output[3]);

        std::vector<float> dout(8);
        for (int i = 0; i < 8; ++i) dout[i] = 2.0f * conv.output[i];
        std::vector<float> din;
        conv.backward(dout, &din, batch);
        printf("  din: ");
        for (int i = 0; i < 8; ++i) printf("%.6f ", din[i]);
        printf("\n");
    }

    // === Test C: 手动计算正确答案 ===
    printf("\n--- Test C: 手动计算正确答案 ---\n");
    {
        conv2d_layer conv(in_ch, out_ch, k, s, p, AI::network::core::_LEAKY_RELU);
        conv.init_weights();
        conv.set_input_shape(H, W);
        std::vector<float> input = {1.0f, -2.0f, 3.0f, -4.0f, -5.0f, 6.0f, -7.0f, 8.0f};
        conv.full_input = input;
        conv.forward(input, batch);

        printf("  weights: %.6f %.6f %.6f %.6f\n",
               conv.weights[0], conv.weights[1], conv.weights[2], conv.weights[3]);
        printf("  bias: %.6f %.6f\n", conv.bias[0], conv.bias[1]);

        // 手动前向
        float pre_act[8];
        for (int oc = 0; oc < 2; ++oc) {
            for (int hw = 0; hw < 4; ++hw) {
                float sum = conv.bias[oc];
                for (int ic = 0; ic < 2; ++ic) {
                    sum += conv.weights[oc * 2 + ic] * input[ic * 4 + hw];
                }
                pre_act[oc * 4 + hw] = sum;
            }
        }
        printf("  pre_act: ");
        for (int i = 0; i < 8; ++i) printf("%.6f ", pre_act[i]);
        printf("\n");

        float activated[8];
        for (int i = 0; i < 8; ++i)
            activated[i] = (pre_act[i] > 0) ? pre_act[i] : 0.01f * pre_act[i];
        printf("  activated: ");
        for (int i = 0; i < 8; ++i) printf("%.6f ", activated[i]);
        printf("\n");

        // dout = 2 * output
        float dout[8];
        for (int i = 0; i < 8; ++i) dout[i] = 2.0f * activated[i];

        // dout_act = dout * leaky_relu'(activated)
        float dout_act[8];
        for (int i = 0; i < 8; ++i) {
            dout_act[i] = dout[i] * ((activated[i] > 0) ? 1.0f : 0.01f);
        }
        printf("  dout_act: ");
        for (int i = 0; i < 8; ++i) printf("%.6f ", dout_act[i]);
        printf("\n");

        // din = W^T * dout_act (for 1x1 conv, this is just matrix multiply)
        // W is [out_ch=2, in_ch=2], W^T is [in_ch=2, out_ch=2]
        // dout_act is [out_ch=2, H*W=4] (each row is one output channel)
        // din is [in_ch=2, H*W=4]
        float din_manual[8];
        for (int ic = 0; ic < 2; ++ic) {
            for (int hw = 0; hw < 4; ++hw) {
                float sum = 0;
                for (int oc = 0; oc < 2; ++oc) {
                    sum += conv.weights[oc * 2 + ic] * dout_act[oc * 4 + hw];
                }
                din_manual[ic * 4 + hw] = sum;
            }
        }
        printf("  din_manual: ");
        for (int i = 0; i < 8; ++i) printf("%.6f ", din_manual[i]);
        printf("\n");

        // 验证：用 full_output 中的值计算导数
        printf("\n  full_output values: ");
        for (int i = 0; i < 8; ++i) printf("%.6f ", conv.full_output[i]);
        printf("\n");
        printf("  full_output deriv: ");
        for (int i = 0; i < 8; ++i)
            printf("%.0f ", (conv.full_output[i] > 0) ? 1.0f : 0.01f);
        printf("\n");
        printf("  activated deriv:   ");
        for (int i = 0; i < 8; ++i)
            printf("%.0f ", (activated[i] > 0) ? 1.0f : 0.01f);
        printf("\n");
    }

    return 0;
}
