#pragma once

namespace AI::network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Upsample Forward — 最近邻插值 compute shader
// ═══════════════════════════════════════════════════════════════════════════
//
// binding: [0]=input(IC,IH,IW), [1]=output(IC,OH,OW)
// push_constants: [0]=IC, [1]=IH, [2]=IW, [3]=OH, [4]=OW, [5]=scale_factor

inline const char* UPSAMPLE_FORWARD_GL = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer Input { float X[]; };
layout(std430, binding = 1) buffer Output { float Y[]; };

uniform int push_constant_1_0;  // IC
uniform int push_constant_1_1;  // IH
uniform int push_constant_1_2;  // IW
uniform int push_constant_1_3;  // OH
uniform int push_constant_1_4;  // OW
uniform int push_constant_1_5;  // scale_factor

void main() {
    int ox = int(gl_GlobalInvocationID.x);
    int oy = int(gl_GlobalInvocationID.y);
    int ic = int(gl_GlobalInvocationID.z);

    int IC = push_constant_1_0;
    int IH = push_constant_1_1;
    int IW = push_constant_1_2;
    int OH = push_constant_1_3;
    int OW = push_constant_1_4;
    int S  = push_constant_1_5;

    if (ox >= OW || oy >= OH || ic >= IC) return;

    // 最近邻插值
    int ix = ox / S;
    int iy = oy / S;
    if (ix >= IW) ix = IW - 1;
    if (iy >= IH) iy = IH - 1;

    Y[(ic * OH + oy) * OW + ox] = X[(ic * IH + iy) * IW + ix];
}
)";

} // namespace AI::network::gpu::shaders
