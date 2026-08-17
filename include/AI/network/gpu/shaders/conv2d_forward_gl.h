#pragma once

namespace AI::network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Conv2d Forward — im2col + GEMM 融合 compute shader
// ═══════════════════════════════════════════════════════════════════════════
//
// 将 im2col 展开和矩阵乘法融合为单个 shader：
//   output[oc][oy][ox] = sum_ic_ky_kx(input[ic][in_y][in_x] * weight[oc][ic][ky][kx]) + bias[oc]
//
// binding: [0]=weight(OC,IC,K,K), [1]=input(IC,IH,IW), [2]=bias(OC), [3]=output(OC,OH,OW)
// push_constants: [0]=OC, [1]=IC, [2]=K, [3]=OH, [4]=OW, [5]=IH, [6]=IW, [7]=S, [8]=P

inline const char* CONV2D_FORWARD_GL = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer Weight { float W[]; };
layout(std430, binding = 1) buffer Input { float X[]; };
layout(std430, binding = 2) buffer Bias { float b[]; };
layout(std430, binding = 3) buffer Output { float Y[]; };

uniform int push_constant_1_0;  // OC
uniform int push_constant_1_1;  // IC
uniform int push_constant_1_2;  // K (kernel size)
uniform int push_constant_1_3;  // OH (output height)
uniform int push_constant_1_4;  // OW (output width)
uniform int push_constant_1_5;  // IH (input height)
uniform int push_constant_1_6;  // IW (input width)
uniform int push_constant_1_7;  // S (stride)
uniform int push_constant_1_8;  // P (padding)

void main() {
    int ox = int(gl_GlobalInvocationID.x);  // [0, OW)
    int oy = int(gl_GlobalInvocationID.y);  // [0, OH)
    int oc = int(gl_GlobalInvocationID.z);  // [0, OC)

    int OC = push_constant_1_0;
    int IC = push_constant_1_1;
    int K  = push_constant_1_2;
    int OH = push_constant_1_3;
    int OW = push_constant_1_4;
    int IH = push_constant_1_5;
    int IW = push_constant_1_6;
    int S  = push_constant_1_7;
    int P  = push_constant_1_8;

    if (ox >= OW || oy >= OH || oc >= OC) return;

    float sum = b[oc];  // bias

    for (int ic = 0; ic < IC; ic++) {
        for (int ky = 0; ky < K; ky++) {
            for (int kx = 0; kx < K; kx++) {
                int in_y = oy * S + ky - P;
                int in_x = ox * S + kx - P;
                if (in_y >= 0 && in_y < IH && in_x >= 0 && in_x < IW) {
                    float input_val = X[(ic * IH + in_y) * IW + in_x];
                    float weight_val = W[((oc * IC + ic) * K + ky) * K + kx];
                    sum += input_val * weight_val;
                }
            }
        }
    }

    Y[(oc * OH + oy) * OW + ox] = sum;
}
)";

} // namespace AI::network::gpu::shaders
