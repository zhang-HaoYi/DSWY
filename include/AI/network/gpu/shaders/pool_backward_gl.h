#pragma once

namespace AI::network::gpu::shaders {

inline const char* MAXPOOL_BACKWARD_GL = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer GradOutput { float grad_out[]; };
layout(std430, binding = 2) buffer GradInput { float grad_in[]; };

uniform int channels;
uniform int height, width;
uniform int pool_size, stride;
uniform int out_height, out_width;
uniform int grad_in_size;

void main() {
    int out_x = int(gl_GlobalInvocationID.x);
    int out_y = int(gl_GlobalInvocationID.y);
    int c = int(gl_GlobalInvocationID.z);

    if (out_x >= out_width || out_y >= out_height || c >= channels) return;

    float max_val = -1e38;
    int max_idx = -1;

    for (int py = 0; py < pool_size; py++) {
        for (int px = 0; px < pool_size; px++) {
            int in_y = out_y * stride + py;
            int in_x = out_x * stride + px;
            if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                int in_idx = (c * height + in_y) * width + in_x;
                if (data_in[in_idx] > max_val) {
                    max_val = data_in[in_idx];
                    max_idx = in_idx;
                }
            }
        }
    }

    int go_idx = (c * out_height + out_y) * out_width + out_x;
    if (max_idx >= 0 && max_idx < grad_in_size) {
        grad_in[max_idx] += grad_out[go_idx];
    }
}
)";

inline const char* AVGPOOL_BACKWARD_GL = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer GradOutput { float grad_out[]; };
layout(std430, binding = 1) buffer GradInput { float grad_in[]; };

uniform int channels;
uniform int height, width;
uniform int pool_size, stride;
uniform int out_height, out_width;
uniform int grad_in_size;

void main() {
    int out_x = int(gl_GlobalInvocationID.x);
    int out_y = int(gl_GlobalInvocationID.y);
    int c = int(gl_GlobalInvocationID.z);

    if (out_x >= out_width || out_y >= out_height || c >= channels) return;

    int count = 0;
    for (int py = 0; py < pool_size; py++) {
        for (int px = 0; px < pool_size; px++) {
            int in_y = out_y * stride + py;
            int in_x = out_x * stride + px;
            if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                count++;
            }
        }
    }

    if (count == 0) return;

    float grad_val = grad_out[(c * out_height + out_y) * out_width + out_x] / float(count);

    for (int py = 0; py < pool_size; py++) {
        for (int px = 0; px < pool_size; px++) {
            int in_y = out_y * stride + py;
            int in_x = out_x * stride + px;
            if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                int in_idx = (c * height + in_y) * width + in_x;
                if (in_idx >= 0 && in_idx < grad_in_size) {
                    grad_in[in_idx] += grad_val;
                }
            }
        }
    }
}
)";

} // namespace AI::network::gpu::shaders
