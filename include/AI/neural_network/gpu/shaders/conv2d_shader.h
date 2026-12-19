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

} // namespace AI::neural_network::gpu::shaders
