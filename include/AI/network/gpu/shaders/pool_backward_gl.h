#pragma once

namespace AI::network::gpu::shaders {

// 【约束】uniform 必须命名为 push_constant_1_N，且全部为 int 类型
// 详见 shader_registry.h 头部注释

inline const char* MAXPOOL_BACKWARD_GL = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer GradOutput { float grad_out[]; };
layout(std430, binding = 2) buffer GradInput { float grad_in[]; };

uniform int push_constant_1_0; // channels（全局通道总数）
uniform int push_constant_1_1; // height
uniform int push_constant_1_2; // width
uniform int push_constant_1_3; // pool_size
uniform int push_constant_1_4; // stride
uniform int push_constant_1_5; // out_height
uniform int push_constant_1_6; // out_width
uniform int push_constant_1_7; // grad_in_size
uniform int push_constant_1_8; // channel_offset（分块起始通道，plan_tiles 生成；整块为 0）

void main() {
    int out_x = int(gl_GlobalInvocationID.x);
    int out_y = int(gl_GlobalInvocationID.y);
    int c = int(gl_GlobalInvocationID.z) + push_constant_1_8;  // 全局通道（分块偏移）

    if (out_x >= push_constant_1_6 || out_y >= push_constant_1_5 || c >= push_constant_1_0) return;

    // same padding：必须与 forward 池化 `in = out*S + ky - pad` 窗口语义一致，
    // 否则 argmax 定位错位 → 梯度写错位置。pad = pool_size/2。
    int pad = push_constant_1_3 / 2;

    float max_val = -1e38;
    int max_idx = -1;

    for (int py = 0; py < push_constant_1_3; py++) {
        for (int px = 0; px < push_constant_1_3; px++) {
            int in_y = out_y * push_constant_1_4 + py - pad;
            int in_x = out_x * push_constant_1_4 + px - pad;
            if (in_y >= 0 && in_y < push_constant_1_1 && in_x >= 0 && in_x < push_constant_1_2) {
                int in_idx = (c * push_constant_1_1 + in_y) * push_constant_1_2 + in_x;
                if (data_in[in_idx] > max_val) {
                    max_val = data_in[in_idx];
                    max_idx = in_idx;
                }
            }
        }
    }

    int go_idx = (c * push_constant_1_5 + out_y) * push_constant_1_6 + out_x;
    if (max_idx >= 0 && max_idx < push_constant_1_7) {
        grad_in[max_idx] += grad_out[go_idx];
    }
}
)";

inline const char* AVGPOOL_BACKWARD_GL = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer GradOutput { float grad_out[]; };
layout(std430, binding = 1) buffer GradInput { float grad_in[]; };

uniform int push_constant_1_0; // channels（全局通道总数）
uniform int push_constant_1_1; // height
uniform int push_constant_1_2; // width
uniform int push_constant_1_3; // pool_size
uniform int push_constant_1_4; // stride
uniform int push_constant_1_5; // out_height
uniform int push_constant_1_6; // out_width
uniform int push_constant_1_7; // grad_in_size
uniform int push_constant_1_8; // channel_offset（分块起始通道，plan_tiles 生成；整块为 0）

void main() {
    int out_x = int(gl_GlobalInvocationID.x);
    int out_y = int(gl_GlobalInvocationID.y);
    int c = int(gl_GlobalInvocationID.z) + push_constant_1_8;  // 全局通道（分块偏移）

    if (out_x >= push_constant_1_6 || out_y >= push_constant_1_5 || c >= push_constant_1_0) return;

    // same padding：与 forward 池化窗口语义一致
    int pad = push_constant_1_3 / 2;

    int count = 0;
    for (int py = 0; py < push_constant_1_3; py++) {
        for (int px = 0; px < push_constant_1_3; px++) {
            int in_y = out_y * push_constant_1_4 + py - pad;
            int in_x = out_x * push_constant_1_4 + px - pad;
            if (in_y >= 0 && in_y < push_constant_1_1 && in_x >= 0 && in_x < push_constant_1_2) {
                count++;
            }
        }
    }

    if (count == 0) return;

    float grad_val = grad_out[(c * push_constant_1_5 + out_y) * push_constant_1_6 + out_x] / float(count);

    for (int py = 0; py < push_constant_1_3; py++) {
        for (int px = 0; px < push_constant_1_3; px++) {
            int in_y = out_y * push_constant_1_4 + py - pad;
            int in_x = out_x * push_constant_1_4 + px - pad;
            if (in_y >= 0 && in_y < push_constant_1_1 && in_x >= 0 && in_x < push_constant_1_2) {
                int in_idx = (c * push_constant_1_1 + in_y) * push_constant_1_2 + in_x;
                if (in_idx >= 0 && in_idx < push_constant_1_7) {
                    grad_in[in_idx] += grad_val;
                }
            }
        }
    }
}
)";

} // namespace AI::network::gpu::shaders
