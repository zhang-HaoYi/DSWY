#pragma once

namespace AI::network::gpu::shaders {

inline const char* CONV2D_BACKWARD_GL = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Weights { float data_w[]; };
layout(std430, binding = 2) buffer GradOutput { float grad_out[]; };
layout(std430, binding = 3) buffer GradInput { float grad_in[]; };
layout(std430, binding = 4) buffer GradWeights { float grad_w[]; };
layout(std430, binding = 5) buffer GradBias { float grad_b[]; };

uniform int batch, in_channels, out_channels;
uniform int height, width, kernel_size;
uniform int stride, padding;
uniform int out_height, out_width;
uniform int mode;

void main() {
    int x = int(gl_GlobalInvocationID.x);
    int y = int(gl_GlobalInvocationID.y);
    int c = int(gl_GlobalInvocationID.z);

    if (mode == 0) {
        // grad_input: 对 input 每个位置累加 grad_output * weight
        if (x >= width || y >= height || c >= in_channels) return;
        float sum = 0.0;
        for (int oc = 0; oc < out_channels; oc++) {
            for (int ky = 0; ky < kernel_size; ky++) {
                for (int kx = 0; kx < kernel_size; kx++) {
                    int out_y_pos = (y + padding - ky);
                    int out_x_pos = (x + padding - kx);
                    if (out_y_pos >= 0 && out_y_pos % stride == 0 && out_x_pos >= 0 && out_x_pos % stride == 0) {
                        int oy = out_y_pos / stride;
                        int ox = out_x_pos / stride;
                        if (oy < out_height && ox < out_width) {
                            int go_idx = ((0 * out_channels + oc) * out_height + oy) * out_width + ox;
                            int w_idx = ((oc * in_channels + c) * kernel_size + ky) * kernel_size + kx;
                            sum += grad_out[go_idx] * data_w[w_idx];
                        }
                    }
                }
            }
        }
        int in_idx = ((0 * in_channels + c) * height + y) * width + x;
        grad_in[in_idx] = sum;
    } else if (mode == 1) {
        // grad_weights: input 与 grad_output 的相关性累加
        if (x >= kernel_size || y >= kernel_size || c >= out_channels) return;
        for (int ic = 0; ic < in_channels; ic++) {
            float sum = 0.0;
            for (int oy = 0; oy < out_height; oy++) {
                for (int ox = 0; ox < out_width; ox++) {
                    int in_y = oy * stride + y - padding;
                    int in_x = ox * stride + x - padding;
                    if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                        int in_idx = ((0 * in_channels + ic) * height + in_y) * width + in_x;
                        int go_idx = ((0 * out_channels + c) * out_height + oy) * out_width + ox;
                        sum += data_in[in_idx] * grad_out[go_idx];
                    }
                }
            }
            int w_idx = ((c * in_channels + ic) * kernel_size + y) * kernel_size + x;
            grad_w[w_idx] = sum;
        }
    } else if (mode == 2) {
        // grad_bias: 每个输出通道 grad_output 的空间求和
        if (x >= out_channels) return;
        float sum = 0.0;
        for (int oy = 0; oy < out_height; oy++) {
            for (int ox = 0; ox < out_width; ox++) {
                int go_idx = ((0 * out_channels + x) * out_height + oy) * out_width + ox;
                sum += grad_out[go_idx];
            }
        }
        grad_b[x] = sum;
    }
}
)";

} // namespace AI::network::gpu::shaders
