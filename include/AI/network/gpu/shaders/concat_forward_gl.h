#pragma once

namespace AI::network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Concat Forward — 通道维度拼接 compute shader
// ═══════════════════════════════════════════════════════════════════════════
//
// 将 N 个 [C_i, H, W] 的输入沿通道维度拼接为 [sum(C_i), H, W]
// binding: [0..N-1]=inputs, [N]=output
// push_constants: [0]=total_elements, [1]=H, [2]=W, [3]=num_inputs
//                 [4..4+N-1]=每个输入的 channel 数
//                 [4+N..4+2N-1]=每个输出中该输入的 channel 偏移

inline const char* CONCAT_FORWARD_GL = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input0 { float I0[]; };
layout(std430, binding = 1) buffer Input1 { float I1[]; };
layout(std430, binding = 2) buffer Output { float Y[];  };

uniform int push_constant_1_0;  // total_elements
uniform int push_constant_1_1;  // H
uniform int push_constant_1_2;  // W
uniform int push_constant_1_3;  // C0 (input0 channels)
uniform int push_constant_1_4;  // C1 (input1 channels)
uniform int push_constant_1_5;  // C0 offset in output (always 0)

void main() {
    int idx = int(gl_GlobalInvocationID.x);
    if (idx >= push_constant_1_0) return;

    int H  = push_constant_1_1;
    int W  = push_constant_1_2;
    int C0 = push_constant_1_3;
    int C1 = push_constant_1_4;

    // idx → [c, h, w]
    int hw = idx % (H * W);
    int c  = idx / (H * W);
    int h  = hw / W;
    int w  = hw % W;

    if (c < C0) {
        // 来自 input0
        Y[(c * H + h) * W + w] = I0[(c * H + h) * W + w];
    } else {
        // 来自 input1
        int c1 = c - C0;
        Y[(c * H + h) * W + w] = I1[(c1 * H + h) * W + w];
    }
}
)";

} // namespace AI::network::gpu::shaders
