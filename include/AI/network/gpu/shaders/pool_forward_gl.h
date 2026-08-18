#pragma once

namespace AI::network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// MaxPool Forward — compute shader
// ═══════════════════════════════════════════════════════════════════════════
//
// binding: [0]=input(N,IC,IH,IW), [1]=output(N,IC,OH,OW)
// push_constants: [0]=IC, [1]=IH, [2]=IW, [3]=OH, [4]=OW, [5]=K, [6]=S, [7]=N(batch)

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

    float max_val = -1e30;
    for (int ky = 0; ky < K; ky++) {
        for (int kx = 0; kx < K; kx++) {
            int iy = oy * S + ky;
            int ix = ox * S + kx;
            if (iy < IH && ix < IW) {
                float v = X[in_offset + iy * IW + ix];
                max_val = max(max_val, v);
            }
        }
    }
    Y[out_offset + oy * OW + ox] = max_val;
}
)";

} // namespace AI::network::gpu::shaders
