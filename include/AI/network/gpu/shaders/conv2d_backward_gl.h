#pragma once

namespace AI::network::gpu::shaders {

// 【约束】uniform 必须命名为 push_constant_1_N，且全部为 int 类型
// 详见 shader_registry.h 头部注释

inline const char* CONV2D_BACKWARD_GL = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Weights { float data_w[]; };
layout(std430, binding = 2) buffer GradOutput { float grad_out[]; };
layout(std430, binding = 3) buffer GradInput { float grad_in[]; };
layout(std430, binding = 4) buffer GradWeights { float grad_w[]; };
layout(std430, binding = 5) buffer GradBias { float grad_b[]; };

uniform int push_constant_1_0;  // batch
uniform int push_constant_1_1;  // in_channels
uniform int push_constant_1_2;  // out_channels
uniform int push_constant_1_3;  // height
uniform int push_constant_1_4;  // width
uniform int push_constant_1_5;  // kernel_size
uniform int push_constant_1_6;  // stride
uniform int push_constant_1_7;  // padding
uniform int push_constant_1_8;  // out_height
uniform int push_constant_1_9;  // out_width
uniform int push_constant_1_10; // mode (0=grad_input, 1=grad_weights, 2=grad_bias)

void main() {
    int x = int(gl_GlobalInvocationID.x);
    int y = int(gl_GlobalInvocationID.y);
    int c = int(gl_GlobalInvocationID.z);

    int B = push_constant_1_0;
    int IC = push_constant_1_1;
    int OC = push_constant_1_2;
    int H = push_constant_1_3;
    int W = push_constant_1_4;
    int K = push_constant_1_5;
    int S = push_constant_1_6;
    int P = push_constant_1_7;
    int OH = push_constant_1_8;
    int OW = push_constant_1_9;
    int mode = push_constant_1_10;

    if (mode == 0) {
        // grad_input
        if (x >= W || y >= H || c >= IC) return;
        float sum = 0.0;
        for (int oc = 0; oc < OC; oc++) {
            for (int ky = 0; ky < K; ky++) {
                for (int kx = 0; kx < K; kx++) {
                    int out_y_pos = (y + P - ky);
                    int out_x_pos = (x + P - kx);
                    if (out_y_pos >= 0 && out_y_pos % S == 0 && out_x_pos >= 0 && out_x_pos % S == 0) {
                        int oy = out_y_pos / S;
                        int ox = out_x_pos / S;
                        if (oy < OH && ox < OW) {
                            int go_idx = ((0 * OC + oc) * OH + oy) * OW + ox;
                            int w_idx = ((oc * IC + c) * K + ky) * K + kx;
                            sum += grad_out[go_idx] * data_w[w_idx];
                        }
                    }
                }
            }
        }
        int in_idx = ((0 * IC + c) * H + y) * W + x;
        grad_in[in_idx] = sum;
    } else if (mode == 1) {
        // grad_weights
        if (x >= K || y >= K || c >= OC) return;
        for (int ic = 0; ic < IC; ic++) {
            float sum = 0.0;
            for (int oy = 0; oy < OH; oy++) {
                for (int ox = 0; ox < OW; ox++) {
                    int in_y = oy * S + y - P;
                    int in_x = ox * S + x - P;
                    if (in_y >= 0 && in_y < H && in_x >= 0 && in_x < W) {
                        int in_idx = ((0 * IC + ic) * H + in_y) * W + in_x;
                        int go_idx = ((0 * OC + c) * OH + oy) * OW + ox;
                        sum += data_in[in_idx] * grad_out[go_idx];
                    }
                }
            }
            int w_idx = ((c * IC + ic) * K + y) * K + x;
            grad_w[w_idx] = sum;
        }
    } else if (mode == 2) {
        // grad_bias
        if (x >= OC) return;
        float sum = 0.0;
        for (int oy = 0; oy < OH; oy++) {
            for (int ox = 0; ox < OW; ox++) {
                int go_idx = ((0 * OC + x) * OH + oy) * OW + ox;
                sum += grad_out[go_idx];
            }
        }
        grad_b[x] = sum;
    }
}
)";

} // namespace AI::network::gpu::shaders
