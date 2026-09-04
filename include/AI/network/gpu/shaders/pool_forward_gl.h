#pragma once

namespace AI::network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// MaxPool Forward — compute shader
// ═══════════════════════════════════════════════════════════════════════════
//
// Padding 语义由 push constant 参数化：
//   pad=0        → valid 语义（窗口 = [oy*S, oy*S + K)，与原实现一致）
//   pad=K/2      → same 语义，与 CPU max_pool_same（sppf_layer.h）对齐：
//                  窗口 = [oy*S - pad, oy*S - pad + K)，越界 clamp 到边界重复取边值
//                  （CPU: ih = clamp(h + kh - pad, 0, H-1)）
//
// binding: [0]=input(N,IC,IH,IW), [1]=output(N,IC,OH,OW)
// push_constants: [0]=IC, [1]=IH, [2]=IW, [3]=OH, [4]=OW, [5]=K, [6]=S, [7]=N(batch), [8]=PAD

inline const char* MAXPOOL_FORWARD_GL = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer Input { float X[]; };
layout(std430, binding = 1) buffer Output { float Y[]; };

uniform int push_constant_1_0;  // IC
uniform int push_constant_1_1;  // IH
uniform int push_constant_1_2;  // IW
uniform int push_constant_1_3;  // OH
uniform int push_constant_1_4;  // OW
uniform int push_constant_1_5;  // K (pool kernel)
uniform int push_constant_1_6;  // S (pool stride)
uniform int push_constant_1_7;  // N (batch size)
uniform int push_constant_1_8;  // PAD

void main() {
    int ox = int(gl_GlobalInvocationID.x);
    int oy = int(gl_GlobalInvocationID.y);
    int plane = int(gl_GlobalInvocationID.z);

    int IC = push_constant_1_0;
    int IH = push_constant_1_1;
    int IW = push_constant_1_2;
    int OH = push_constant_1_3;
    int OW = push_constant_1_4;
    int K  = push_constant_1_5;
    int S  = push_constant_1_6;
    int N  = push_constant_1_7;

    int b = plane / IC;
    int ic = plane % IC;
    if (ox >= OW || oy >= OH || b >= N) return;

    int in_offset = (b * IC + ic) * IH * IW;
    int out_offset = (b * IC + ic) * OH * OW;

    int pad = push_constant_1_8;
    float max_val = -1e30;
    for (int ky = 0; ky < K; ky++) {
        for (int kx = 0; kx < K; kx++) {
            // 窗口平移 -pad，越界 clamp（pad=0 时窗口界内即原 valid 语义）
            int iy = clamp(oy * S + ky - pad, 0, IH - 1);
            int ix = clamp(ox * S + kx - pad, 0, IW - 1);
            float v = X[in_offset + iy * IW + ix];
            max_val = max(max_val, v);
        }
    }
    Y[out_offset + oy * OW + ox] = max_val;
}
)";

} // namespace AI::network::gpu::shaders
