// pose_decode_shader.h - pose_head 解码折叠前/反向计算着色器（GLSL + HLSL，fp32/fp16 packed）
//
// 职责（T2）：
// - 前向：把 pose_head 三尺度原始卷积输出 [N,3K,H_s,W_s] 按尺度拼接并解码为
//   [N,3K,A]，与 CPU forward_multi 逐元素同构：
//     x = (2*x_raw + col) * stride、y = (2*y_raw + row) * stride、vis = sigmoid(vis_raw)
//   通道序 = [k0_x,k0_y,k0_vis,k1_x,...]，锚点序 = 尺度升序内行优先（row*w+col）。
// - 反向：把已解码输出的梯度反解码回各尺度原始输出梯度（x/y 乘 2*stride，
//   vis 乘 v*(1-v)），再交子链 GPU 反向。
// - fp16 packed 变体：读端 unpack、写端半字原子写（约定同 detect_assemble_shader.h）；
//   累加/解码恒 fp32，最后写回按输出 dtype 存储。
//
// 绑定（前向）：u0..u2=尺度原输出（读），u3=解码输出（写）。
// 绑定（反向）：u0=解码输出梯度（读），u1..u3=尺度原输出（读，vis 导数需要），
//              u4..u6=各尺度原输出梯度（写）。
// push_constants（14 槽，int）：
//   [0] total=N*kc*A [1] N [2] kc=3K [3] A [4..6] sp0..sp2 [7..9] w0..w2
//   [10..12] stride0..stride2 [13] vis_logit_grad（1 = vis 反向直通 logit 空间梯度，
//   与 loss.kpt_vis_is_probability 成对；0 = 乘 v(1-v)）
// 线程映射：每解码输出元素一线程（gid < total）。

#pragma once

#include <string>

namespace AI::neural_network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// 前向（GLSL 430）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_pose_decode_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Src0 { float s0[]; };
layout(std430, binding = 1) buffer Src1 { float s1[]; };
layout(std430, binding = 2) buffer Src2 { float s2[]; };
layout(std430, binding = 3) buffer Dst  { float y[]; };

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
uniform int push_constant_1_11;
uniform int push_constant_1_12;
uniform int push_constant_1_13;

void main() {
    uint gid = gl_GlobalInvocationID.x;
    int total = push_constant_1_0;
    int N = push_constant_1_1;
    int kc = push_constant_1_2;
    int A = push_constant_1_3;
    if (total <= 0 || N <= 0 || kc <= 0 || A <= 0 || int(gid) >= total) return;
    int per_sample = kc * A;
    int n = int(gid) / per_sample;
    int rem = int(gid) % per_sample;
    int c = rem / A;
    int a = rem % A;
    int sp0 = push_constant_1_4;
    int sp1 = push_constant_1_5;
    int sp2 = push_constant_1_6;
    int scale = 0;
    int j = a;
    int sp = sp0;
    if (a >= sp0) {
        if (a < sp0 + sp1) { scale = 1; j = a - sp0; sp = sp1; }
        else { scale = 2; j = a - sp0 - sp1; sp = sp2; }
    }
    if (sp <= 0) return;
    int w = (scale == 0) ? push_constant_1_7
          : ((scale == 1) ? push_constant_1_8 : push_constant_1_9);
    int stride = (scale == 0) ? push_constant_1_10
               : ((scale == 1) ? push_constant_1_11 : push_constant_1_12);
    if (w <= 0 || stride <= 0) return;
    int src = (n * kc + c) * sp + j;
    float raw = (scale == 0) ? s0[src] : ((scale == 1) ? s1[src] : s2[src]);
    int dim = c - (c / 3) * 3;
    float outv = 0.0;
    if (dim == 0) {
        outv = (2.0 * raw + float(j % w)) * float(stride);
    } else if (dim == 1) {
        outv = (2.0 * raw + float(j / w)) * float(stride);
    } else {
        outv = 1.0 / (1.0 + exp(-raw));
    }
    y[gid] = outv;
}
)";

inline const char* k_pose_decode_hlsl = R"(
RWStructuredBuffer<float> s0 : register(u0);
RWStructuredBuffer<float> s1 : register(u1);
RWStructuredBuffer<float> s2 : register(u2);
RWStructuredBuffer<float> y  : register(u3);

cbuffer PoseDecodeParams : register(b0) {
    int push_constant_1_0;
    int push_constant_1_1;
    int push_constant_1_2;
    int push_constant_1_3;
    int push_constant_1_4;
    int push_constant_1_5;
    int push_constant_1_6;
    int push_constant_1_7;
    int push_constant_1_8;
    int push_constant_1_9;
    int push_constant_1_10;
    int push_constant_1_11;
    int push_constant_1_12;
    int push_constant_1_13;
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint gid = DTid.x;
    int total = push_constant_1_0;
    int N = push_constant_1_1;
    int kc = push_constant_1_2;
    int A = push_constant_1_3;
    if (total <= 0 || N <= 0 || kc <= 0 || A <= 0 || int(gid) >= total) return;
    int per_sample = kc * A;
    int n = int(gid) / per_sample;
    int rem = int(gid) % per_sample;
    int c = rem / A;
    int a = rem % A;
    int sp0 = push_constant_1_4;
    int sp1 = push_constant_1_5;
    int sp2 = push_constant_1_6;
    int scale = 0;
    int j = a;
    int sp = sp0;
    if (a >= sp0) {
        if (a < sp0 + sp1) { scale = 1; j = a - sp0; sp = sp1; }
        else { scale = 2; j = a - sp0 - sp1; sp = sp2; }
    }
    if (sp <= 0) return;
    int w = (scale == 0) ? push_constant_1_7
          : ((scale == 1) ? push_constant_1_8 : push_constant_1_9);
    int stride = (scale == 0) ? push_constant_1_10
               : ((scale == 1) ? push_constant_1_11 : push_constant_1_12);
    if (w <= 0 || stride <= 0) return;
    int src = (n * kc + c) * sp + j;
    float raw = (scale == 0) ? s0[src] : ((scale == 1) ? s1[src] : s2[src]);
    int dim = c - (c / 3) * 3;
    float outv = 0.0;
    if (dim == 0) {
        outv = (2.0 * raw + (float)(j % w)) * (float)stride;
    } else if (dim == 1) {
        outv = (2.0 * raw + (float)(j / w)) * (float)stride;
    } else {
        outv = 1.0 / (1.0 + exp(-raw));
    }
    y[gid] = outv;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// 前向 fp16 packed（路线 A）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_pose_decode_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Src0 { uint s0[]; };
layout(std430, binding = 1) buffer Src1 { uint s1[]; };
layout(std430, binding = 2) buffer Src2 { uint s2[]; };
layout(std430, binding = 3) buffer Dst  { uint y[]; };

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
uniform int push_constant_1_11;
uniform int push_constant_1_12;
uniform int push_constant_1_13;

float uh(uint w, uint idx) {
    return unpackHalf2x16((idx & 1u) == 0u ? w : (w >> 16)).x;
}
float load_src(int scale, uint idx) {
    if (scale == 0) return uh(s0[idx >> 1], idx);
    if (scale == 1) return uh(s1[idx >> 1], idx);
    return uh(s2[idx >> 1], idx);
}

void main() {
    uint gid = gl_GlobalInvocationID.x;
    int total = push_constant_1_0;
    int N = push_constant_1_1;
    int kc = push_constant_1_2;
    int A = push_constant_1_3;
    if (total <= 0 || N <= 0 || kc <= 0 || A <= 0 || int(gid) >= total) return;
    int per_sample = kc * A;
    int n = int(gid) / per_sample;
    int rem = int(gid) % per_sample;
    int c = rem / A;
    int a = rem % A;
    int sp0 = push_constant_1_4;
    int sp1 = push_constant_1_5;
    int sp2 = push_constant_1_6;
    int scale = 0;
    int j = a;
    int sp = sp0;
    if (a >= sp0) {
        if (a < sp0 + sp1) { scale = 1; j = a - sp0; sp = sp1; }
        else { scale = 2; j = a - sp0 - sp1; sp = sp2; }
    }
    if (sp <= 0) return;
    int w = (scale == 0) ? push_constant_1_7
          : ((scale == 1) ? push_constant_1_8 : push_constant_1_9);
    int stride = (scale == 0) ? push_constant_1_10
               : ((scale == 1) ? push_constant_1_11 : push_constant_1_12);
    if (w <= 0 || stride <= 0) return;
    uint src = uint((n * kc + c) * sp + j);
    float raw = load_src(scale, src);
    int dim = c - (c / 3) * 3;
    float outv = 0.0;
    if (dim == 0) {
        outv = (2.0 * raw + float(j % w)) * float(stride);
    } else if (dim == 1) {
        outv = (2.0 * raw + float(j / w)) * float(stride);
    } else {
        outv = 1.0 / (1.0 + exp(-raw));
    }
    uint h = packHalf2x16(vec2(outv, 0.0)) & 0xFFFFu;
    uint wi = gid >> 1;
    if ((gid & 1u) == 0u) { atomicAnd(y[wi], 0xFFFF0000u); atomicOr(y[wi], h); }
    else                  { atomicAnd(y[wi], 0x0000FFFFu); atomicOr(y[wi], h << 16); }
}
)";

inline const char* k_pose_decode_fp16_hlsl = R"(
RWStructuredBuffer<uint> s0 : register(u0);
RWStructuredBuffer<uint> s1 : register(u1);
RWStructuredBuffer<uint> s2 : register(u2);
RWStructuredBuffer<uint> y  : register(u3);

cbuffer PoseDecodeFp16Params : register(b0) {
    int push_constant_1_0;
    int push_constant_1_1;
    int push_constant_1_2;
    int push_constant_1_3;
    int push_constant_1_4;
    int push_constant_1_5;
    int push_constant_1_6;
    int push_constant_1_7;
    int push_constant_1_8;
    int push_constant_1_9;
    int push_constant_1_10;
    int push_constant_1_11;
    int push_constant_1_12;
    int push_constant_1_13;
}

float uh(uint w, uint idx) {
    return f16tof32(((idx & 1u) == 0u) ? (w & 0xFFFFu) : (w >> 16));
}
float load_src(int scale, uint idx) {
    if (scale == 0) return uh(s0[idx >> 1], idx);
    if (scale == 1) return uh(s1[idx >> 1], idx);
    return uh(s2[idx >> 1], idx);
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint gid = DTid.x;
    int total = push_constant_1_0;
    int N = push_constant_1_1;
    int kc = push_constant_1_2;
    int A = push_constant_1_3;
    if (total <= 0 || N <= 0 || kc <= 0 || A <= 0 || int(gid) >= total) return;
    int per_sample = kc * A;
    int n = int(gid) / per_sample;
    int rem = int(gid) % per_sample;
    int c = rem / A;
    int a = rem % A;
    int sp0 = push_constant_1_4;
    int sp1 = push_constant_1_5;
    int sp2 = push_constant_1_6;
    int scale = 0;
    int j = a;
    int sp = sp0;
    if (a >= sp0) {
        if (a < sp0 + sp1) { scale = 1; j = a - sp0; sp = sp1; }
        else { scale = 2; j = a - sp0 - sp1; sp = sp2; }
    }
    if (sp <= 0) return;
    int w = (scale == 0) ? push_constant_1_7
          : ((scale == 1) ? push_constant_1_8 : push_constant_1_9);
    int stride = (scale == 0) ? push_constant_1_10
               : ((scale == 1) ? push_constant_1_11 : push_constant_1_12);
    if (w <= 0 || stride <= 0) return;
    uint src = (uint)((n * kc + c) * sp + j);
    float raw = load_src(scale, src);
    int dim = c - (c / 3) * 3;
    float outv = 0.0;
    if (dim == 0) {
        outv = (2.0 * raw + (float)(j % w)) * (float)stride;
    } else if (dim == 1) {
        outv = (2.0 * raw + (float)(j / w)) * (float)stride;
    } else {
        outv = 1.0 / (1.0 + exp(-raw));
    }
    uint h = f32tof16(outv) & 0xFFFFu;
    uint wi = gid >> 1;
    if ((gid & 1u) == 0u) { InterlockedAnd(y[wi], 0xFFFF0000u); InterlockedOr(y[wi], h); }
    else                  { InterlockedAnd(y[wi], 0x0000FFFFu); InterlockedOr(y[wi], h << 16); }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// 反向（GLSL 430）：解码输出梯度 → 各尺度原输出梯度
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_pose_decode_bwd_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Gout { float g[]; };
layout(std430, binding = 1) buffer Raw0 { float s0[]; };
layout(std430, binding = 2) buffer Raw1 { float s1[]; };
layout(std430, binding = 3) buffer Raw2 { float s2[]; };
layout(std430, binding = 4) buffer Dx0  { float d0[]; };
layout(std430, binding = 5) buffer Dx1  { float d1[]; };
layout(std430, binding = 6) buffer Dx2  { float d2[]; };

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
uniform int push_constant_1_11;
uniform int push_constant_1_12;
uniform int push_constant_1_13;

void main() {
    uint gid = gl_GlobalInvocationID.x;
    int total = push_constant_1_0;
    int N = push_constant_1_1;
    int kc = push_constant_1_2;
    int A = push_constant_1_3;
    if (total <= 0 || N <= 0 || kc <= 0 || A <= 0 || int(gid) >= total) return;
    int per_sample = kc * A;
    int n = int(gid) / per_sample;
    int rem = int(gid) % per_sample;
    int c = rem / A;
    int a = rem % A;
    int sp0 = push_constant_1_4;
    int sp1 = push_constant_1_5;
    int sp2 = push_constant_1_6;
    int scale = 0;
    int j = a;
    int sp = sp0;
    if (a >= sp0) {
        if (a < sp0 + sp1) { scale = 1; j = a - sp0; sp = sp1; }
        else { scale = 2; j = a - sp0 - sp1; sp = sp2; }
    }
    if (sp <= 0) return;
    int stride = (scale == 0) ? push_constant_1_10
               : ((scale == 1) ? push_constant_1_11 : push_constant_1_12);
    if (stride <= 0) return;
    int src = (n * kc + c) * sp + j;
    float go = g[gid];
    int dim = c - (c / 3) * 3;
    float gx = 0.0;
    if (dim == 0 || dim == 1) {
        gx = go * 2.0 * float(stride);
    } else if (push_constant_1_13 != 0) {
        // 上游是 logit 空间梯度（p-v）：直通到原卷积输出（与 loss 概率口径成对）。
        gx = go;
    } else {
        float raw = (scale == 0) ? s0[src] : ((scale == 1) ? s1[src] : s2[src]);
        float v = 1.0 / (1.0 + exp(-raw));
        gx = go * v * (1.0 - v);
    }
    if (scale == 0) d0[src] = gx;
    else if (scale == 1) d1[src] = gx;
    else d2[src] = gx;
}
)";

inline const char* k_pose_decode_bwd_hlsl = R"(
RWStructuredBuffer<float> g  : register(u0);
RWStructuredBuffer<float> s0 : register(u1);
RWStructuredBuffer<float> s1 : register(u2);
RWStructuredBuffer<float> s2 : register(u3);
RWStructuredBuffer<float> d0 : register(u4);
RWStructuredBuffer<float> d1 : register(u5);
RWStructuredBuffer<float> d2 : register(u6);

cbuffer PoseDecodeBwdParams : register(b0) {
    int push_constant_1_0;
    int push_constant_1_1;
    int push_constant_1_2;
    int push_constant_1_3;
    int push_constant_1_4;
    int push_constant_1_5;
    int push_constant_1_6;
    int push_constant_1_7;
    int push_constant_1_8;
    int push_constant_1_9;
    int push_constant_1_10;
    int push_constant_1_11;
    int push_constant_1_12;
    int push_constant_1_13;
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint gid = DTid.x;
    int total = push_constant_1_0;
    int N = push_constant_1_1;
    int kc = push_constant_1_2;
    int A = push_constant_1_3;
    if (total <= 0 || N <= 0 || kc <= 0 || A <= 0 || int(gid) >= total) return;
    int per_sample = kc * A;
    int n = int(gid) / per_sample;
    int rem = int(gid) % per_sample;
    int c = rem / A;
    int a = rem % A;
    int sp0 = push_constant_1_4;
    int sp1 = push_constant_1_5;
    int sp2 = push_constant_1_6;
    int scale = 0;
    int j = a;
    int sp = sp0;
    if (a >= sp0) {
        if (a < sp0 + sp1) { scale = 1; j = a - sp0; sp = sp1; }
        else { scale = 2; j = a - sp0 - sp1; sp = sp2; }
    }
    if (sp <= 0) return;
    int stride = (scale == 0) ? push_constant_1_10
               : ((scale == 1) ? push_constant_1_11 : push_constant_1_12);
    if (stride <= 0) return;
    int src = (n * kc + c) * sp + j;
    float go = g[gid];
    int dim = c - (c / 3) * 3;
    float gx = 0.0;
    if (dim == 0 || dim == 1) {
        gx = go * 2.0 * (float)stride;
    } else if (push_constant_1_13 != 0) {
        // 上游是 logit 空间梯度（p-v）：直通到原卷积输出（与 loss 概率口径成对）。
        gx = go;
    } else {
        float raw = (scale == 0) ? s0[src] : ((scale == 1) ? s1[src] : s2[src]);
        float v = 1.0 / (1.0 + exp(-raw));
        gx = go * v * (1.0 - v);
    }
    if (scale == 0) d0[src] = gx;
    else if (scale == 1) d1[src] = gx;
    else d2[src] = gx;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// 反向 fp16 packed（路线 A）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_pose_decode_bwd_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Gout { uint g[]; };
layout(std430, binding = 1) buffer Raw0 { uint s0[]; };
layout(std430, binding = 2) buffer Raw1 { uint s1[]; };
layout(std430, binding = 3) buffer Raw2 { uint s2[]; };
layout(std430, binding = 4) buffer Dx0  { uint d0[]; };
layout(std430, binding = 5) buffer Dx1  { uint d1[]; };
layout(std430, binding = 6) buffer Dx2  { uint d2[]; };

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
uniform int push_constant_1_11;
uniform int push_constant_1_12;
uniform int push_constant_1_13;

float uh(uint w, uint idx) {
    return unpackHalf2x16((idx & 1u) == 0u ? w : (w >> 16)).x;
}
void store_half(int scale, uint idx, float val) {
    uint h = packHalf2x16(vec2(val, 0.0)) & 0xFFFFu;
    uint wi = idx >> 1;
    if (scale == 0) {
        if ((idx & 1u) == 0u) { atomicAnd(d0[wi], 0xFFFF0000u); atomicOr(d0[wi], h); }
        else                  { atomicAnd(d0[wi], 0x0000FFFFu); atomicOr(d0[wi], h << 16); }
    } else if (scale == 1) {
        if ((idx & 1u) == 0u) { atomicAnd(d1[wi], 0xFFFF0000u); atomicOr(d1[wi], h); }
        else                  { atomicAnd(d1[wi], 0x0000FFFFu); atomicOr(d1[wi], h << 16); }
    } else {
        if ((idx & 1u) == 0u) { atomicAnd(d2[wi], 0xFFFF0000u); atomicOr(d2[wi], h); }
        else                  { atomicAnd(d2[wi], 0x0000FFFFu); atomicOr(d2[wi], h << 16); }
    }
}

void main() {
    uint gid = gl_GlobalInvocationID.x;
    int total = push_constant_1_0;
    int N = push_constant_1_1;
    int kc = push_constant_1_2;
    int A = push_constant_1_3;
    if (total <= 0 || N <= 0 || kc <= 0 || A <= 0 || int(gid) >= total) return;
    int per_sample = kc * A;
    int n = int(gid) / per_sample;
    int rem = int(gid) % per_sample;
    int c = rem / A;
    int a = rem % A;
    int sp0 = push_constant_1_4;
    int sp1 = push_constant_1_5;
    int sp2 = push_constant_1_6;
    int scale = 0;
    int j = a;
    int sp = sp0;
    if (a >= sp0) {
        if (a < sp0 + sp1) { scale = 1; j = a - sp0; sp = sp1; }
        else { scale = 2; j = a - sp0 - sp1; sp = sp2; }
    }
    if (sp <= 0) return;
    int stride = (scale == 0) ? push_constant_1_10
               : ((scale == 1) ? push_constant_1_11 : push_constant_1_12);
    if (stride <= 0) return;
    uint src = uint((n * kc + c) * sp + j);
    float go = uh(g[gid >> 1], gid);
    int dim = c - (c / 3) * 3;
    float gx = 0.0;
    if (dim == 0 || dim == 1) {
        gx = go * 2.0 * float(stride);
    } else if (push_constant_1_13 != 0) {
        // 上游是 logit 空间梯度（p-v）：直通到原卷积输出（与 loss 概率口径成对）。
        gx = go;
    } else {
        float raw = 0.0;
        if (scale == 0) raw = uh(s0[src >> 1], src);
        else if (scale == 1) raw = uh(s1[src >> 1], src);
        else raw = uh(s2[src >> 1], src);
        float v = 1.0 / (1.0 + exp(-raw));
        gx = go * v * (1.0 - v);
    }
    store_half(scale, src, gx);
}
)";

inline const char* k_pose_decode_bwd_fp16_hlsl = R"(
RWStructuredBuffer<uint> g  : register(u0);
RWStructuredBuffer<uint> s0 : register(u1);
RWStructuredBuffer<uint> s1 : register(u2);
RWStructuredBuffer<uint> s2 : register(u3);
RWStructuredBuffer<uint> d0 : register(u4);
RWStructuredBuffer<uint> d1 : register(u5);
RWStructuredBuffer<uint> d2 : register(u6);

cbuffer PoseDecodeBwdFp16Params : register(b0) {
    int push_constant_1_0;
    int push_constant_1_1;
    int push_constant_1_2;
    int push_constant_1_3;
    int push_constant_1_4;
    int push_constant_1_5;
    int push_constant_1_6;
    int push_constant_1_7;
    int push_constant_1_8;
    int push_constant_1_9;
    int push_constant_1_10;
    int push_constant_1_11;
    int push_constant_1_12;
    int push_constant_1_13;
}

float uh(uint w, uint idx) {
    return f16tof32(((idx & 1u) == 0u) ? (w & 0xFFFFu) : (w >> 16));
}
void store_half(int scale, uint idx, float val) {
    uint h = f32tof16(val) & 0xFFFFu;
    uint wi = idx >> 1;
    if (scale == 0) {
        if ((idx & 1u) == 0u) { InterlockedAnd(d0[wi], 0xFFFF0000u); InterlockedOr(d0[wi], h); }
        else                  { InterlockedAnd(d0[wi], 0x0000FFFFu); InterlockedOr(d0[wi], h << 16); }
    } else if (scale == 1) {
        if ((idx & 1u) == 0u) { InterlockedAnd(d1[wi], 0xFFFF0000u); InterlockedOr(d1[wi], h); }
        else                  { InterlockedAnd(d1[wi], 0x0000FFFFu); InterlockedOr(d1[wi], h << 16); }
    } else {
        if ((idx & 1u) == 0u) { InterlockedAnd(d2[wi], 0xFFFF0000u); InterlockedOr(d2[wi], h); }
        else                  { InterlockedAnd(d2[wi], 0x0000FFFFu); InterlockedOr(d2[wi], h << 16); }
    }
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint gid = DTid.x;
    int total = push_constant_1_0;
    int N = push_constant_1_1;
    int kc = push_constant_1_2;
    int A = push_constant_1_3;
    if (total <= 0 || N <= 0 || kc <= 0 || A <= 0 || int(gid) >= total) return;
    int per_sample = kc * A;
    int n = int(gid) / per_sample;
    int rem = int(gid) % per_sample;
    int c = rem / A;
    int a = rem % A;
    int sp0 = push_constant_1_4;
    int sp1 = push_constant_1_5;
    int sp2 = push_constant_1_6;
    int scale = 0;
    int j = a;
    int sp = sp0;
    if (a >= sp0) {
        if (a < sp0 + sp1) { scale = 1; j = a - sp0; sp = sp1; }
        else { scale = 2; j = a - sp0 - sp1; sp = sp2; }
    }
    if (sp <= 0) return;
    int stride = (scale == 0) ? push_constant_1_10
               : ((scale == 1) ? push_constant_1_11 : push_constant_1_12);
    if (stride <= 0) return;
    uint src = (uint)((n * kc + c) * sp + j);
    float go = uh(g[gid >> 1], gid);
    int dim = c - (c / 3) * 3;
    float gx = 0.0;
    if (dim == 0 || dim == 1) {
        gx = go * 2.0 * (float)stride;
    } else if (push_constant_1_13 != 0) {
        // 上游是 logit 空间梯度（p-v）：直通到原卷积输出（与 loss 概率口径成对）。
        gx = go;
    } else {
        float raw = 0.0;
        if (scale == 0) raw = uh(s0[src >> 1], src);
        else if (scale == 1) raw = uh(s1[src >> 1], src);
        else raw = uh(s2[src >> 1], src);
        float v = 1.0 / (1.0 + exp(-raw));
        gx = go * v * (1.0 - v);
    }
    store_half(scale, src, gx);
}
)";

} // namespace AI::neural_network::gpu::shaders
