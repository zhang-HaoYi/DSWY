// conv2d_shader.h - 卷积算子 GPU 计算着色器（GLSL）
//
// 职责：
// - conv2d_forward: 直卷 im2col-free（每线程一个输出像素）
// - conv2d_grad_input: dx = W^T * dy（融合 col2im）
// - conv2d_grad_weights: dw = dy^T * x_im2col（融合 im2col）
// - conv2d_grad_bias: db = sum_spatial(dy)
//
// 参考旧框架 conv2d_forward_gl.h / conv2d_backward_gl.h
// 【约束】uniform必须命名为push_constant_1_N，全部为int类型

#pragma once

#include <string>

namespace AI::neural_network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Conv2d Forward Direct: 每线程一个输出像素，三重循环 IC*K*K
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=weight(OC,IC,K,K), [1]=input(N,IC,IH,IW), [2]=bias(OC), [3]=output(N,OC,OH,OW)
// push_constants: [0]=OC,[1]=IC,[2]=K,[3]=OH,[4]=OW,[5]=IH,[6]=IW,[7]=S,[8]=P,[12]=N
inline const char* k_conv2d_forward_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer Weight  { float W[]; };
layout(std430, binding = 1) buffer Input   { float X[]; };
layout(std430, binding = 2) buffer Bias    { float b[]; };
layout(std430, binding = 3) buffer Output  { float Y[]; };

uniform int push_constant_1_0;  // OC
uniform int push_constant_1_1;  // IC
uniform int push_constant_1_2;  // K
uniform int push_constant_1_3;  // OH
uniform int push_constant_1_4;  // OW
uniform int push_constant_1_5;  // IH
uniform int push_constant_1_6;  // IW
uniform int push_constant_1_7;  // S (stride)
uniform int push_constant_1_8;  // P (padding)
uniform int push_constant_1_12; // N (batch)

void main() {
    int ox = int(gl_GlobalInvocationID.x);
    int oy = int(gl_GlobalInvocationID.y);
    int plane = int(gl_GlobalInvocationID.z);
    int N = push_constant_1_12;

    int OC = push_constant_1_0;
    int IC = push_constant_1_1;
    int K  = push_constant_1_2;
    int OH = push_constant_1_3;
    int OW = push_constant_1_4;
    int IH = push_constant_1_5;
    int IW = push_constant_1_6;
    int S  = push_constant_1_7;
    int P  = push_constant_1_8;

    int bidx = plane / OC;
    int oc = plane % OC;

    if (ox >= OW || oy >= OH || bidx >= N) return;

    float sum = b[oc];

    for (int ic = 0; ic < IC; ic++) {
        for (int ky = 0; ky < K; ky++) {
            for (int kx = 0; kx < K; kx++) {
                int in_y = oy * S + ky - P;
                int in_x = ox * S + kx - P;
                if (in_y >= 0 && in_y < IH && in_x >= 0 && in_x < IW) {
                    float input_val = X[((bidx * IC + ic) * IH + in_y) * IW + in_x];
                    float weight_val = W[((oc * IC + ic) * K + ky) * K + kx];
                    sum += input_val * weight_val;
                }
            }
        }
    }

    Y[((bidx * OC + oc) * OH + oy) * OW + ox] = sum;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Conv2d Backward grad_input: dx = W^T * dy（融合 col2im）
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=W(OC,IC,K,K), [1]=G(OC,OH,OW), [2]=C(IC,IH*IW)
// push_constants: [0]=IC,[1]=OC,[2]=K,[3]=OH,[4]=OW,[5]=OC*K*K,[6]=S,[7]=P,[8]=IH,[9]=IW
inline const char* k_conv2d_backward_input_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Weight  { float W[]; };
layout(std430, binding = 1) buffer GradOut { float G[]; };
layout(std430, binding = 2) buffer GradIn  { float C[]; };

uniform int push_constant_1_0;  // IC
uniform int push_constant_1_1;  // OC
uniform int push_constant_1_2;  // K
uniform int push_constant_1_3;  // OH
uniform int push_constant_1_4;  // OW
uniform int push_constant_1_5;  // OC*K*K
uniform int push_constant_1_6;  // S
uniform int push_constant_1_7;  // P
uniform int push_constant_1_8;  // IH
uniform int push_constant_1_9;  // IW
uniform int push_constant_1_10; // B (batch)

void main() {
    uint idx = gl_GlobalInvocationID.x;
    int IC = push_constant_1_0;
    int OC = push_constant_1_1;
    int K  = push_constant_1_2;
    int OH = push_constant_1_3;
    int OW = push_constant_1_4;
    int KK = push_constant_1_5;
    int S  = push_constant_1_6;
    int P  = push_constant_1_7;
    int IH = push_constant_1_8;
    int IW = push_constant_1_9;
    int B  = push_constant_1_10; // batch

    if (int(idx) >= B * IC * IH * IW) return;

    int b  = int(idx) / (IC * IH * IW);
    int rem = int(idx) % (IC * IH * IW);
    int ic = rem / (IH * IW);
    int r2 = rem % (IH * IW);
    int ih = r2 / IW;
    int iw = r2 % IW;

    float sum = 0.0;
    for (int oc = 0; oc < OC; oc++) {
        for (int ky = 0; ky < K; ky++) {
            for (int kx = 0; kx < K; kx++) {
                int oh = (ih + P - ky) / S;
                int ow = (iw + P - kx) / S;
                if ((ih + P - ky) % S == 0 && (iw + P - kx) % S == 0 &&
                    oh >= 0 && oh < OH && ow >= 0 && ow < OW) {
                    float g_val = G[(b * OC + oc) * OH * OW + oh * OW + ow];
                    float w_val = W[(oc * IC + ic) * K * K + ky * K + kx];
                    sum += g_val * w_val;
                }
            }
        }
    }
    C[(b * IC + ic) * IH * IW + ih * IW + iw] = sum;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Conv2d Backward grad_weights: dw = dy^T * x_im2col
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=G(OC,OH,OW), [1]=X(IC,IH,IW), [2]=dW(OC,IC*K*K)
// push_constants: [0]=OC,[1]=IC,[2]=K,[3]=OH,[4]=OW,[5]=IC*K*K,[6]=S,[7]=P,[8]=IH,[9]=IW
inline const char* k_conv2d_backward_weight_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer GradOut { float G[]; };
layout(std430, binding = 1) buffer Input  { float X[]; };
layout(std430, binding = 2) buffer GradW   { float dW[]; };

uniform int push_constant_1_0;  // OC
uniform int push_constant_1_1;  // IC
uniform int push_constant_1_2;  // K
uniform int push_constant_1_3;  // OH
uniform int push_constant_1_4;  // OW
uniform int push_constant_1_5;  // IC*K*K
uniform int push_constant_1_6;  // S
uniform int push_constant_1_7;  // P
uniform int push_constant_1_8;  // IH
uniform int push_constant_1_9;  // IW
uniform int push_constant_1_10; // B (batch)

void main() {
    uint idx = gl_GlobalInvocationID.x;
    int OC = push_constant_1_0;
    int IC = push_constant_1_1;
    int K  = push_constant_1_2;
    int OH = push_constant_1_3;
    int OW = push_constant_1_4;
    int KK = push_constant_1_5;
    int S  = push_constant_1_6;
    int P  = push_constant_1_7;
    int IH = push_constant_1_8;
    int IW = push_constant_1_9;
    int B  = push_constant_1_10;

    if (int(idx) >= OC * KK) return;   // KK = IC * K * K

    int oc = int(idx) / KK;
    int k_idx = int(idx) % KK;
    int ic = k_idx / (K * K);   // 正确解出 IC 维度
    int r  = k_idx % (K * K);
    int ky = r / K;
    int kx = r % K;

    float sum = 0.0;
    // 对 batch 内所有样本累加（每层遍历 batch）
    for (int b = 0; b < B; b++) {
        for (int oh = 0; oh < OH; oh++) {
            for (int ow = 0; ow < OW; ow++) {
                int ih = oh * S + ky - P;
                int iw = ow * S + kx - P;
                if (ih >= 0 && ih < IH && iw >= 0 && iw < IW) {
                    float g_val = G[(b * OC + oc) * OH * OW + oh * OW + ow];
                    float x_val = X[(b * IC + ic) * IH * IW + ih * IW + iw];
                    sum += g_val * x_val;
                }
            }
        }
    }
    dW[idx] = sum;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Conv2d Backward grad_bias: db = sum_batch_spatial(dy)
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=G(OC,OH,OW)（实为 [B,OC,OH,OW] batch-major）, [1]=db(OC)
// push_constants: [0]=OC,[1]=OH,[2]=OW,[3]=B (batch)
inline const char* k_conv2d_backward_bias_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer GradOut { float G[]; };
layout(std430, binding = 1) buffer GradB  { float db[]; };

uniform int push_constant_1_0;  // OC
uniform int push_constant_1_1;  // OH
uniform int push_constant_1_2;  // OW
uniform int push_constant_1_3;  // B (batch)

void main() {
    uint oc = gl_GlobalInvocationID.x;
    int OC = push_constant_1_0;
    if (int(oc) >= OC) return;

    int OH = push_constant_1_1;
    int OW = push_constant_1_2;
    int B  = push_constant_1_3;

    float sum = 0.0;
    // G 为 [B,OC,OH,OW]：通道 oc 数据 = (b*OC+oc)*OH*OW + oh*OW + ow
    for (int b = 0; b < B; b++) {
        for (int oh = 0; oh < OH; oh++) {
            for (int ow = 0; ow < OW; ow++) {
                sum += G[(b * OC + int(oc)) * OH * OW + oh * OW + ow];
            }
        }
    }
    db[oc] = sum;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Conv2d Forward Direct HLSL（DX12 原生，RHI 就繁）
// binding: u0=weight(OC,IC,K,K), u1=input(N,IC,IH,IW), u2=bias(OC), u3=output(N,OC,OH,OW)
// push_constants: [0]=OC,[1]=IC,[2]=K,[3]=OH,[4]=OW,[5]=IH,[6]=IW,[7]=S,[8]=P,[12]=N
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_conv2d_forward_hlsl = R"(
RWStructuredBuffer<float> Wbuf : register(u0);
RWStructuredBuffer<float> Xbuf : register(u1);
RWStructuredBuffer<float> bbuf : register(u2);
RWStructuredBuffer<float> Ybuf : register(u3);

cbuffer Conv2dForwardParams : register(b0) {
    int push_constant_1_0;   // OC
    int push_constant_1_1;   // IC
    int push_constant_1_2;   // K
    int push_constant_1_3;   // OH
    int push_constant_1_4;   // OW
    int push_constant_1_5;   // IH
    int push_constant_1_6;   // IW
    int push_constant_1_7;   // S (stride)
    int push_constant_1_8;   // P (padding)
    int push_constant_1_9;   // placeholder (alignment)
    int push_constant_1_10;  // placeholder (alignment)
    int push_constant_1_11;  // placeholder (alignment)
    int push_constant_1_12;  // N (batch)
    int push_constant_1_13;  // placeholder (alignment)
    int push_constant_1_14;  // placeholder (alignment)
    int push_constant_1_15;  // placeholder (alignment)
}

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int ox = int(DTid.x);
    int oy = int(DTid.y);
    int plane = int(DTid.z);
    int N = push_constant_1_12;

    int OC = push_constant_1_0;
    int IC = push_constant_1_1;
    int K  = push_constant_1_2;
    int OH = push_constant_1_3;
    int OW = push_constant_1_4;
    int IH = push_constant_1_5;
    int IW = push_constant_1_6;
    int S  = push_constant_1_7;
    int P  = push_constant_1_8;

    int bidx = plane / OC;
    int oc = plane % OC;

    if (ox >= OW || oy >= OH || bidx >= N) return;

    float sum = bbuf[oc];

    [loop] for (int ic = 0; ic < IC; ic++) {
        [loop] for (int ky = 0; ky < K; ky++) {
            [loop] for (int kx = 0; kx < K; kx++) {
                int in_y = oy * S + ky - P;
                int in_x = ox * S + kx - P;
                if (in_y >= 0 && in_y < IH && in_x >= 0 && in_x < IW) {
                    sum += Xbuf[((bidx * IC + ic) * IH + in_y) * IW + in_x]
                         * Wbuf[((oc * IC + ic) * K + ky) * K + kx];
                }
            }
        }
    }

    Ybuf[((bidx * OC + oc) * OH + oy) * OW + ox] = sum;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Conv2d Backward grad_input HLSL：dx = W^T * dy（融合 col2im）
// binding: u0=W(OC,IC,K,K), u1=G(OC,OH,OW), u2=C(IC,IH*IW)
// push_constants: [0]=IC,[1]=OC,[2]=K,[3]=OH,[4]=OW,[5]=OC*K*K,
//                 [6]=S,[7]=P,[8]=IH,[9]=IW,[10]=B(batch)
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_conv2d_backward_input_hlsl = R"(
RWStructuredBuffer<float> Wbuf : register(u0);
RWStructuredBuffer<float> Gbuf : register(u1);
RWStructuredBuffer<float> Cbuf : register(u2);

cbuffer Conv2dBackwardInputParams : register(b0) {
    int push_constant_1_0;   // IC
    int push_constant_1_1;   // OC
    int push_constant_1_2;   // K
    int push_constant_1_3;   // OH
    int push_constant_1_4;   // OW
    int push_constant_1_5;   // OC*K*K
    int push_constant_1_6;   // S
    int push_constant_1_7;   // P
    int push_constant_1_8;   // IH
    int push_constant_1_9;   // IW
    int push_constant_1_10;  // B (batch)
    int push_constant_1_11;  // placeholder (alignment)
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    int IC = push_constant_1_0;
    int OC = push_constant_1_1;
    int K  = push_constant_1_2;
    int OH = push_constant_1_3;
    int OW = push_constant_1_4;
    int KK = push_constant_1_5;
    int S  = push_constant_1_6;
    int P  = push_constant_1_7;
    int IH = push_constant_1_8;
    int IW = push_constant_1_9;
    int B  = push_constant_1_10;

    if (int(idx) >= B * IC * IH * IW) return;

    int b   = int(idx) / (IC * IH * IW);
    int rem = int(idx) % (IC * IH * IW);
    int ic  = rem / (IH * IW);
    int r2  = rem % (IH * IW);
    int ih  = r2 / IW;
    int iw  = r2 % IW;

    float sum = 0.0;
    for (int oc = 0; oc < OC; oc++) {
        for (int ky = 0; ky < K; ky++) {
            for (int kx = 0; kx < K; kx++) {
                int oh = (ih + P - ky) / S;
                int ow = (iw + P - kx) / S;
                if ((ih + P - ky) % S == 0 && (iw + P - kx) % S == 0 &&
                    oh >= 0 && oh < OH && ow >= 0 && ow < OW) {
                    float g_val = Gbuf[(b * OC + oc) * OH * OW + oh * OW + ow];
                    float w_val = Wbuf[(oc * IC + ic) * K * K + ky * K + kx];
                    sum += g_val * w_val;
                }
            }
        }
    }
    Cbuf[(b * IC + ic) * IH * IW + ih * IW + iw] = sum;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Conv2d Backward grad_weights HLSL：dw = dy^T * x_im2col
// binding: u0=G(OC,OH,OW), u1=X(IC,IH,IW), u2=dW(OC,IC*K*K)
// push_constants: [0]=OC,[1]=IC,[2]=K,[3]=OH,[4]=OW,[5]=IC*K*K,
//                 [6]=S,[7]=P,[8]=IH,[9]=IW,[10]=B(batch)
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_conv2d_backward_weight_hlsl = R"(
RWStructuredBuffer<float> Gbuf : register(u0);
RWStructuredBuffer<float> Xbuf : register(u1);
RWStructuredBuffer<float> dWbuf : register(u2);

cbuffer Conv2dBackwardWeightParams : register(b0) {
    int push_constant_1_0;   // OC
    int push_constant_1_1;   // IC
    int push_constant_1_2;   // K
    int push_constant_1_3;   // OH
    int push_constant_1_4;   // OW
    int push_constant_1_5;   // IC*K*K
    int push_constant_1_6;   // S
    int push_constant_1_7;   // P
    int push_constant_1_8;   // IH
    int push_constant_1_9;   // IW
    int push_constant_1_10;  // B (batch)
    int push_constant_1_11;  // placeholder (alignment)
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    int OC = push_constant_1_0;
    int IC = push_constant_1_1;
    int K  = push_constant_1_2;
    int OH = push_constant_1_3;
    int OW = push_constant_1_4;
    int KK = push_constant_1_5;
    int S  = push_constant_1_6;
    int P  = push_constant_1_7;
    int IH = push_constant_1_8;
    int IW = push_constant_1_9;
    int B  = push_constant_1_10;

    if (int(idx) >= OC * KK) return;

    int oc   = int(idx) / KK;
    int k_idx = int(idx) % KK;
    int ic   = k_idx / (K * K);
    int r    = k_idx % (K * K);
    int ky   = r / K;
    int kx   = r % K;

    float sum = 0.0;
    for (int b = 0; b < B; b++) {
        for (int oh = 0; oh < OH; oh++) {
            for (int ow = 0; ow < OW; ow++) {
                int ih = oh * S + ky - P;
                int iw = ow * S + kx - P;
                if (ih >= 0 && ih < IH && iw >= 0 && iw < IW) {
                    float g_val = Gbuf[(b * OC + oc) * OH * OW + oh * OW + ow];
                    float x_val = Xbuf[(b * IC + ic) * IH * IW + ih * IW + iw];
                    sum += g_val * x_val;
                }
            }
        }
    }
    dWbuf[idx] = sum;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Conv2d Backward grad_bias HLSL：db = sum_spatial(dy)
// binding: u0=G(OC,OH,OW), u1=db(OC)
// push_constants: [0]=OC,[1]=OH,[2]=OW,[3]=B(batch)
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_conv2d_backward_bias_hlsl = R"(
RWStructuredBuffer<float> Gbuf  : register(u0);
RWStructuredBuffer<float> dbbuf : register(u1);

cbuffer Conv2dBackwardBiasParams : register(b0) {
    int push_constant_1_0;  // OC
    int push_constant_1_1;  // OH
    int push_constant_1_2;  // OW
    int push_constant_1_3;  // B (batch)
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint oc = DTid.x;
    int OC = push_constant_1_0;
    if (int(oc) >= OC) return;

    int OH = push_constant_1_1;
    int OW = push_constant_1_2;
    int B  = push_constant_1_3;

    float sum = 0.0;
    for (int b = 0; b < B; b++) {
        for (int oh = 0; oh < OH; oh++) {
            for (int ow = 0; ow < OW; ow++) {
                sum += Gbuf[(b * OC + int(oc)) * OH * OW + oh * OW + ow];
            }
        }
    }
    dbbuf[oc] = sum;
}
)";

} // namespace AI::neural_network::gpu::shaders
