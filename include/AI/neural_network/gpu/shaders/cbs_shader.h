// cbs_shader.h - Conv+BN+SiLU 融合算子推理态 GPU 计算着色器（GLSL）
//
// 职责：
// - 推理态单 pass：权重已预合成（W'=γ·inv_std·W, b'=γ·inv_std·(b-μ)+β）前提下，
//   逐输出像素做 conv(y=W'x+b') + SiLU，消除独立 BN/SiLU CPU 断点。
// - 每线程一个输出像素，参照 conv2d_shader.h 前向内积结构
// 【约束】uniform必须命名为push_constant_1_N，全部为int类型（旧框架约束）
//
// 说明：训练态由融合算子委托子链 forward_device（conv2d→bn→silu 各自的 GPU 核），
//       故本 shader 仅覆盖推理态单 pass。

#pragma once

#include <string>

namespace AI::neural_network::gpu::shaders {

// Conv2d + BN(预折) + SiLU 前向单 pass
// binding: [0]=W'(OC,IC,K,K), [1]=input(N,IC,IH,IW), [2]=bias'(OC), [3]=output(N,OC,OH,OW)
// push_constants: [0]=OC,[1]=IC,[2]=K,[3]=OH,[4]=OW,[5]=IH,[6]=IW,[7]=S,[8]=P,[12]=N
inline const char* k_conv_bn_silu_forward_glsl = R"(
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
                    sum += X[((bidx * IC + ic) * IH + in_y) * IW + in_x]
                         * W[((oc * IC + ic) * K + ky) * K + kx];
                }
            }
        }
    }

    // SiLU：y = z * sigmoid(z)
    float sig = 1.0 / (1.0 + exp(-sum));
    Y[((bidx * OC + oc) * OH + oy) * OW + ox] = sum * sig;
}
)";

// Conv2d + BN(预折) + SiLU 前向单 pass（HLSL，DX12 原生，RHI 就繁）
// 与 GLSL 版逻辑逐字对应。DX12 反射按 cbuffer 尺寸建根常量，故含 push_constant_1_12 的
// 索引跳跃需显式补齐 9/10/11 三个占位成员，使 cbuffer 为 13 槽，与 CPU 打包的 13 个
// uint（conv_bn_silu_operator.cpp）一一对应，避免索引 12（N）错位读到占位 0。
// binding: u0=W'(OC,IC,K,K), u1=input(N,IC,IH,IW), u2=bias'(OC), u3=output(N,OC,OH,OW)
inline const char* k_conv_bn_silu_forward_hlsl = R"(
RWStructuredBuffer<float> Wbuf : register(u0);
RWStructuredBuffer<float> Xbuf : register(u1);
RWStructuredBuffer<float> bbuf : register(u2);
RWStructuredBuffer<float> Ybuf : register(u3);

cbuffer ConvBNSiLUParams : register(b0) {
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
    for (int ic = 0; ic < IC; ic++) {
        for (int ky = 0; ky < K; ky++) {
            for (int kx = 0; kx < K; kx++) {
                int in_y = oy * S + ky - P;
                int in_x = ox * S + kx - P;
                if (in_y >= 0 && in_y < IH && in_x >= 0 && in_x < IW) {
                    sum += Xbuf[((bidx * IC + ic) * IH + in_y) * IW + in_x]
                         * Wbuf[((oc * IC + ic) * K + ky) * K + kx];
                }
            }
        }
    }

    // SiLU：y = z * sigmoid(z)
    float sig = 1.0 / (1.0 + exp(-sum));
    Ybuf[((bidx * OC + oc) * OH + oy) * OW + ox] = sum * sig;
}
)";

// Conv2d + BN(预折) + SiLU 前向单 pass（GLSL，fp16 存储变体 = 路线 A）
// 语义与 fp32 版逐字对应，仅存储层不同：packed half 存取 + fp32 累加/计算（路线 A）。
// - binding 0/1/2/3 全部为 packed half，以 uint word 承载，逐半字解包（同 conv2d fp16 变体）
// - 输出：相邻两个输出元素共享一个 word ⇒ And/Or 半字掩码写（每元素仍由单线程写）
// - push_constants 槽位与 fp32 版完全一致（CPU 打包的 13 个 uint 结构不变）
inline const char* k_conv_bn_silu_forward_fp16_glsl = R"(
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
                    sum += load_x(((bidx * IC + ic) * IH + in_y) * IW + in_x)
                         * load_w(((oc * IC + ic) * K + ky) * K + kx);
                }
            }
        }
    }

    // SiLU：y = z * sigmoid(z)
    float sig = 1.0 / (1.0 + exp(-sum));
    float yval = sum * sig;

    // 输出 pack：相邻两元素共 word，半字掩码写（每元素单写者）
    int yidx = ((bidx * OC + oc) * OH + oy) * OW + ox;
    uint h = packHalf2x16(vec2(yval, 0.0)) & 0xFFFFu;
    uint wi = uint(yidx >> 1);
    if ((yidx & 1) == 0) { atomicAnd(Y[wi], 0xFFFF0000u); atomicOr(Y[wi], h); }
    else                 { atomicAnd(Y[wi], 0x0000FFFFu); atomicOr(Y[wi], h << 16); }
}
)";

// Conv2d + BN(预折) + SiLU 前向单 pass（HLSL，fp16 存储变体 = 路线 A）
// 与 GLSL fp16 版逐字对应。cbuffer 仍为 13 个 int（含 9/10/11 三个占位），
// 与 CPU 打包的 13 个 uint 一一对应，勿破坏索引 12（N）的对齐。
inline const char* k_conv_bn_silu_forward_fp16_hlsl = R"(
RWStructuredBuffer<uint> Wbuf : register(u0);
RWStructuredBuffer<uint> Xbuf : register(u1);
RWStructuredBuffer<uint> bbuf : register(u2);
RWStructuredBuffer<uint> Ybuf : register(u3);

cbuffer ConvBNSiLUParams : register(b0) {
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

    // SiLU：y = z * sigmoid(z)
    float sig = 1.0 / (1.0 + exp(-sum));
    store1(Ybuf, ((bidx * OC + oc) * OH + oy) * OW + ox, sum * sig);
}
)";

} // namespace AI::neural_network::gpu::shaders