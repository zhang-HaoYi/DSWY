#pragma once

namespace AI::network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Concat Forward — 通道维度拼接 compute shader (支持 batch)
// ═══════════════════════════════════════════════════════════════════════════
//
// 将 2 个 [N, C_i, H, W] 的输入沿通道维度拼接为 [N, sum(C_i), H, W]
// binding: [0]=input0, [1]=input1, [2]=output
// push_constants: [0]=total_elements, [1]=H, [2]=W, [3]=C0, [4]=C1, [5]=N(batch)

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
uniform int push_constant_1_5;  // N (batch size)

void main() {
    int idx = int(gl_GlobalInvocationID.x);
    if (idx >= push_constant_1_0) return;

    int H  = push_constant_1_1;
    int W  = push_constant_1_2;
    int C0 = push_constant_1_3;
    int C1 = push_constant_1_4;
    int N  = push_constant_1_5;
    int C  = C0 + C1;
    int HW = H * W;

    // idx → [b, c, h, w]
    int hw = idx % HW;
    int c  = (idx / HW) % C;
    int b  = idx / (C * HW);

    if (b >= N) return;

    int h = hw / W;
    int w = hw % W;

    if (c < C0) {
        Y[(b * C + c) * HW + h * W + w] = I0[(b * C0 + c) * HW + h * W + w];
    } else {
        int c1 = c - C0;
        Y[(b * C + c) * HW + h * W + w] = I1[(b * C1 + c1) * HW + h * W + w];
    }
}
)";

} // namespace AI::network::gpu::shaders
