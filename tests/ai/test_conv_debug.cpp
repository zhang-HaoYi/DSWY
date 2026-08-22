// test_conv_debug.cpp — 诊断 conv backward 中 full_output 的值
#include "../../include/AI/network/layers/conv_layer.h"
#include <cmath>
#include <cstdio>
#include <random>

using namespace AI::network::layers;

int main() {
    printf("=== Conv Backward Debug ===\n\n");

    const int in_ch = 2, out_ch = 2, k = 1, s = 1, p = 0;
    const int H = 2, W = 2, batch = 1;

    conv2d_layer conv(in_ch, out_ch, k, s, p, AI::network::core::_LEAKY_RELU);
    conv.init_weights();
    conv.set_input_shape(H, W);

    std::vector<float> input = {1.0f, -2.0f, 3.0f, -4.0f, -5.0f, 6.0f, -7.0f, 8.0f};

    // Forward
    conv.full_input = input;
    conv.forward(input, batch);
    conv.full_output = conv.output;  // 这是激活后的值

    printf("After forward:\n");
    printf("  conv.output (should be post-activation):\n");
    for (int i = 0; i < 8; ++i)
        printf("    [%d] = %.6f\n", i, conv.output[i]);
    printf("  conv.full_output (copied from conv.output):\n");
    for (int i = 0; i < 8; ++i)
        printf("    [%d] = %.6f\n", i, conv.full_output[i]);

    // Check: are they identical?
    bool identical = true;
    for (int i = 0; i < 8; ++i) {
        if (std::abs(conv.output[i] - conv.full_output[i]) > 1e-10f) {
            identical = false;
            printf("  MISMATCH at [%d]: output=%.6f full_output=%.6f\n",
                   i, conv.output[i], conv.full_output[i]);
        }
    }
    printf("  output == full_output: %s\n\n", identical ? "YES" : "NO");

    // Now backward
    std::vector<float> dout(8);
    for (int i = 0; i < 8; ++i) dout[i] = 2.0f * conv.output[i];

    // Before backward, check what backward will use
    printf("Before backward:\n");
    printf("  conv.full_output.size() = %zu\n", conv.full_output.size());
    printf("  conv.output.size() = %zu\n", conv.output.size());

    std::vector<float> din_ana;
    conv.backward(dout, &din_ana, batch);

    printf("\nAfter backward:\n");
    printf("  din: ");
    for (int i = 0; i < 8; ++i) printf("%.6f ", din_ana[i]);
    printf("\n");

    // Now compare with manual computation
    // For 1x1 conv + LeakyReLU:
    // forward: output = W * input + b, then activate
    // backward: dout_act = dout * leaky_relu'(output)
    //           din = W^T * dout_act

    printf("\n--- Manual verification ---\n");
    // Step 1: compute pre-activation values
    std::vector<float> pre_act(8, 0.0f);
    for (int oc = 0; oc < out_ch; ++oc) {
        for (int hw = 0; hw < H * W; ++hw) {
            float sum = conv.bias[oc];
            for (int ic = 0; ic < in_ch; ++ic) {
                sum += conv.weights[oc * in_ch + ic] * input[ic * H * W + hw];
            }
            pre_act[oc * H * W + hw] = sum;
        }
    }
    printf("  pre-activation: ");
    for (int i = 0; i < 8; ++i) printf("%.6f ", pre_act[i]);
    printf("\n");

    // Step 2: compute activated values
    std::vector<float> activated(8);
    for (int i = 0; i < 8; ++i) {
        activated[i] = (pre_act[i] > 0) ? pre_act[i] : 0.01f * pre_act[i];
    }
    printf("  activated:      ");
    for (int i = 0; i < 8; ++i) printf("%.6f ", activated[i]);
    printf("\n");

    // Step 3: compute dout_activated using CORRECT post-activation values
    std::vector<float> dout_act_correct(8);
    for (int i = 0; i < 8; ++i) {
        float deriv = (activated[i] > 0) ? 1.0f : 0.01f;
        dout_act_correct[i] = dout[i] * deriv;
    }
    printf("  dout_act (correct):  ");
    for (int i = 0; i < 8; ++i) printf("%.6f ", dout_act_correct[i]);
    printf("\n");

    // Step 4: compute dout_activated using PRE-activation values (what backward does)
    std::vector<float> dout_act_wrong(8);
    for (int i = 0; i < 8; ++i) {
        float deriv = (pre_act[i] > 0) ? 1.0f : 0.01f;
        dout_act_wrong[i] = dout[i] * deriv;
    }
    printf("  dout_act (pre-act):  ");
    for (int i = 0; i < 8; ++i) printf("%.6f ", dout_act_wrong[i]);
    printf("\n");

    // Step 5: compute correct din
    printf("\n  correct dout_act deriv signs: ");
    for (int i = 0; i < 8; ++i) {
        float correct_deriv = (activated[i] > 0) ? 1.0f : 0.01f;
        printf("%.0f ", correct_deriv);
    }
    printf("\n  pre-act dout_act deriv signs: ");
    for (int i = 0; i < 8; ++i) {
        float wrong_deriv = (pre_act[i] > 0) ? 1.0f : 0.01f;
        printf("%.0f ", wrong_deriv);
    }
    printf("\n");

    return 0;
}
