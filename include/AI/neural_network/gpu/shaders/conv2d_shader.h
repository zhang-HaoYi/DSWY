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

    // T5：与 HLSL 同构——预计算 (ky,kx) 有效性表，累加序 oc → ky → kx 不变。
    float sum = 0.0;
    if (K > 8) {
        for (int oc = 0; oc < OC; oc++) {
            for (int ky = 0; ky < K; ky++) {
                for (int kx = 0; kx < K; kx++) {
                    int t = ih + P - ky;
                    int u = iw + P - kx;
                    if (t >= 0 && u >= 0 && t % S == 0 && u % S == 0) {
                        int oh = t / S;
                        int ow = u / S;
                        if (oh < OH && ow < OW) {
                            sum += G[(b * OC + oc) * OH * OW + oh * OW + ow] *
                                   W[(oc * IC + ic) * K * K + ky * K + kx];
                        }
                    }
                }
            }
        }
    } else {
        int ky_list[8];
        int oh_list[8];
        int kx_list[8];
        int ow_list[8];
        int ny = 0;
        int nx = 0;
        for (int ky = 0; ky < K; ++ky) {
            int t = ih + P - ky;
            if (t < 0) continue;
            int q = t / S;
            if (q * S != t || q >= OH) continue;
            ky_list[ny] = ky;
            oh_list[ny] = q;
            ++ny;
        }
        for (int kx = 0; kx < K; ++kx) {
            int u = iw + P - kx;
            if (u < 0) continue;
            int q = u / S;
            if (q * S != u || q >= OW) continue;
            kx_list[nx] = kx;
            ow_list[nx] = q;
            ++nx;
        }
        for (int oc = 0; oc < OC; oc++) {
            int gbase = (b * OC + oc) * OH * OW;
            int wbase = (oc * IC + ic) * K * K;
            for (int yi = 0; yi < ny; ++yi) {
                int gy = gbase + oh_list[yi] * OW;
                int wrow = wbase + ky_list[yi] * K;
                for (int xi = 0; xi < nx; ++xi) {
                    sum += G[gy + ow_list[xi]] * W[wrow + kx_list[xi]];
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

    // T5：把每个 (ky,kx) 的有效性与 oh/ow 预计算一次（原内层对每个 oc×ky×kx 做整数
    // 除法/取模）；外层仍按 oc → ky → kx 升序累加，逐项顺序不变 ⇒ 数值不变。
    // K > 8 的非常规卷积回退到原逐项路径（保证任意 K 正确）。
    float sum = 0.0;
    if (K > 8) {
        for (int oc = 0; oc < OC; oc++) {
            for (int ky = 0; ky < K; ky++) {
                for (int kx = 0; kx < K; kx++) {
                    int t = ih + P - ky;
                    int u = iw + P - kx;
                    if (t >= 0 && u >= 0 && t % S == 0 && u % S == 0) {
                        int oh = t / S;
                        int ow = u / S;
                        if (oh < OH && ow < OW) {
                            sum += Gbuf[(b * OC + oc) * OH * OW + oh * OW + ow] *
                                   Wbuf[(oc * IC + ic) * K * K + ky * K + kx];
                        }
                    }
                }
            }
        }
    } else {
        int ky_list[8];
        int oh_list[8];
        int kx_list[8];
        int ow_list[8];
        int ny = 0;
        int nx = 0;
        for (int ky = 0; ky < K; ++ky) {
            int t = ih + P - ky;
            if (t < 0) continue;
            int q = t / S;
            if (q * S != t || q >= OH) continue;
            ky_list[ny] = ky;
            oh_list[ny] = q;
            ++ny;
        }
        for (int kx = 0; kx < K; ++kx) {
            int u = iw + P - kx;
            if (u < 0) continue;
            int q = u / S;
            if (q * S != u || q >= OW) continue;
            kx_list[nx] = kx;
            ow_list[nx] = q;
            ++nx;
        }
        for (int oc = 0; oc < OC; oc++) {
            int gbase = (b * OC + oc) * OH * OW;
            int wbase = (oc * IC + ic) * K * K;
            for (int yi = 0; yi < ny; ++yi) {
                int gy = gbase + oh_list[yi] * OW;
                int wrow = wbase + ky_list[yi] * K;
                for (int xi = 0; xi < nx; ++xi) {
                    sum += Gbuf[gy + ow_list[xi]] * Wbuf[wrow + kx_list[xi]];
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

// ═══════════════════════════════════════════════════════════════════════════
// P2 路线 A · fp16 packed 存储变体（约定同 conv2d_gemm_shader.h P2 块：
// packed 半字布局 / 读端 unpack→float / 写端 16 位半字原子（GLSL atomicAnd+Or、
// HLSL InterlockedAnd+Or）/ 线程映射与 dispatch 和 fp32 版逐位一致 /
// 累加器恒 float / cfg.name 独立 `_fp16` 后缀 / OFF 轨不选中）。
// dtype 契约：激活（X/Y/G/C/dx/dy）与权重缓存（W/b）为 packed fp16；
// **参数梯度 dW/db 保持 fp32 plain 写**（方案 §3.1 pending scratch 铁律）——
// 本组 backward_weight / backward_bias 变体的 dW/db 绑定声明为 float。
// ═══════════════════════════════════════════════════════════════════════════

// Conv2d Forward Direct（fp16 变体）：binding/push_constants 同 fp32 版
inline const char* k_conv2d_forward_fp16_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer Weight  { uint W[]; };
layout(std430, binding = 1) buffer Input   { uint X[]; };
layout(std430, binding = 2) buffer Bias    { uint b[]; };
layout(std430, binding = 3) buffer Output  { uint Y[]; };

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

// GLSL 约束：buffer block 成员不可作函数实参传递 ⇒ 每绑定一个全局辅助函数
float load_w(int idx) {
    uint w = W[idx >> 1];
    return unpackHalf2x16((idx & 1) == 0 ? w : (w >> 16)).x;
}
float load_x(int idx) {
    uint w = X[idx >> 1];
    return unpackHalf2x16((idx & 1) == 0 ? w : (w >> 16)).x;
}
float load_b(int idx) {
    uint w = b[idx >> 1];
    return unpackHalf2x16((idx & 1) == 0 ? w : (w >> 16)).x;
}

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

    float sum = load_b(oc);

    for (int ic = 0; ic < IC; ic++) {
        for (int ky = 0; ky < K; ky++) {
            for (int kx = 0; kx < K; kx++) {
                int in_y = oy * S + ky - P;
                int in_x = ox * S + kx - P;
                if (in_y >= 0 && in_y < IH && in_x >= 0 && in_x < IW) {
                    float input_val = load_x(((bidx * IC + ic) * IH + in_y) * IW + in_x);
                    float weight_val = load_w(((oc * IC + ic) * K + ky) * K + kx);
                    sum += input_val * weight_val;
                }
            }
        }
    }

    int yidx = ((bidx * OC + oc) * OH + oy) * OW + ox;
    uint h = packHalf2x16(vec2(sum, 0.0)) & 0xFFFFu;
    uint wi = uint(yidx >> 1);
    if ((yidx & 1) == 0) { atomicAnd(Y[wi], 0xFFFF0000u); atomicOr(Y[wi], h); }
    else                 { atomicAnd(Y[wi], 0x0000FFFFu); atomicOr(Y[wi], h << 16); }
}
)";

// Conv2d Backward grad_input（fp16 变体）：dx = W^T * dy，dx 输出 packed fp16
inline const char* k_conv2d_backward_input_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Weight  { uint W[]; };
layout(std430, binding = 1) buffer GradOut { uint G[]; };
layout(std430, binding = 2) buffer GradIn  { uint C[]; };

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

// 每绑定一个全局辅助函数（GLSL buffer block 成员不可作实参，同上）
float load_g(int idx) {
    uint w = G[idx >> 1];
    return unpackHalf2x16((idx & 1) == 0 ? w : (w >> 16)).x;
}
float load_w(int idx) {
    uint w = W[idx >> 1];
    return unpackHalf2x16((idx & 1) == 0 ? w : (w >> 16)).x;
}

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
    int B  = push_constant_1_10;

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
                    float g_val = load_g((b * OC + oc) * OH * OW + oh * OW + ow);
                    float w_val = load_w((oc * IC + ic) * K * K + ky * K + kx);
                    sum += g_val * w_val;
                }
            }
        }
    }
    int cidx = (b * IC + ic) * IH * IW + ih * IW + iw;
    uint h = packHalf2x16(vec2(sum, 0.0)) & 0xFFFFu;
    uint wi = uint(cidx >> 1);
    if ((cidx & 1) == 0) { atomicAnd(C[wi], 0xFFFF0000u); atomicOr(C[wi], h); }
    else                 { atomicAnd(C[wi], 0x0000FFFFu); atomicOr(C[wi], h << 16); }
}
)";

// Conv2d Backward grad_weights（fp16 变体）：G/X 读 packed fp16；
// **dW 输出保持 fp32 plain float**（参数梯度 scratch 铁律，方案 §3.1）
inline const char* k_conv2d_backward_weight_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer GradOut { uint G[]; };
layout(std430, binding = 1) buffer Input  { uint X[]; };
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

// 每绑定一个全局辅助函数（GLSL buffer block 成员不可作实参）
float load_g(int idx) {
    uint w = G[idx >> 1];
    return unpackHalf2x16((idx & 1) == 0 ? w : (w >> 16)).x;
}
float load_x(int idx) {
    uint w = X[idx >> 1];
    return unpackHalf2x16((idx & 1) == 0 ? w : (w >> 16)).x;
}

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

    if (int(idx) >= OC * KK) return;

    int oc = int(idx) / KK;
    int k_idx = int(idx) % KK;
    int ic = k_idx / (K * K);
    int r  = k_idx % (K * K);
    int ky = r / K;
    int kx = r % K;

    float sum = 0.0;
    for (int b = 0; b < B; b++) {
        for (int oh = 0; oh < OH; oh++) {
            for (int ow = 0; ow < OW; ow++) {
                int ih = oh * S + ky - P;
                int iw = ow * S + kx - P;
                if (ih >= 0 && ih < IH && iw >= 0 && iw < IW) {
                    float g_val = load_g((b * OC + oc) * OH * OW + oh * OW + ow);
                    float x_val = load_x((b * IC + ic) * IH * IW + ih * IW + iw);
                    sum += g_val * x_val;
                }
            }
        }
    }
    dW[idx] = sum;   // fp32 plain（非 packed）
}
)";

// Conv2d Backward grad_bias（fp16 变体）：G 读 packed fp16；db 输出保持 fp32
inline const char* k_conv2d_backward_bias_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer GradOut { uint G[]; };
layout(std430, binding = 1) buffer GradB  { float db[]; };

uniform int push_constant_1_0;  // OC
uniform int push_constant_1_1;  // OH
uniform int push_constant_1_2;  // OW
uniform int push_constant_1_3;  // B (batch)

float loadg(int idx) {
    uint w = G[idx >> 1];
    return unpackHalf2x16((idx & 1) == 0 ? w : (w >> 16)).x;
}

void main() {
    uint oc = gl_GlobalInvocationID.x;
    int OC = push_constant_1_0;
    if (int(oc) >= OC) return;

    int OH = push_constant_1_1;
    int OW = push_constant_1_2;
    int B  = push_constant_1_3;

    float sum = 0.0;
    for (int b = 0; b < B; b++) {
        for (int oh = 0; oh < OH; oh++) {
            for (int ow = 0; ow < OW; ow++) {
                sum += loadg((b * OC + int(oc)) * OH * OW + oh * OW + ow);
            }
        }
    }
    db[oc] = sum;   // fp32 plain（非 packed）
}
)";

// Conv2d Forward Direct HLSL（fp16 变体）
inline const char* k_conv2d_forward_fp16_hlsl = R"(
RWStructuredBuffer<uint> Wbuf : register(u0);
RWStructuredBuffer<uint> Xbuf : register(u1);
RWStructuredBuffer<uint> bbuf : register(u2);
RWStructuredBuffer<uint> Ybuf : register(u3);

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

float load1(RWStructuredBuffer<uint> arr, int idx) {
    uint w = arr[idx >> 1];
    return f16tof32(((idx & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store1(RWStructuredBuffer<uint> arr, int idx, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = (uint)idx >> 1;
    if ((idx & 1) == 0) { InterlockedAnd(arr[wi], 0xFFFF0000u); InterlockedOr(arr[wi], h); }
    else                { InterlockedAnd(arr[wi], 0x0000FFFFu); InterlockedOr(arr[wi], h << 16); }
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

    float sum = load1(bbuf, oc);

    [loop] for (int ic = 0; ic < IC; ic++) {
        [loop] for (int ky = 0; ky < K; ky++) {
            [loop] for (int kx = 0; kx < K; kx++) {
                int in_y = oy * S + ky - P;
                int in_x = ox * S + kx - P;
                if (in_y >= 0 && in_y < IH && in_x >= 0 && in_x < IW) {
                    sum += load1(Xbuf, ((bidx * IC + ic) * IH + in_y) * IW + in_x)
                         * load1(Wbuf, ((oc * IC + ic) * K + ky) * K + kx);
                }
            }
        }
    }

    store1(Ybuf, ((bidx * OC + oc) * OH + oy) * OW + ox, sum);
}
)";

// Conv2d Backward grad_input HLSL（fp16 变体）
inline const char* k_conv2d_backward_input_fp16_hlsl = R"(
RWStructuredBuffer<uint> Wbuf : register(u0);
RWStructuredBuffer<uint> Gbuf : register(u1);
RWStructuredBuffer<uint> Cbuf : register(u2);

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

float load1(RWStructuredBuffer<uint> arr, int idx) {
    uint w = arr[idx >> 1];
    return f16tof32(((idx & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store1(RWStructuredBuffer<uint> arr, int idx, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = (uint)idx >> 1;
    if ((idx & 1) == 0) { InterlockedAnd(arr[wi], 0xFFFF0000u); InterlockedOr(arr[wi], h); }
    else                { InterlockedAnd(arr[wi], 0x0000FFFFu); InterlockedOr(arr[wi], h << 16); }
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
                    float g_val = load1(Gbuf, (b * OC + oc) * OH * OW + oh * OW + ow);
                    float w_val = load1(Wbuf, (oc * IC + ic) * K * K + ky * K + kx);
                    sum += g_val * w_val;
                }
            }
        }
    }
    store1(Cbuf, (b * IC + ic) * IH * IW + ih * IW + iw, sum);
}
)";

// Conv2d Backward grad_weights HLSL（fp16 变体）：G/X packed fp16，dW 保持 fp32
inline const char* k_conv2d_backward_weight_fp16_hlsl = R"(
RWStructuredBuffer<uint> Gbuf : register(u0);
RWStructuredBuffer<uint> Xbuf : register(u1);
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

float load1(RWStructuredBuffer<uint> arr, int idx) {
    uint w = arr[idx >> 1];
    return f16tof32(((idx & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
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
                    float g_val = load1(Gbuf, (b * OC + oc) * OH * OW + oh * OW + ow);
                    float x_val = load1(Xbuf, (b * IC + ic) * IH * IW + ih * IW + iw);
                    sum += g_val * x_val;
                }
            }
        }
    }
    dWbuf[idx] = sum;   // fp32 plain（非 packed）
}
)";

// Conv2d Backward grad_bias HLSL（fp16 变体）：G packed fp16，db 保持 fp32
inline const char* k_conv2d_backward_bias_fp16_hlsl = R"(
RWStructuredBuffer<uint> Gbuf  : register(u0);
RWStructuredBuffer<float> dbbuf : register(u1);

cbuffer Conv2dBackwardBiasParams : register(b0) {
    int push_constant_1_0;  // OC
    int push_constant_1_1;  // OH
    int push_constant_1_2;  // OW
    int push_constant_1_3;  // B (batch)
    int push_constant_1_4;  // placeholder (alignment)
    int push_constant_1_5;  // placeholder (alignment)
    int push_constant_1_6;  // placeholder (alignment)
    int push_constant_1_7;  // placeholder (alignment)
}

float load1(int idx) {
    uint w = Gbuf[idx >> 1];
    return f16tof32(((idx & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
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
                sum += load1((b * OC + int(oc)) * OH * OW + oh * OW + ow);
            }
        }
    }
    dbbuf[oc] = sum;   // fp32 plain（非 packed）
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// P6 阶段 B R2 · 路线 B 原生 half 计算变体（约定同 conv2d_gemm_shader.h R2 块：
// 存储 packed half 与路线 A 一致、只改中间乘法域——操作数 float16_t 读入做
// half 乘、累加器 sum 恒 float（C4）、写端 pack 出口位置相同）。
// 本轮仅 forward 直接核（backward 三核保持路线 A，按需后补）。
// ═══════════════════════════════════════════════════════════════════════════

// Conv2d Forward Direct（native 变体）：NV float16_t half 乘 + float 累加
inline const char* k_conv2d_forward_fp16_native_glsl = R"(
#version 430
#extension GL_NV_gpu_shader5 : enable
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer Weight  { uint W[]; };
layout(std430, binding = 1) buffer Input   { uint X[]; };
layout(std430, binding = 2) buffer Bias    { uint b[]; };
layout(std430, binding = 3) buffer Output  { uint Y[]; };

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

// GLSL 约束：buffer block 成员不可作函数实参传递 ⇒ 每绑定一个全局辅助函数
float16_t load_w(int idx) {
    uint w = W[idx >> 1];
    return float16_t(unpackHalf2x16((idx & 1) == 0 ? w : (w >> 16)).x);
}
float16_t load_x(int idx) {
    uint w = X[idx >> 1];
    return float16_t(unpackHalf2x16((idx & 1) == 0 ? w : (w >> 16)).x);
}
float load_b(int idx) {
    uint w = b[idx >> 1];
    return unpackHalf2x16((idx & 1) == 0 ? w : (w >> 16)).x;
}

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

    float sum = load_b(oc);   // C4：内积累加器恒 float

    for (int ic = 0; ic < IC; ic++) {
        for (int ky = 0; ky < K; ky++) {
            for (int kx = 0; kx < K; kx++) {
                int in_y = oy * S + ky - P;
                int in_x = ox * S + kx - P;
                if (in_y >= 0 && in_y < IH && in_x >= 0 && in_x < IW) {
                    float16_t input_val = load_x(((bidx * IC + ic) * IH + in_y) * IW + in_x);
                    float16_t weight_val = load_w(((oc * IC + ic) * K + ky) * K + kx);
                    // half 乘 → widen float → float 累加
                    sum += float(input_val * weight_val);
                }
            }
        }
    }

    int yidx = ((bidx * OC + oc) * OH + oy) * OW + ox;
    uint h = packHalf2x16(vec2(sum, 0.0)) & 0xFFFFu;
    uint wi = uint(yidx >> 1);
    if ((yidx & 1) == 0) { atomicAnd(Y[wi], 0xFFFF0000u); atomicOr(Y[wi], h); }
    else                 { atomicAnd(Y[wi], 0x0000FFFFu); atomicOr(Y[wi], h << 16); }
}
)";

// Conv2d Forward Direct HLSL（native 变体，DXC cs_6_2）：float16_t half 乘 + float 累加
inline const char* k_conv2d_forward_fp16_native_hlsl = R"(
RWStructuredBuffer<uint> Wbuf : register(u0);
RWStructuredBuffer<uint> Xbuf : register(u1);
RWStructuredBuffer<uint> bbuf : register(u2);
RWStructuredBuffer<uint> Ybuf : register(u3);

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

float16_t load1h(RWStructuredBuffer<uint> arr, int idx) {
    uint w = arr[idx >> 1];
    return (float16_t)f16tof32(((idx & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
float load1f(RWStructuredBuffer<uint> arr, int idx) {
    uint w = arr[idx >> 1];
    return f16tof32(((idx & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store1(RWStructuredBuffer<uint> arr, int idx, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = (uint)idx >> 1;
    if ((idx & 1) == 0) { InterlockedAnd(arr[wi], 0xFFFF0000u); InterlockedOr(arr[wi], h); }
    else                { InterlockedAnd(arr[wi], 0x0000FFFFu); InterlockedOr(arr[wi], h << 16); }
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

    float sum = load1f(bbuf, oc);   // C4：内积累加器恒 float

    [loop] for (int ic = 0; ic < IC; ic++) {
        [loop] for (int ky = 0; ky < K; ky++) {
            [loop] for (int kx = 0; kx < K; kx++) {
                int in_y = oy * S + ky - P;
                int in_x = ox * S + kx - P;
                if (in_y >= 0 && in_y < IH && in_x >= 0 && in_x < IW) {
                    float16_t xv = load1h(Xbuf, ((bidx * IC + ic) * IH + in_y) * IW + in_x);
                    float16_t wv = load1h(Wbuf, ((oc * IC + ic) * K + ky) * K + kx);
                    // half 乘 → widen float → float 累加（SM6.2 标准形态）
                    sum += (float)(xv * wv);
                }
            }
        }
    }

    store1(Ybuf, ((bidx * OC + oc) * OH + oy) * OW + ox, sum);
}
)";

// ═══════════════════════════════════════════════════════════════════════════════
// T5：反向 dW/db 的组归约并行版（fp32 专用；fp16 变体仍走上面「每线程一元素」）
//
// 旧版每线程负责一个 dW 元素并在该线程内串行扫 B*OH*OW：大画布/小通道卷积（如
// 3→16@640）只有 OC*KK 个线程（432 个）各自扫 409600 个空间元素，GPU 利用率极低；
// db 更只有 OC 个线程（16 个）。新版改为「一个 256 线程组负责一个输出元素」：
// 组内按 lane 步进合并读取 dy/x，shared 内存树形归约后由 lane0 写回。线程数随空间
// 规模增长，读带宽被真正用起来。数值仅为求和结合序变化（树形归约），在既有容差内。
// 开关：MYLIB_V3_CONV_BWD_PARALLEL（缺省 1；=0 回到上面的旧内核）。
// ═══════════════════════════════════════════════════════════════════════════════

// dW 并行版（HLSL）：grid = OC*KK 组，local 256
inline const char* k_conv2d_backward_weight_par_hlsl = R"(
RWStructuredBuffer<float> Gbuf : register(u0);
RWStructuredBuffer<float> Xbuf : register(u1);
RWStructuredBuffer<float> dWbuf : register(u2);

cbuffer Conv2dBackwardWeightParParams : register(b0) {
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

groupshared float s_part[256];

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID, uint3 GTid : SV_GroupThreadID, uint3 GroupID : SV_GroupID) {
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
    int LANE = int(GTid.x);

    int w = int(GroupID.x);
    int wn = OC * KK;
    if (w >= wn) return;

    int oc    = w / KK;
    int k_idx = w % KK;
    int ic    = k_idx / (K * K);
    int r     = k_idx % (K * K);
    int ky    = r / K;
    int kx    = r % K;

    int per = OH * OW;
    int total = B * per;
    int x_ic_stride = IH * IW;
    int x_b_stride = IC * x_ic_stride;
    float sum = 0.0;
    for (int t = LANE; t < total; t += 256) {
        int b = t / per;
        int rem = t - b * per;
        int oh = rem / OW;
        int ow = rem - oh * OW;
        int ih = oh * S + ky - P;
        int iw = ow * S + kx - P;
        if (ih >= 0 && ih < IH && iw >= 0 && iw < IW) {
            sum += Gbuf[(b * OC + oc) * per + rem] *
                   Xbuf[b * x_b_stride + ic * x_ic_stride + ih * IW + iw];
        }
    }
    s_part[LANE] = sum;
    GroupMemoryBarrierWithGroupSync();
    for (int off = 128; off > 0; off >>= 1) {
        if (LANE < off) s_part[LANE] += s_part[LANE + off];
        GroupMemoryBarrierWithGroupSync();
    }
    if (LANE == 0) dWbuf[w] = s_part[0];
}
)";

// db 并行版（HLSL）：grid = OC 组，local 256
inline const char* k_conv2d_backward_bias_par_hlsl = R"(
RWStructuredBuffer<float> Gbuf  : register(u0);
RWStructuredBuffer<float> dbbuf : register(u1);

cbuffer Conv2dBackwardBiasParParams : register(b0) {
    int push_constant_1_0;  // OC
    int push_constant_1_1;  // OH
    int push_constant_1_2;  // OW
    int push_constant_1_3;  // B (batch)
}

groupshared float s_part[256];

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID, uint3 GTid : SV_GroupThreadID, uint3 GroupID : SV_GroupID) {
    int OC = push_constant_1_0;
    int OH = push_constant_1_1;
    int OW = push_constant_1_2;
    int B  = push_constant_1_3;
    int LANE = int(GTid.x);

    int oc = int(GroupID.x);
    if (oc >= OC) return;

    int per = OH * OW;
    int total = B * per;
    float sum = 0.0;
    for (int t = LANE; t < total; t += 256) {
        int b = t / per;
        int rem = t - b * per;
        sum += Gbuf[(b * OC + oc) * per + rem];
    }
    s_part[LANE] = sum;
    GroupMemoryBarrierWithGroupSync();
    for (int off = 128; off > 0; off >>= 1) {
        if (LANE < off) s_part[LANE] += s_part[LANE + off];
        GroupMemoryBarrierWithGroupSync();
    }
    if (LANE == 0) dbbuf[oc] = s_part[0];
}
)";

// dW 并行版（GLSL）：与 HLSL 同构
inline const char* k_conv2d_backward_weight_par_glsl = R"(
#version 430
layout(local_size_x = 256) in;
layout(std430, binding = 0) buffer G { float Gb[]; };
layout(std430, binding = 1) buffer X { float Xb[]; };
layout(std430, binding = 2) buffer DW { float dW[]; };
uniform int push_constant_1_0;
uniform int push_constant_1_1;
uniform int push_constant_1_2;
uniform int push_constant_1_3;
uniform int push_constant_1_4;
uniform int push_constant_1_5;
uniform int push_constant_1_6;
uniform int push_constant_1_7;
uniform int push_constant_1_8;
uniform int push_constant_1_9;
uniform int push_constant_1_10;
shared float s_part[256];
void main() {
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
    int LANE = int(gl_LocalInvocationID.x);
    int w = int(gl_WorkGroupID.x);
    int wn = OC * KK;
    if (w >= wn) return;
    int oc    = w / KK;
    int k_idx = w % KK;
    int ic    = k_idx / (K * K);
    int r     = k_idx % (K * K);
    int ky    = r / K;
    int kx    = r % K;
    int per = OH * OW;
    int total = B * per;
    int x_ic_stride = IH * IW;
    int x_b_stride = IC * x_ic_stride;
    float sum = 0.0;
    for (int t = LANE; t < total; t += 256) {
        int b = t / per;
        int rem = t - b * per;
        int oh = rem / OW;
        int ow = rem - oh * OW;
        int ih = oh * S + ky - P;
        int iw = ow * S + kx - P;
        if (ih >= 0 && ih < IH && iw >= 0 && iw < IW) {
            sum += Gb[(b * OC + oc) * per + rem] *
                   Xb[b * x_b_stride + ic * x_ic_stride + ih * IW + iw];
        }
    }
    s_part[LANE] = sum;
    barrier();
    for (int off = 128; off > 0; off >>= 1) {
        if (LANE < off) s_part[LANE] += s_part[LANE + off];
        barrier();
    }
    if (LANE == 0) dW[w] = s_part[0];
}
)";

// db 并行版（GLSL）：与 HLSL 同构
inline const char* k_conv2d_backward_bias_par_glsl = R"(
#version 430
layout(local_size_x = 256) in;
layout(std430, binding = 0) buffer G { float Gb[]; };
layout(std430, binding = 1) buffer DB { float db[]; };
uniform int push_constant_1_0;
uniform int push_constant_1_1;
uniform int push_constant_1_2;
uniform int push_constant_1_3;
shared float s_part[256];
void main() {
    int OC = push_constant_1_0;
    int OH = push_constant_1_1;
    int OW = push_constant_1_2;
    int B  = push_constant_1_3;
    int LANE = int(gl_LocalInvocationID.x);
    int oc = int(gl_WorkGroupID.x);
    if (oc >= OC) return;
    int per = OH * OW;
    int total = B * per;
    float sum = 0.0;
    for (int t = LANE; t < total; t += 256) {
        int b = t / per;
        int rem = t - b * per;
        sum += Gb[(b * OC + oc) * per + rem];
    }
    s_part[LANE] = sum;
    barrier();
    for (int off = 128; off > 0; off >>= 1) {
        if (LANE < off) s_part[LANE] += s_part[LANE + off];
        barrier();
    }
    if (LANE == 0) db[oc] = s_part[0];
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// T2：conv2d 反向 dW 的 32x32 分块 GEMM 内核（DX12 HLSL，fp32 专用）
//
// dW[OC, KK] = dy[OC, S_total] x x_col^T[S_total, KK]，其中 KK = IC*K*K，
// S_total = B*OH*OW。旧逐元素内核每线程算一个 dW 元素并串行扫全空间，
// 大空间/小通道时线程数极少（如 1x1 64->64@160 只有 4096 线程）导致 GPU
// 利用率很低；本内核按 32x32 输出块共享内存分块，每线程算 4x4 输出，
// 并沿空间维 split-K（写 partial 缓冲，再由 reduce 内核按 split 升序求和，
// 避免依赖浮点原子加）。split 内 K 升序、split 间升序合并，与旧内核的
// b->oh->ow 累加序一致（仅跨 split 的合并次序带来容差内差异）。
//
// push_constants: [0]=OC,[1]=IC,[2]=K,[3]=OH,[4]=OW,[5]=KK,[6]=S,[7]=P,
//                 [8]=IH,[9]=IW,[10]=B,[11]=split_count,[12]=chunk,
//                 [13]=db_mode（T9：0=不写 db，1=直写 db，2=写 split db partial）
// binding: u0=G(dy),[1]=X,[2]=dW_partial [split][OC][KK],[3]=db（u3：db 或 db partial）
// grid: x=ceil(OC/32), y=ceil(KK/32), z=split_count（local 8x8x1）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_conv2d_backward_weight_gemm_hlsl = R"(
RWStructuredBuffer<float> Gbuf : register(u0);
RWStructuredBuffer<float> Xbuf : register(u1);
RWStructuredBuffer<float> dWbuf : register(u2);
RWStructuredBuffer<float> DBbuf : register(u3);

cbuffer Conv2dBackwardWeightGemmParams : register(b0) {
    int push_constant_1_0;   // OC
    int push_constant_1_1;   // IC
    int push_constant_1_2;   // K
    int push_constant_1_3;   // OH
    int push_constant_1_4;   // OW
    int push_constant_1_5;   // KK = IC*K*K
    int push_constant_1_6;   // S
    int push_constant_1_7;   // P
    int push_constant_1_8;   // IH
    int push_constant_1_9;   // IW
    int push_constant_1_10;  // B
    int push_constant_1_11;  // split_count
    int push_constant_1_12;  // chunk（每个 split 覆盖的连续 k 段长度）
    int push_constant_1_13;  // T9 db_mode：0=不写 db，1=直写 db，2=写 split db partial
    int push_constant_1_14;  // unused
    int push_constant_1_15;  // unused
}

groupshared float sA[32][8];
groupshared float sB[8][32];

[numthreads(8, 8, 1)]
void main(uint3 DTid : SV_DispatchThreadID, uint3 GroupID : SV_GroupID) {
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
    int chunk = push_constant_1_12;

    int Ktot = B * OH * OW;
    int ohw = OH * OW;
    int k2 = K * K;
    int lx = int(DTid.x) & 7;
    int ly = int(DTid.y) & 7;
    int row_base = int(GroupID.x) * 32;
    int col_base = int(GroupID.y) * 32;
    int split = int(GroupID.z);
    int db_mode = push_constant_1_13;
    // T9：db 行和只由每个行块的 y==0 列块产出（同一行块各列块的 db 值相同，只写一份）
    bool do_db = (db_mode != 0) && (int(GroupID.y) == 0);
    int kbeg = split * chunk;
    int kend = kbeg + chunk;
    if (kend > Ktot) kend = Ktot;

    float acc[4][4];
    float db_acc[4];
    for (int i = 0; i < 4; ++i) {
        db_acc[i] = 0.0;
        for (int j = 0; j < 4; ++j) acc[i][j] = 0.0;
    }

    for (int kk = kbeg; kk < kend; kk += 8) {
        // A 块：A[m=oc, k] = dy[b, oc, hw]
        for (int t = 0; t < 4; ++t) {
            int r = t * 8 + ly;
            int m = row_base + r;
            int ki = kk + lx;
            float v = 0.0;
            if (m < OC && ki < kend) {
                int b = ki / ohw;
                int hw = ki - b * ohw;
                v = Gbuf[(b * OC + m) * ohw + hw];
            }
            sA[r][lx] = v;
            if (do_db) db_acc[t] += v;
        }
        // B 块：B[k, n] = x[b, ic, oh*S+ky-P, ow*S+kx-P]
        for (int t = 0; t < 4; ++t) {
            int e = t * 64 + ly * 8 + lx;
            int r = e >> 5;
            int c = e & 31;
            int n = col_base + c;
            int ki = kk + r;
            float v = 0.0;
            if (n < KK && ki < kend) {
                int b = ki / ohw;
                int rem = ki - b * ohw;
                int oh = rem / OW;
                int ow = rem - oh * OW;
                int ic = n / k2;
                int nr = n - ic * k2;
                int ky = nr / K;
                int kx = nr - ky * K;
                int ih = oh * S + ky - P;
                int iw = ow * S + kx - P;
                if (ih >= 0 && ih < IH && iw >= 0 && iw < IW) {
                    v = Xbuf[(b * IC + ic) * IH * IW + ih * IW + iw];
                }
            }
            sB[r][c] = v;
        }
        GroupMemoryBarrierWithGroupSync();

        for (int k = 0; k < 8; ++k) {
            for (int i = 0; i < 4; ++i) {
                float av = sA[lx * 4 + i][k];
                for (int j = 0; j < 4; ++j) {
                    acc[i][j] += av * sB[k][ly * 4 + j];
                }
            }
        }
        GroupMemoryBarrierWithGroupSync();
    }

    // T9：db 行和收口。载入 A 时线程 (lx,ly) 累加的是行 r=t*8+ly 在 k 上按 lx 取模的
    // 部分和，这里写回 sA 复用为 [row][lx] 暂存，lx==0 线程对 8 个部分和求和。
    if (do_db) {
        for (int t = 0; t < 4; ++t) {
            sA[t * 8 + ly][lx] = db_acc[t];
        }
        GroupMemoryBarrierWithGroupSync();
        if (lx == 0) {
            for (int t = 0; t < 4; ++t) {
                int r = t * 8 + ly;
                int m = row_base + r;
                if (m < OC) {
                    float s = 0.0;
                    for (int q = 0; q < 8; ++q) s += sA[r][q];
                    if (db_mode == 1) DBbuf[m] = s;
                    else DBbuf[split * OC + m] = s;
                }
            }
        }
    }

    for (int i = 0; i < 4; ++i) {
        int row = row_base + lx * 4 + i;
        if (row >= OC) continue;
        for (int j = 0; j < 4; ++j) {
            int col = col_base + ly * 4 + j;
            if (col >= KK) continue;
            dWbuf[(split * OC + row) * KK + col] = acc[i][j];
        }
    }
}
)";

// T2：dW split-K 合并内核（按 split 升序求和，写回 dW[OC*KK]）
// T9：db_count>0 时同一 dispatch 顺带把 db partial [split][db_count] 按 split 升序求和写入 db
// push_constants: [0]=count(=OC*KK), [1]=split_count, [2]=stride(=OC*KK),
//                 [3]=db_count（0=不写 db；否则为 OC）
// binding: u0=partial [split][stride], u1=dW, u2=db_partial [split][db_count], u3=db
inline const char* k_conv2d_backward_weight_reduce_hlsl = R"(
RWStructuredBuffer<float> Sbuf : register(u0);
RWStructuredBuffer<float> Dbuf : register(u1);
RWStructuredBuffer<float> Sdbbuf : register(u2);
RWStructuredBuffer<float> Dbbuf : register(u3);

cbuffer Conv2dBackwardWeightReduceParams : register(b0) {
    int push_constant_1_0;   // count
    int push_constant_1_1;   // split_count
    int push_constant_1_2;   // stride
    int push_constant_1_3;   // db_count（T9：0=不写 db）
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int idx = int(DTid.x);
    int count = push_constant_1_0;
    int splits = push_constant_1_1;
    int stride = push_constant_1_2;
    int db_count = push_constant_1_3;
    if (idx < count) {
        float s = 0.0;
        for (int k = 0; k < splits; ++k) {
            s += Sbuf[k * stride + idx];
        }
        Dbuf[idx] = s;
    }
    if (idx < db_count) {
        float s = 0.0;
        for (int k = 0; k < splits; ++k) {
            s += Sdbbuf[k * db_count + idx];
        }
        Dbbuf[idx] = s;
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// T2：conv2d 反向 dX 的 col 构造 + 分块 GEMM（DX12 HLSL，fp32 专用）
//
// dX[B,IC,IH,IW] = W^T[IC, OC*K*K] x col_dy[OC*K*K, B*IH*IW]
// col_dy[(oc,ky,kx), (b,ih,iw)] = dy[b, oc, (ih+P-ky)/S, (iw+P-kx)/S]（可整除且
// 在范围内时取值，否则 0）。旧逐元素内核每个输出要读 OC*K*K 对全局内存；
// 本路径先把 dy 展开成 col（按输出位置），再由 GEMM 共享内存复用，沿
// K=oc,ky,kx 升序累加，与旧内核累加序一致（仅 FMA 收缩差异，容差内）。
//
// col 构造 push_constants: [0]=OC,[1]=K,[2]=OH,[3]=OW,[4]=IH,[5]=IW,
//   [6]=S,[7]=P,[8]=IH*IW,[9]=S_total,[10]=tile_offset,[11]=tile_count,
//   [12]=col_rows(=OC*K*K)
// binding: u0=dy, u1=col [col_rows, tile_count]
// grid: x=tile_count, y=col_rows（local 8x8）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_conv2d_backward_input_col_hlsl = R"(
RWStructuredBuffer<float> Gbuf : register(u0);
RWStructuredBuffer<float> Colbuf : register(u1);

cbuffer Conv2dBackwardInputColParams : register(b0) {
    int push_constant_1_0;   // OC
    int push_constant_1_1;   // K
    int push_constant_1_2;   // OH
    int push_constant_1_3;   // OW
    int push_constant_1_4;   // IH
    int push_constant_1_5;   // IW
    int push_constant_1_6;   // S
    int push_constant_1_7;   // P
    int push_constant_1_8;   // IH*IW
    int push_constant_1_9;   // S_total = B*IH*IW
    int push_constant_1_10;  // tile_offset
    int push_constant_1_11;  // tile_count
    int push_constant_1_12;  // col_rows = OC*K*K
    int push_constant_1_13;  // unused
    int push_constant_1_14;  // unused
    int push_constant_1_15;  // unused
}

[numthreads(8, 8, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int OC = push_constant_1_0;
    int K  = push_constant_1_1;
    int OH = push_constant_1_2;
    int OW = push_constant_1_3;
    int IH = push_constant_1_4;
    int IW = push_constant_1_5;
    int S  = push_constant_1_6;
    int P  = push_constant_1_7;
    int IHIW = push_constant_1_8;
    int offset = push_constant_1_10;
    int count = push_constant_1_11;
    int col_rows = push_constant_1_12;

    int c = int(DTid.x) + offset;
    int row = int(DTid.y);
    if (c >= offset + count || row >= col_rows) return;

    int b = c / IHIW;
    int hw = c - b * IHIW;
    int ih = hw / IW;
    int iw = hw - ih * IW;

    int k2 = K * K;
    int oc = row / k2;
    int rem = row - oc * k2;
    int ky = rem / K;
    int kx = rem - ky * K;

    int t = ih + P - ky;
    int u = iw + P - kx;
    float v = 0.0;
    if (t >= 0 && u >= 0 && t % S == 0 && u % S == 0) {
        int oh = t / S;
        int ow = u / S;
        if (oh < OH && ow < OW) {
            v = Gbuf[(b * OC + oc) * OH * OW + oh * OW + ow];
        }
    }
    Colbuf[row * count + (c - offset)] = v;
}
)";

// dX 分块 GEMM：C[M=IC, N=B*IH*IW] = W^T[M, Kdim] x col[Kdim, N]
// A 读取按权重原生布局 [OC][IC][K][K] 做转置索引：A[m, k] =
//   W[(oc*IC + m)*K*K + rem], k = oc*K*K + rem，省去单独转置权重缓冲。
// push_constants: [0]=M(IC),[1]=N(S_total),[2]=Kdim(OC*K*K),[3]=n_offset,
//   [4]=n_count,[5]=OH_OW(IH*IW),[6]=K2(K*K)
// binding: u0=W, u1=col, u2=dummy, u3=dX
// grid: x=ceil(M/32)*8, y=ceil(n_count/32)*8（local 8x8）
inline const char* k_conv2d_backward_input_gemm_hlsl = R"(
RWStructuredBuffer<float> Wbuf : register(u0);
RWStructuredBuffer<float> col_buf : register(u1);
RWStructuredBuffer<float> dummy_buf : register(u2);
RWStructuredBuffer<float> Cbuf : register(u3);

cbuffer Conv2dBackwardInputGemmParams : register(b0) {
    int push_constant_1_0;   // M = IC
    int push_constant_1_1;   // N (only semantic)
    int push_constant_1_2;   // Kdim = OC*K*K
    int push_constant_1_3;   // n_offset
    int push_constant_1_4;   // n_count
    int push_constant_1_5;   // OH_OW = IH*IW
    int push_constant_1_6;   // K2 = K*K
    int push_constant_1_7;   // unused
}

groupshared float sW[32][8];
groupshared float sCol[8][32];

[numthreads(8, 8, 1)]
void main(uint3 DTid : SV_DispatchThreadID, uint3 GroupID : SV_GroupID) {
    int M    = push_constant_1_0;
    int Kdim = push_constant_1_2;
    int offset = push_constant_1_3;
    int count  = push_constant_1_4;
    int OH_OW = push_constant_1_5;
    int K2    = push_constant_1_6;
    int Nlimit = offset + count;

    int lx = int(DTid.x) & 7;
    int ly = int(DTid.y) & 7;
    int row_base = int(GroupID.x) * 32;
    int col_base = int(GroupID.y) * 32 + offset;

    float acc[4][4];
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) acc[i][j] = 0.0;
    }

    for (int kk = 0; kk < Kdim; kk += 8) {
        // A 块：转置索引读权重
        for (int t = 0; t < 4; ++t) {
            int r = t * 8 + ly;
            int m = row_base + r;
            int ki = kk + lx;
            float v = 0.0;
            if (m < M && ki < Kdim) {
                int oc = ki / K2;
                int rem = ki - oc * K2;
                v = Wbuf[(oc * M + m) * K2 + rem];
            }
            sW[r][lx] = v;
        }
        // B 块：col_dy
        for (int t = 0; t < 4; ++t) {
            int e = t * 64 + ly * 8 + lx;
            int r = e >> 5;
            int c = e & 31;
            int gcol = col_base + c;
            sCol[r][c] = (gcol < Nlimit && kk + r < Kdim)
                             ? col_buf[(kk + r) * count + int(GroupID.y) * 32 + c]
                             : 0.0;
        }
        GroupMemoryBarrierWithGroupSync();

        for (int k = 0; k < 8; ++k) {
            for (int i = 0; i < 4; ++i) {
                float wv = sW[lx * 4 + i][k];
                for (int j = 0; j < 4; ++j) {
                    acc[i][j] += wv * sCol[k][ly * 4 + j];
                }
            }
        }
        GroupMemoryBarrierWithGroupSync();
    }

    for (int i = 0; i < 4; ++i) {
        int row = row_base + lx * 4 + i;
        if (row >= M) continue;
        for (int j = 0; j < 4; ++j) {
            int col_idx = col_base + ly * 4 + j;
            if (col_idx >= Nlimit) continue;
            int b = col_idx / OH_OW;
            int hw = col_idx - b * OH_OW;
            Cbuf[(b * M + row) * OH_OW + hw] = acc[i][j];
        }
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// T9：conv2d 反向 dX 的 1x1 直达 GEMM（DX12 HLSL，fp32 专用；k=1,S=1,P=0）
//
// dX[M=IC, N=B*H*W] = W^T[IC, OC] x dy[OC, B*H*W]。1x1 时 col_dy 只是把 dy 按
// (oc, b, hw) 重排，此处右矩阵直接按 (b, oc, hw) 读 dy，省去 col 物化 dispatch 与
// col 缓冲；分块/线程映射/累加序与 k_conv2d_backward_input_gemm_hlsl 完全同构
// （K=oc 升序、kk 步长 8、块内 k 升序），仅换 B 的访存来源。
// push_constants: [0]=M(IC), [1]=Kdim(OC), [2]=HW, [3]=Nlimit(B*HW)
// binding: u0=W [OC][IC], u1=dy [B][OC][H][W], u2=dX [B][IC][H][W]
// grid: x=ceil(IC/32)*8, y=ceil(N/32)*8 线程（local 8x8）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_conv2d_backward_input_gemm_1x1_hlsl = R"(
RWStructuredBuffer<float> Wbuf : register(u0);
RWStructuredBuffer<float> Gbuf : register(u1);
RWStructuredBuffer<float> Cbuf : register(u2);

cbuffer Conv2dBackwardInputGemm1x1Params : register(b0) {
    int push_constant_1_0;   // M = IC
    int push_constant_1_1;   // Kdim = OC
    int push_constant_1_2;   // HW
    int push_constant_1_3;   // Nlimit = B*HW
    int push_constant_1_4;   // unused
    int push_constant_1_5;   // unused
    int push_constant_1_6;   // unused
    int push_constant_1_7;   // unused
}

groupshared float sW[32][8];
groupshared float sG[8][32];

[numthreads(8, 8, 1)]
void main(uint3 DTid : SV_DispatchThreadID, uint3 GroupID : SV_GroupID) {
    int M = push_constant_1_0;
    int Kdim = push_constant_1_1;
    int HW = push_constant_1_2;
    int Nlimit = push_constant_1_3;

    int lx = int(DTid.x) & 7;
    int ly = int(DTid.y) & 7;
    int row_base = int(GroupID.x) * 32;
    int col_base = int(GroupID.y) * 32;

    float acc[4][4];
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) acc[i][j] = 0.0;
    }

    for (int kk = 0; kk < Kdim; kk += 8) {
        // A 块：W 按原生 [OC][IC] 转置读，A[m=ic, k=oc] = W[oc*IC + ic]
        for (int t = 0; t < 4; ++t) {
            int r = t * 8 + ly;
            int m = row_base + r;
            int ki = kk + lx;
            float v = 0.0;
            if (m < M && ki < Kdim) v = Wbuf[ki * M + m];
            sW[r][lx] = v;
        }
        // B 块：B[k=oc, n=(b,hw)] = dy[(b*OC + oc)*HW + hw]
        for (int t = 0; t < 4; ++t) {
            int e = t * 64 + ly * 8 + lx;
            int r = e >> 5;
            int c = e & 31;
            int gcol = col_base + c;
            int ki = kk + r;
            float v = 0.0;
            if (gcol < Nlimit && ki < Kdim) {
                int b = gcol / HW;
                int hw = gcol - b * HW;
                v = Gbuf[(b * Kdim + ki) * HW + hw];
            }
            sG[r][c] = v;
        }
        GroupMemoryBarrierWithGroupSync();

        for (int k = 0; k < 8; ++k) {
            for (int i = 0; i < 4; ++i) {
                float wv = sW[lx * 4 + i][k];
                for (int j = 0; j < 4; ++j) {
                    acc[i][j] += wv * sG[k][ly * 4 + j];
                }
            }
        }
        GroupMemoryBarrierWithGroupSync();
    }

    for (int i = 0; i < 4; ++i) {
        int row = row_base + lx * 4 + i;
        if (row >= M) continue;
        for (int j = 0; j < 4; ++j) {
            int n = col_base + ly * 4 + j;
            if (n >= Nlimit) continue;
            int b = n / HW;
            int hw = n - b * HW;
            Cbuf[(b * M + row) * HW + hw] = acc[i][j];
        }
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// T14：conv2d 反向 GEMM 快路的 native half 变体（DX12 HLSL，cs_6_2）
//
// 与紧邻的 fp32 版逐项同构（同一 push_constants / dispatch / 累加序），差异只有：
//   - 激活系操作数（dy/x/col/dx）为 packed half 存储（2×half/uint32），读端
//     f16tof32→float16_t，写端半字原子写回；
//   - 共享内存分块为 float16_t；GEMM 内层是 half2 乘积（half×half，半精度乘指令）
//     → widen float → float 累加；每个 K-tile 先做 wave 级最大值归约，若
//     max|A|·max|B| 可保证不溢出 half（≤60000）走 half2 乘积，否则该 tile 回退
//     fp32 乘积（溢出保护，等价于 GradScaler 缩放下的安全回退；累加与 dW/db 输出
//     仍恒 fp32）。
// 仅路线 B（非 LEGACY 且 DXC native 可用）由 conv2d_operator 门控进入；
// 路线 A / LEGACY / native 不可用 ⇒ 保持 T13 旧内核。
// ═══════════════════════════════════════════════════════════════════════════

// dX 的 col_dy 构造（packed half 纯搬运/重排，无算术；命名不带 _fp16_native，
// 走既有 HLSL 编译路径；输出与 fp32 版逐位同源映射）
inline const char* k_conv2d_backward_input_col_fp16_hlsl = R"(
RWStructuredBuffer<uint> Gbuf : register(u0);
RWStructuredBuffer<uint> Colbuf : register(u1);

cbuffer Conv2dBackwardInputColFp16Params : register(b0) {
    int push_constant_1_0;   // OC
    int push_constant_1_1;   // K
    int push_constant_1_2;   // OH
    int push_constant_1_3;   // OW
    int push_constant_1_4;   // IH
    int push_constant_1_5;   // IW
    int push_constant_1_6;   // S
    int push_constant_1_7;   // P
    int push_constant_1_8;   // IH*IW
    int push_constant_1_9;   // S_total
    int push_constant_1_10;  // tile_offset
    int push_constant_1_11;  // tile_count
    int push_constant_1_12;  // col_rows = OC*K*K
    int push_constant_1_13;  // unused
    int push_constant_1_14;  // unused
    int push_constant_1_15;  // unused
}

float load_g(int idx) {
    uint w = Gbuf[idx >> 1];
    return f16tof32(((idx & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_col(int idx, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = (uint)idx >> 1;
    if ((idx & 1) == 0) { InterlockedAnd(Colbuf[wi], 0xFFFF0000u); InterlockedOr(Colbuf[wi], h); }
    else                { InterlockedAnd(Colbuf[wi], 0x0000FFFFu); InterlockedOr(Colbuf[wi], h << 16); }
}

[numthreads(8, 8, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int OC = push_constant_1_0;
    int K  = push_constant_1_1;
    int OH = push_constant_1_2;
    int OW = push_constant_1_3;
    int IH = push_constant_1_4;
    int IW = push_constant_1_5;
    int S  = push_constant_1_6;
    int P  = push_constant_1_7;
    int IHIW = push_constant_1_8;
    int offset = push_constant_1_10;
    int count = push_constant_1_11;
    int col_rows = push_constant_1_12;

    int c = int(DTid.x) + offset;
    int row = int(DTid.y);
    if (c >= offset + count || row >= col_rows) return;

    int b = c / IHIW;
    int hw = c - b * IHIW;
    int ih = hw / IW;
    int iw = hw - ih * IW;

    int k2 = K * K;
    int oc = row / k2;
    int rem = row - oc * k2;
    int ky = rem / K;
    int kx = rem - ky * K;

    int t = ih + P - ky;
    int u = iw + P - kx;
    float v = 0.0;
    if (t >= 0 && u >= 0 && t % S == 0 && u % S == 0) {
        int oh = t / S;
        int ow = u / S;
        if (oh < OH && ow < OW) {
            v = load_g((b * OC + oc) * OH * OW + oh * OW + ow);
        }
    }
    store_col(row * count + (c - offset), v);
}
)";

// dX 32×32 分块 GEMM（packed half 操作数，float 累加，packed half 输出）
inline const char* k_conv2d_backward_input_gemm_fp16_native_hlsl = R"(
RWStructuredBuffer<uint> Wbuf : register(u0);
RWStructuredBuffer<uint> col_buf : register(u1);
RWStructuredBuffer<uint> dummy_buf : register(u2);
RWStructuredBuffer<uint> Cbuf : register(u3);

cbuffer Conv2dBackwardInputGemmFp16Params : register(b0) {
    int push_constant_1_0;   // M = IC
    int push_constant_1_1;   // N (only semantic)
    int push_constant_1_2;   // Kdim = OC*K*K
    int push_constant_1_3;   // n_offset
    int push_constant_1_4;   // n_count
    int push_constant_1_5;   // OH_OW = IH*IW
    int push_constant_1_6;   // K2 = K*K
    int push_constant_1_7;   // unused
}

groupshared float16_t sW[32][8];
groupshared float16_t sCol[8][32];
// T14 修复轮：K-tile 级乘积溢出保护。64 线程 = 2 个 wave，各写一个最大值。
groupshared float sTileMaxA[2];
groupshared float sTileMaxB[2];

float16_t load_w(int idx) {
    uint w = Wbuf[idx >> 1];
    return (float16_t)f16tof32(((idx & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
float16_t load_col(int idx) {
    uint w = col_buf[idx >> 1];
    return (float16_t)f16tof32(((idx & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_c(int idx, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = (uint)idx >> 1;
    if ((idx & 1) == 0) { InterlockedAnd(Cbuf[wi], 0xFFFF0000u); InterlockedOr(Cbuf[wi], h); }
    else                { InterlockedAnd(Cbuf[wi], 0x0000FFFFu); InterlockedOr(Cbuf[wi], h << 16); }
}

[numthreads(8, 8, 1)]
void main(uint3 DTid : SV_DispatchThreadID, uint3 GroupID : SV_GroupID) {
    int M    = push_constant_1_0;
    int Kdim = push_constant_1_2;
    int offset = push_constant_1_3;
    int count  = push_constant_1_4;
    int OH_OW = push_constant_1_5;
    int K2    = push_constant_1_6;
    int Nlimit = offset + count;

    int lx = int(DTid.x) & 7;
    int ly = int(DTid.y) & 7;
    int row_base = int(GroupID.x) * 32;
    int col_base = int(GroupID.y) * 32 + offset;

    float acc[4][4];
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) acc[i][j] = 0.0;
    }

    for (int kk = 0; kk < Kdim; kk += 8) {
        float local_max_a = 0.0;
        float local_max_b = 0.0;
        for (int t = 0; t < 4; ++t) {
            int r = t * 8 + ly;
            int m = row_base + r;
            int ki = kk + lx;
            float16_t v = float16_t(0.0);
            if (m < M && ki < Kdim) {
                int oc = ki / K2;
                int rem = ki - oc * K2;
                v = load_w((oc * M + m) * K2 + rem);
            }
            sW[r][lx] = v;
            local_max_a = max(local_max_a, abs((float)v));
        }
        for (int t = 0; t < 4; ++t) {
            int e = t * 64 + ly * 8 + lx;
            int r = e >> 5;
            int c = e & 31;
            int gcol = col_base + c;
            float16_t v = (gcol < Nlimit && kk + r < Kdim)
                              ? load_col((kk + r) * count + int(GroupID.y) * 32 + c)
                              : float16_t(0.0);
            sCol[r][c] = v;
            local_max_b = max(local_max_b, abs((float)v));
        }
        {
            float wa = WaveActiveMax(local_max_a);
            float wb = WaveActiveMax(local_max_b);
            uint tid = uint(ly) * 8u + uint(lx);  // 组内线性线程号（不能用全局 DTid）
            if ((tid & 31u) == 0u) {
                sTileMaxA[tid >> 5] = wa;
                sTileMaxB[tid >> 5] = wb;
            }
        }
        GroupMemoryBarrierWithGroupSync();
        const bool half_ok =
            (max(sTileMaxA[0], sTileMaxA[1]) * max(sTileMaxB[0], sTileMaxB[1]) <= 60000.0);

        if (half_ok) {
            // native half：half×half 乘积（half2 两条一乘）→ widen float → fp32 累加
            for (int k = 0; k < 8; ++k) {
                for (int i = 0; i < 4; ++i) {
                    float16_t wv = sW[lx * 4 + i][k];
                    half2 w2 = half2(wv, wv);
                    half2 c01 = half2(sCol[k][ly * 4 + 0], sCol[k][ly * 4 + 1]);
                    half2 c23 = half2(sCol[k][ly * 4 + 2], sCol[k][ly * 4 + 3]);
                    float2 p01 = (float2)(w2 * c01);
                    float2 p23 = (float2)(w2 * c23);
                    acc[i][0] += p01.x;
                    acc[i][1] += p01.y;
                    acc[i][2] += p23.x;
                    acc[i][3] += p23.y;
                }
            }
        } else {
            // 该 tile 的乘积可能超出 half 范围（loss-scaled 梯度）：整 tile 回退 fp32 乘积
            for (int k = 0; k < 8; ++k) {
                for (int i = 0; i < 4; ++i) {
                    float wv = (float)sW[lx * 4 + i][k];
                    for (int j = 0; j < 4; ++j) {
                        acc[i][j] += wv * (float)sCol[k][ly * 4 + j];
                    }
                }
            }
        }
        GroupMemoryBarrierWithGroupSync();
    }

    for (int i = 0; i < 4; ++i) {
        int row = row_base + lx * 4 + i;
        if (row >= M) continue;
        for (int j = 0; j < 4; ++j) {
            int col_idx = col_base + ly * 4 + j;
            if (col_idx >= Nlimit) continue;
            int b = col_idx / OH_OW;
            int hw = col_idx - b * OH_OW;
            store_c((b * M + row) * OH_OW + hw, acc[i][j]);
        }
    }
}
)";

// dX 1x1 直达 GEMM（packed half W/dy 输入，packed half dX 输出；k=1,S=1,P=0）
inline const char* k_conv2d_backward_input_gemm_1x1_fp16_native_hlsl = R"(
RWStructuredBuffer<uint> Wbuf : register(u0);
RWStructuredBuffer<uint> Gbuf : register(u1);
RWStructuredBuffer<uint> Cbuf : register(u2);

cbuffer Conv2dBackwardInputGemm1x1Fp16Params : register(b0) {
    int push_constant_1_0;   // M = IC
    int push_constant_1_1;   // Kdim = OC
    int push_constant_1_2;   // HW
    int push_constant_1_3;   // Nlimit = B*HW
    int push_constant_1_4;   // unused
    int push_constant_1_5;   // unused
    int push_constant_1_6;   // unused
    int push_constant_1_7;   // unused
}

groupshared float16_t sW[32][8];
groupshared float16_t sG[8][32];
// T14 修复轮：K-tile 级乘积溢出保护（2 wave 各写一个最大值）。
groupshared float sTileMaxA[2];
groupshared float sTileMaxB[2];

float16_t load_w(int idx) {
    uint w = Wbuf[idx >> 1];
    return (float16_t)f16tof32(((idx & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
float16_t load_g(int idx) {
    uint w = Gbuf[idx >> 1];
    return (float16_t)f16tof32(((idx & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_c(int idx, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = (uint)idx >> 1;
    if ((idx & 1) == 0) { InterlockedAnd(Cbuf[wi], 0xFFFF0000u); InterlockedOr(Cbuf[wi], h); }
    else                { InterlockedAnd(Cbuf[wi], 0x0000FFFFu); InterlockedOr(Cbuf[wi], h << 16); }
}

[numthreads(8, 8, 1)]
void main(uint3 DTid : SV_DispatchThreadID, uint3 GroupID : SV_GroupID) {
    int M = push_constant_1_0;
    int Kdim = push_constant_1_1;
    int HW = push_constant_1_2;
    int Nlimit = push_constant_1_3;

    int lx = int(DTid.x) & 7;
    int ly = int(DTid.y) & 7;
    int row_base = int(GroupID.x) * 32;
    int col_base = int(GroupID.y) * 32;

    float acc[4][4];
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) acc[i][j] = 0.0;
    }

    for (int kk = 0; kk < Kdim; kk += 8) {
        float local_max_a = 0.0;
        float local_max_b = 0.0;
        for (int t = 0; t < 4; ++t) {
            int r = t * 8 + ly;
            int m = row_base + r;
            int ki = kk + lx;
            float16_t v = float16_t(0.0);
            if (m < M && ki < Kdim) v = load_w(ki * M + m);
            sW[r][lx] = v;
            local_max_a = max(local_max_a, abs((float)v));
        }
        for (int t = 0; t < 4; ++t) {
            int e = t * 64 + ly * 8 + lx;
            int r = e >> 5;
            int c = e & 31;
            int gcol = col_base + c;
            int ki = kk + r;
            float16_t v = float16_t(0.0);
            if (gcol < Nlimit && ki < Kdim) {
                int b = gcol / HW;
                int hw = gcol - b * HW;
                v = load_g((b * Kdim + ki) * HW + hw);
            }
            sG[r][c] = v;
            local_max_b = max(local_max_b, abs((float)v));
        }
        {
            float wa = WaveActiveMax(local_max_a);
            float wb = WaveActiveMax(local_max_b);
            uint tid = uint(ly) * 8u + uint(lx);  // 组内线性线程号（不能用全局 DTid）
            if ((tid & 31u) == 0u) {
                sTileMaxA[tid >> 5] = wa;
                sTileMaxB[tid >> 5] = wb;
            }
        }
        GroupMemoryBarrierWithGroupSync();
        const bool half_ok =
            (max(sTileMaxA[0], sTileMaxA[1]) * max(sTileMaxB[0], sTileMaxB[1]) <= 60000.0);

        if (half_ok) {
            for (int k = 0; k < 8; ++k) {
                for (int i = 0; i < 4; ++i) {
                    float16_t wv = sW[lx * 4 + i][k];
                    half2 w2 = half2(wv, wv);
                    half2 c01 = half2(sG[k][ly * 4 + 0], sG[k][ly * 4 + 1]);
                    half2 c23 = half2(sG[k][ly * 4 + 2], sG[k][ly * 4 + 3]);
                    float2 p01 = (float2)(w2 * c01);
                    float2 p23 = (float2)(w2 * c23);
                    acc[i][0] += p01.x;
                    acc[i][1] += p01.y;
                    acc[i][2] += p23.x;
                    acc[i][3] += p23.y;
                }
            }
        } else {
            for (int k = 0; k < 8; ++k) {
                for (int i = 0; i < 4; ++i) {
                    float wv = (float)sW[lx * 4 + i][k];
                    for (int j = 0; j < 4; ++j) {
                        acc[i][j] += wv * (float)sG[k][ly * 4 + j];
                    }
                }
            }
        }
        GroupMemoryBarrierWithGroupSync();
    }

    for (int i = 0; i < 4; ++i) {
        int row = row_base + lx * 4 + i;
        if (row >= M) continue;
        for (int j = 0; j < 4; ++j) {
            int n = col_base + ly * 4 + j;
            if (n >= Nlimit) continue;
            int b = n / HW;
            int hw = n - b * HW;
            store_c((b * M + row) * HW + hw, acc[i][j]);
        }
    }
}
)";

// dW（+ 融合 db）32×32 split-K GEMM（packed half dy/x 输入，fp32 dW/db 输出）
inline const char* k_conv2d_backward_weight_gemm_fp16_native_hlsl = R"(
RWStructuredBuffer<uint> Gbuf : register(u0);
RWStructuredBuffer<uint> Xbuf : register(u1);
RWStructuredBuffer<float> dWbuf : register(u2);
RWStructuredBuffer<float> DBbuf : register(u3);

cbuffer Conv2dBackwardWeightGemmFp16Params : register(b0) {
    int push_constant_1_0;   // OC
    int push_constant_1_1;   // IC
    int push_constant_1_2;   // K
    int push_constant_1_3;   // OH
    int push_constant_1_4;   // OW
    int push_constant_1_5;   // KK = IC*K*K
    int push_constant_1_6;   // S
    int push_constant_1_7;   // P
    int push_constant_1_8;   // IH
    int push_constant_1_9;   // IW
    int push_constant_1_10;  // B
    int push_constant_1_11;  // split_count
    int push_constant_1_12;  // chunk
    int push_constant_1_13;  // T9 db_mode：0=不写 db，1=直写 db，2=写 split db partial
    int push_constant_1_14;  // unused
    int push_constant_1_15;  // unused
}

groupshared float16_t sA[32][8];
groupshared float16_t sB[8][32];
// db 行和暂存保持 float（避免 half 累加/大行和溢出；参数梯度恒 fp32）
groupshared float sDb[32][8];
// T14 修复轮：K-tile 级乘积溢出保护（2 wave 各写一个最大值）。
groupshared float sTileMaxA[2];
groupshared float sTileMaxB[2];

float load_g(int idx) {
    uint w = Gbuf[idx >> 1];
    return f16tof32(((idx & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
float load_x(int idx) {
    uint w = Xbuf[idx >> 1];
    return f16tof32(((idx & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}

[numthreads(8, 8, 1)]
void main(uint3 DTid : SV_DispatchThreadID, uint3 GroupID : SV_GroupID) {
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
    int chunk = push_constant_1_12;

    int Ktot = B * OH * OW;
    int ohw = OH * OW;
    int k2 = K * K;
    int lx = int(DTid.x) & 7;
    int ly = int(DTid.y) & 7;
    int row_base = int(GroupID.x) * 32;
    int col_base = int(GroupID.y) * 32;
    int split = int(GroupID.z);
    int db_mode = push_constant_1_13;
    bool do_db = (db_mode != 0) && (int(GroupID.y) == 0);
    int kbeg = split * chunk;
    int kend = kbeg + chunk;
    if (kend > Ktot) kend = Ktot;

    float acc[4][4];
    float db_acc[4];
    for (int i = 0; i < 4; ++i) {
        db_acc[i] = 0.0;
        for (int j = 0; j < 4; ++j) acc[i][j] = 0.0;
    }

    for (int kk = kbeg; kk < kend; kk += 8) {
        float local_max_a = 0.0;
        float local_max_b = 0.0;
        // A 块：A[m=oc, k] = dy[b, oc, hw]（packed half）
        for (int t = 0; t < 4; ++t) {
            int r = t * 8 + ly;
            int m = row_base + r;
            int ki = kk + lx;
            float v = 0.0;
            if (m < OC && ki < kend) {
                int b = ki / ohw;
                int hw = ki - b * ohw;
                v = load_g((b * OC + m) * ohw + hw);
            }
            float16_t hv = float16_t(v);
            sA[r][lx] = hv;
            local_max_a = max(local_max_a, abs((float)hv));
            if (do_db) db_acc[t] += v;
        }
        // B 块：B[k, n] = x[b, ic, oh*S+ky-P, ow*S+kx-P]（packed half）
        for (int t = 0; t < 4; ++t) {
            int e = t * 64 + ly * 8 + lx;
            int r = e >> 5;
            int c = e & 31;
            int n = col_base + c;
            int ki = kk + r;
            float v = 0.0;
            if (n < KK && ki < kend) {
                int b = ki / ohw;
                int rem = ki - b * ohw;
                int oh = rem / OW;
                int ow = rem - oh * OW;
                int ic = n / k2;
                int nr = n - ic * k2;
                int ky = nr / K;
                int kx = nr - ky * K;
                int ih = oh * S + ky - P;
                int iw = ow * S + kx - P;
                if (ih >= 0 && ih < IH && iw >= 0 && iw < IW) {
                    v = load_x((b * IC + ic) * IH * IW + ih * IW + iw);
                }
            }
            float16_t hv = float16_t(v);
            sB[r][c] = hv;
            local_max_b = max(local_max_b, abs((float)hv));
        }
        {
            float wa = WaveActiveMax(local_max_a);
            float wb = WaveActiveMax(local_max_b);
            uint tid = uint(ly) * 8u + uint(lx);  // 组内线性线程号（不能用全局 DTid）
            if ((tid & 31u) == 0u) {
                sTileMaxA[tid >> 5] = wa;
                sTileMaxB[tid >> 5] = wb;
            }
        }
        GroupMemoryBarrierWithGroupSync();
        const bool half_ok =
            (max(sTileMaxA[0], sTileMaxA[1]) * max(sTileMaxB[0], sTileMaxB[1]) <= 60000.0);

        if (half_ok) {
            // native half：half×half 乘积（half2 两条一乘）→ widen float → fp32 累加
            for (int k = 0; k < 8; ++k) {
                for (int i = 0; i < 4; ++i) {
                    float16_t av = sA[lx * 4 + i][k];
                    half2 a2 = half2(av, av);
                    half2 b01 = half2(sB[k][ly * 4 + 0], sB[k][ly * 4 + 1]);
                    half2 b23 = half2(sB[k][ly * 4 + 2], sB[k][ly * 4 + 3]);
                    float2 p01 = (float2)(a2 * b01);
                    float2 p23 = (float2)(a2 * b23);
                    acc[i][0] += p01.x;
                    acc[i][1] += p01.y;
                    acc[i][2] += p23.x;
                    acc[i][3] += p23.y;
                }
            }
        } else {
            // 该 tile 的乘积可能超出 half 范围（loss-scaled 梯度）：整 tile 回退 fp32 乘积
            for (int k = 0; k < 8; ++k) {
                for (int i = 0; i < 4; ++i) {
                    float av = (float)sA[lx * 4 + i][k];
                    for (int j = 0; j < 4; ++j) {
                        acc[i][j] += av * (float)sB[k][ly * 4 + j];
                    }
                }
            }
        }
        GroupMemoryBarrierWithGroupSync();
    }

    // db 行和收口：float shared 暂存（[row][lx]），lx==0 线程对 8 个部分和求和
    if (do_db) {
        for (int t = 0; t < 4; ++t) {
            sDb[t * 8 + ly][lx] = db_acc[t];
        }
        GroupMemoryBarrierWithGroupSync();
        if (lx == 0) {
            for (int t = 0; t < 4; ++t) {
                int r = t * 8 + ly;
                int m = row_base + r;
                if (m < OC) {
                    float s = 0.0;
                    for (int q = 0; q < 8; ++q) s += sDb[r][q];
                    if (db_mode == 1) DBbuf[m] = s;
                    else DBbuf[split * OC + m] = s;
                }
            }
        }
    }

    for (int i = 0; i < 4; ++i) {
        int row = row_base + lx * 4 + i;
        if (row >= OC) continue;
        for (int j = 0; j < 4; ++j) {
            int col = col_base + ly * 4 + j;
            if (col >= KK) continue;
            dWbuf[(split * OC + row) * KK + col] = acc[i][j];
        }
    }
}
)";

} // namespace AI::neural_network::gpu::shaders
