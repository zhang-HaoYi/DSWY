// attention_shader.h - 多头注意力算子 GPU 计算着色器（GLSL + HLSL）
//
// 职责：
// - 前向：scores / softmax / context（QKV 与输出投影复用 dense GEMM 着色器）
// - 反向：dA+dV / dsoftmax_jacobian / dQ+dK / dQKV scatter（参数梯度与 dX 复用 dense 反向）
//
// 数据布局约定（全部行主序）：
// - X / merged / dOut / dMerged / dX : [B, T, E]
// - QKV / dQKV                       : [B, T, 3E]，q/k/v 按通道段切分
//     q 通道 e ∈ [0, E)    → 特征索引 e
//     k 通道 e ∈ [E, 2E)   → 特征索引 e-E
//     v 通道 e ∈ [2E, 3E)  → 特征索引 e-2E
//   多头映射：特征 e → head = e / hd，local d = e % hd（与 CPU forward 一致）
// - Scores / Attn / dScores / dAttn : [B, H, T, T]
// - dQ / dK / dV                    : [B, H, T, hd]
//
// 缩放：scores 在 kernel 内乘 1/sqrt(hd)（与 CPU「gemm 后乘 scale 再 softmax」对齐）。
// softmax 数值稳定：行内减 max（与 CPU 对齐）。
//
// 【约束】uniform 必须命名为 push_constant_1_N，全部 int 类型
// 【精度】fp32 18 常量 + fp16 packed 变体（路线 A：读写 packed half、
//         计算升 float 累加，对齐仓内「shader 内累加 FP32」铁律 / R15）。
//         写端 odd/even 原子半字（atomicAnd+atomicOr / InterlockedAnd+Or，
//         对照 dense/concat fp16 模式）。参数梯度 dW/db 恒 fp32 plain
//         （复用 dense fp16 变体，本文件不含 GEMM fp16 kernel）。
// 【dropout】训练态掩码乘法走 k_attn_mask_mul_*（mask 恒 fp32 plain）。

#pragma once

#include <string>

namespace AI::neural_network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// 前向 scores：S[b,h,t,t'] = (1/sqrt(hd)) * sum_d Q[b,h,t,d] * K[b,h,t',d]
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=qkv[B,T,3E], [1]=scores[B,H,T,T]
// push_constants: [0]=B, [1]=H, [2]=T, [3]=hd
// grid: x = B*H*T*T（每线程一个 scores 元素）
inline const char* k_attn_scores_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Qkv   { float qkv[]; };
layout(std430, binding = 1) buffer Scores{ float s[]; };

uniform int push_constant_1_0;  // B
uniform int push_constant_1_1;  // H
uniform int push_constant_1_2;  // T
uniform int push_constant_1_3;  // hd

void main() {
    uint idx = gl_GlobalInvocationID.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int E = H * hd;
    int total = B * H * T * T;
    if (int(idx) >= total) return;

    int tt = int(idx) % T;              // t'
    int t  = (int(idx) / T) % T;        // t
    int h  = (int(idx) / (T * T)) % H;
    int b  = int(idx) / (T * T * H);

    float scale = inversesqrt(float(hd));
    float sum = 0.0;
    for (int d = 0; d < hd; ++d) {
        int feat = h * hd + d;
        float qv = qkv[(b * T + t) * (3 * E) + feat];
        float kv = qkv[(b * T + tt) * (3 * E) + E + feat];
        sum += qv * kv;
    }
    s[idx] = sum * scale;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// 前向行 softmax（数值稳定：减 max）：A[b,h,t,:] = softmax(S[b,h,t,:])
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=scores[B,H,T,T], [1]=attn[B,H,T,T]（可与 scores 同缓冲原地写，
//          但本实现分写避免读写同缓冲跨线程依赖）
// push_constants: [0]=B, [1]=H, [2]=T, [3]=0（占位对齐）
// grid: x = B*H*T（每线程一行）
inline const char* k_attn_softmax_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Scores { float s[]; };
layout(std430, binding = 1) buffer Attn   { float a[]; };

uniform int push_constant_1_0;  // B
uniform int push_constant_1_1;  // H
uniform int push_constant_1_2;  // T
uniform int push_constant_1_3;  // 占位

void main() {
    uint row = gl_GlobalInvocationID.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int rows = B * H * T;
    if (int(row) >= rows) return;

    int base = int(row) * T;
    float mx = s[base];
    for (int c = 1; c < T; ++c) {
        mx = max(mx, s[base + c]);
    }
    float sum = 0.0;
    for (int c = 0; c < T; ++c) {
        float ex = exp(s[base + c] - mx);
        a[base + c] = ex;
        sum += ex;
    }
    float inv = 1.0 / sum;
    for (int c = 0; c < T; ++c) {
        a[base + c] *= inv;
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// 前向 context：M[b,t,h*hd+d] = sum_t' A[b,h,t,t'] * V[b,h,t',d]
// （直接写合并头布局 [B,T,E]，省去独立 permute）
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=attn[B,H,T,T], [1]=qkv[B,T,3E], [2]=merged[B,T,E]
// push_constants: [0]=B, [1]=H, [2]=T, [3]=hd, [4]=E
// grid: x = B*T*E（每线程一个 merged 元素）
inline const char* k_attn_context_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Attn   { float a[]; };
layout(std430, binding = 1) buffer Qkv    { float qkv[]; };
layout(std430, binding = 2) buffer Merged { float m[]; };

uniform int push_constant_1_0;  // B
uniform int push_constant_1_1;  // H
uniform int push_constant_1_2;  // T
uniform int push_constant_1_3;  // hd
uniform int push_constant_1_4;  // E

void main() {
    uint idx = gl_GlobalInvocationID.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int E = push_constant_1_4;
    if (int(idx) >= B * T * E) return;

    int feat = int(idx) % E;
    int t    = (int(idx) / E) % T;
    int b    = int(idx) / (T * E);
    int h    = feat / hd;
    int d    = feat % hd;

    float sum = 0.0;
    for (int tp = 0; tp < T; ++tp) {
        float av = a[((b * H + h) * T + t) * T + tp];
        float vv = qkv[(b * T + tp) * (3 * E) + 2 * E + h * hd + d];
        sum += av * vv;
    }
    m[idx] = sum;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// 反向 dA：dA[b,h,t,t'] = sum_d dCtx[b,h,t,d] * V[b,h,t',d]
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=dCtx[B,H,T,hd], [1]=qkv[B,T,3E], [2]=dAttn[B,H,T,T]
// push_constants: [0]=B, [1]=H, [2]=T, [3]=hd
// grid: x = B*H*T*T
inline const char* k_attn_bwd_dattn_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer DCtx  { float dc[]; };
layout(std430, binding = 1) buffer Qkv   { float qkv[]; };
layout(std430, binding = 2) buffer DAttn { float da[]; };

uniform int push_constant_1_0;  // B
uniform int push_constant_1_1;  // H
uniform int push_constant_1_2;  // T
uniform int push_constant_1_3;  // hd

void main() {
    uint idx = gl_GlobalInvocationID.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int E = H * hd;
    int total = B * H * T * T;
    if (int(idx) >= total) return;

    int tp = int(idx) % T;
    int t  = (int(idx) / T) % T;
    int h  = (int(idx) / (T * T)) % H;
    int b  = int(idx) / (T * T * H);

    float sum = 0.0;
    for (int d = 0; d < hd; ++d) {
        float dv = dc[((b * H + h) * T + t) * hd + d];
        float vv = qkv[(b * T + tp) * (3 * E) + 2 * E + h * hd + d];
        sum += dv * vv;
    }
    da[idx] = sum;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// 反向 dV：dV[b,h,t,d] = sum_t' A[b,h,t',t] * dCtx[b,h,t',d]
// （A^T @ dCtx；A 行主序 [T,T]，转置访问 A[t',t]）
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=attn[B,H,T,T], [1]=dCtx[B,H,T,hd], [2]=dV[B,H,T,hd]
// push_constants: [0]=B, [1]=H, [2]=T, [3]=hd
// grid: x = B*H*T*hd
inline const char* k_attn_bwd_dv_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Attn { float a[]; };
layout(std430, binding = 1) buffer DCtx { float dc[]; };
layout(std430, binding = 2) buffer DV   { float dv[]; };

uniform int push_constant_1_0;  // B
uniform int push_constant_1_1;  // H
uniform int push_constant_1_2;  // T
uniform int push_constant_1_3;  // hd

void main() {
    uint idx = gl_GlobalInvocationID.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int total = B * H * T * hd;
    if (int(idx) >= total) return;

    int d = int(idx) % hd;
    int t = (int(idx) / hd) % T;
    int h = (int(idx) / (hd * T)) % H;
    int b = int(idx) / (hd * T * H);

    // dV[t,d] = sum_{t'} A[t',t] * dCtx[t',d]
    float sum = 0.0;
    for (int tp = 0; tp < T; ++tp) {
        float av = a[((b * H + h) * T + tp) * T + t];  // A[t', t]
        float dv = dc[((b * H + h) * T + tp) * hd + d];
        sum += av * dv;
    }
    dv[idx] = sum;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// 反向 softmax Jacobian + scale：dS = scale * A ⊙ (dA - sum_c(A ⊙ dA)_row)
// （dropout 时 GPU 路径不启用；mask≡1）
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=attn[B,H,T,T], [1]=dAttn[B,H,T,T], [2]=dScores[B,H,T,T]
// push_constants: [0]=B, [1]=H, [2]=T, [3]=hd
// grid: x = B*H*T（每线程一行）
inline const char* k_attn_bwd_dsoftmax_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Attn    { float a[]; };
layout(std430, binding = 1) buffer DAttn   { float da[]; };
layout(std430, binding = 2) buffer DScores { float ds[]; };

uniform int push_constant_1_0;  // B
uniform int push_constant_1_1;  // H
uniform int push_constant_1_2;  // T
uniform int push_constant_1_3;  // hd

void main() {
    uint row = gl_GlobalInvocationID.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int rows = B * H * T;
    if (int(row) >= rows) return;

    float scale = inversesqrt(float(hd));
    int base = int(row) * T;
    float dot = 0.0;
    for (int c = 0; c < T; ++c) {
        dot += a[base + c] * da[base + c];
    }
    for (int c = 0; c < T; ++c) {
        ds[base + c] = a[base + c] * (da[base + c] - dot) * scale;
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// 反向 dQ：dQ[b,h,t,d] = sum_t' dS[b,h,t,t'] * K[b,h,t',d]
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=dScores[B,H,T,T], [1]=qkv[B,T,3E], [2]=dQ[B,H,T,hd]
// push_constants: [0]=B, [1]=H, [2]=T, [3]=hd
// grid: x = B*H*T*hd
inline const char* k_attn_bwd_dq_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer DScores { float ds[]; };
layout(std430, binding = 1) buffer Qkv     { float qkv[]; };
layout(std430, binding = 2) buffer DQ      { float dq[]; };

uniform int push_constant_1_0;  // B
uniform int push_constant_1_1;  // H
uniform int push_constant_1_2;  // T
uniform int push_constant_1_3;  // hd

void main() {
    uint idx = gl_GlobalInvocationID.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int E = H * hd;
    int total = B * H * T * hd;
    if (int(idx) >= total) return;

    int d = int(idx) % hd;
    int t = (int(idx) / hd) % T;
    int h = (int(idx) / (hd * T)) % H;
    int b = int(idx) / (hd * T * H);

    float sum = 0.0;
    for (int tp = 0; tp < T; ++tp) {
        float sv = ds[((b * H + h) * T + t) * T + tp];
        float kv = qkv[(b * T + tp) * (3 * E) + E + h * hd + d];
        sum += sv * kv;
    }
    dq[idx] = sum;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// 反向 dK：dK[b,h,t',d] = sum_t dS[b,h,t,t'] * Q[b,h,t,d]
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=dScores[B,H,T,T], [1]=qkv[B,T,3E], [2]=dK[B,H,T,hd]
// push_constants: [0]=B, [1]=H, [2]=T, [3]=hd
// grid: x = B*H*T*hd
inline const char* k_attn_bwd_dk_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer DScores { float ds[]; };
layout(std430, binding = 1) buffer Qkv     { float qkv[]; };
layout(std430, binding = 2) buffer DK      { float dk[]; };

uniform int push_constant_1_0;  // B
uniform int push_constant_1_1;  // H
uniform int push_constant_1_2;  // T
uniform int push_constant_1_3;  // hd

void main() {
    uint idx = gl_GlobalInvocationID.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int E = H * hd;
    int total = B * H * T * hd;
    if (int(idx) >= total) return;

    int d = int(idx) % hd;
    int tp = (int(idx) / hd) % T;
    int h  = (int(idx) / (hd * T)) % H;
    int b  = int(idx) / (hd * T * H);

    float sum = 0.0;
    for (int t = 0; t < T; ++t) {
        float sv = ds[((b * H + h) * T + t) * T + tp];
        float qv = qkv[(b * T + t) * (3 * E) + h * hd + d];
        sum += sv * qv;
    }
    dk[idx] = sum;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// 反向 scatter：dQKV[b,t,:] ← 拼接 dQ/dK/dV（多头视图 → 通道布局）
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=dQ[B,H,T,hd], [1]=dK[B,H,T,hd], [2]=dV[B,H,T,hd], [3]=dQKV[B,T,3E]
// push_constants: [0]=B, [1]=H, [2]=T, [3]=hd, [4]=E
// grid: x = B*T*3E
inline const char* k_attn_bwd_scatter_dqkv_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer DQ    { float dq[]; };
layout(std430, binding = 1) buffer DK    { float dk[]; };
layout(std430, binding = 2) buffer DV    { float dv[]; };
layout(std430, binding = 3) buffer DQkv  { float dqkv[]; };

uniform int push_constant_1_0;  // B
uniform int push_constant_1_1;  // H
uniform int push_constant_1_2;  // T
uniform int push_constant_1_3;  // hd
uniform int push_constant_1_4;  // E

void main() {
    uint idx = gl_GlobalInvocationID.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int E = push_constant_1_4;
    if (int(idx) >= B * T * 3 * E) return;

    int e3 = int(idx) % (3 * E);
    int t  = (int(idx) / (3 * E)) % T;
    int b  = int(idx) / (3 * E * T);

    int feat;
    int which;  // 0=q, 1=k, 2=v
    if (e3 < E) {
        feat = e3;
        which = 0;
    } else if (e3 < 2 * E) {
        feat = e3 - E;
        which = 1;
    } else {
        feat = e3 - 2 * E;
        which = 2;
    }
    int h = feat / hd;
    int d = feat % hd;
    int hoff = ((b * H + h) * T + t) * hd + d;

    float v = (which == 0) ? dq[hoff] : ((which == 1) ? dk[hoff] : dv[hoff]);
    dqkv[idx] = v;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// HLSL 变体（DX12 原生；push constant 命名与 GLSL 对齐，cbuffer 补齐到 8 int）
// ═══════════════════════════════════════════════════════════════════════════

inline const char* k_attn_scores_hlsl = R"(
RWStructuredBuffer<float> qkv : register(u0);
RWStructuredBuffer<float> s   : register(u1);

cbuffer AttnScoresParams : register(b0) {
    int push_constant_1_0;  // B
    int push_constant_1_1;  // H
    int push_constant_1_2;  // T
    int push_constant_1_3;  // hd
    int push_constant_1_4;
    int push_constant_1_5;
    int push_constant_1_6;
    int push_constant_1_7;
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int E = H * hd;
    int total = B * H * T * T;
    if ((int)idx >= total) return;

    int tt = (int)idx % T;
    int t  = ((int)idx / T) % T;
    int h  = ((int)idx / (T * T)) % H;
    int b  = (int)idx / (T * T * H);

    float scale = rsqrt((float)hd);
    float sum = 0.0;
    for (int d = 0; d < hd; ++d) {
        int feat = h * hd + d;
        float qv = qkv[(b * T + t) * (3 * E) + feat];
        float kv = qkv[(b * T + tt) * (3 * E) + E + feat];
        sum += qv * kv;
    }
    s[idx] = sum * scale;
}
)";

inline const char* k_attn_softmax_hlsl = R"(
RWStructuredBuffer<float> s : register(u0);
RWStructuredBuffer<float> a : register(u1);

cbuffer AttnSoftmaxParams : register(b0) {
    int push_constant_1_0;  // B
    int push_constant_1_1;  // H
    int push_constant_1_2;  // T
    int push_constant_1_3;
    int push_constant_1_4;
    int push_constant_1_5;
    int push_constant_1_6;
    int push_constant_1_7;
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint row = DTid.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int rows = B * H * T;
    if ((int)row >= rows) return;

    int base = (int)row * T;
    float mx = s[base];
    for (int c = 1; c < T; ++c) {
        mx = max(mx, s[base + c]);
    }
    float sum = 0.0;
    for (int c = 0; c < T; ++c) {
        float ex = exp(s[base + c] - mx);
        a[base + c] = ex;
        sum += ex;
    }
    float inv = 1.0 / sum;
    for (int c = 0; c < T; ++c) {
        a[base + c] *= inv;
    }
}
)";

inline const char* k_attn_context_hlsl = R"(
RWStructuredBuffer<float> a   : register(u0);
RWStructuredBuffer<float> qkv : register(u1);
RWStructuredBuffer<float> m   : register(u2);

cbuffer AttnContextParams : register(b0) {
    int push_constant_1_0;  // B
    int push_constant_1_1;  // H
    int push_constant_1_2;  // T
    int push_constant_1_3;  // hd
    int push_constant_1_4;  // E
    int push_constant_1_5;
    int push_constant_1_6;
    int push_constant_1_7;
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int E = push_constant_1_4;
    if ((int)idx >= B * T * E) return;

    int feat = (int)idx % E;
    int t    = ((int)idx / E) % T;
    int b    = (int)idx / (T * E);
    int h    = feat / hd;
    int d    = feat % hd;

    float sum = 0.0;
    for (int tp = 0; tp < T; ++tp) {
        float av = a[((b * H + h) * T + t) * T + tp];
        float vv = qkv[(b * T + tp) * (3 * E) + 2 * E + h * hd + d];
        sum += av * vv;
    }
    m[idx] = sum;
}
)";

inline const char* k_attn_bwd_dattn_hlsl = R"(
RWStructuredBuffer<float> dc  : register(u0);
RWStructuredBuffer<float> qkv : register(u1);
RWStructuredBuffer<float> da  : register(u2);

cbuffer AttnBwdDAttnParams : register(b0) {
    int push_constant_1_0;  // B
    int push_constant_1_1;  // H
    int push_constant_1_2;  // T
    int push_constant_1_3;  // hd
    int push_constant_1_4;
    int push_constant_1_5;
    int push_constant_1_6;
    int push_constant_1_7;
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int E = H * hd;
    int total = B * H * T * T;
    if ((int)idx >= total) return;

    int tp = (int)idx % T;
    int t  = ((int)idx / T) % T;
    int h  = ((int)idx / (T * T)) % H;
    int b  = (int)idx / (T * T * H);

    float sum = 0.0;
    for (int d = 0; d < hd; ++d) {
        float dv = dc[((b * H + h) * T + t) * hd + d];
        float vv = qkv[(b * T + tp) * (3 * E) + 2 * E + h * hd + d];
        sum += dv * vv;
    }
    da[idx] = sum;
}
)";

inline const char* k_attn_bwd_dv_hlsl = R"(
RWStructuredBuffer<float> a  : register(u0);
RWStructuredBuffer<float> dc : register(u1);
RWStructuredBuffer<float> dv : register(u2);

cbuffer AttnBwdDVParams : register(b0) {
    int push_constant_1_0;  // B
    int push_constant_1_1;  // H
    int push_constant_1_2;  // T
    int push_constant_1_3;  // hd
    int push_constant_1_4;
    int push_constant_1_5;
    int push_constant_1_6;
    int push_constant_1_7;
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int total = B * H * T * hd;
    if ((int)idx >= total) return;

    int d = (int)idx % hd;
    int t = ((int)idx / hd) % T;
    int h = ((int)idx / (hd * T)) % H;
    int b = (int)idx / (hd * T * H);

    float sum = 0.0;
    for (int tp = 0; tp < T; ++tp) {
        float av = a[((b * H + h) * T + tp) * T + t];
        float dv_ = dc[((b * H + h) * T + tp) * hd + d];
        sum += av * dv_;
    }
    dv[idx] = sum;
}
)";

inline const char* k_attn_bwd_dsoftmax_hlsl = R"(
RWStructuredBuffer<float> a  : register(u0);
RWStructuredBuffer<float> da : register(u1);
RWStructuredBuffer<float> ds : register(u2);

cbuffer AttnBwdDSoftmaxParams : register(b0) {
    int push_constant_1_0;  // B
    int push_constant_1_1;  // H
    int push_constant_1_2;  // T
    int push_constant_1_3;  // hd
    int push_constant_1_4;
    int push_constant_1_5;
    int push_constant_1_6;
    int push_constant_1_7;
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint row = DTid.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int rows = B * H * T;
    if ((int)row >= rows) return;

    float scale = rsqrt((float)hd);
    int base = (int)row * T;
    float dot_ = 0.0;
    for (int c = 0; c < T; ++c) {
        dot_ += a[base + c] * da[base + c];
    }
    for (int c = 0; c < T; ++c) {
        ds[base + c] = a[base + c] * (da[base + c] - dot_) * scale;
    }
}
)";

inline const char* k_attn_bwd_dq_hlsl = R"(
RWStructuredBuffer<float> ds  : register(u0);
RWStructuredBuffer<float> qkv : register(u1);
RWStructuredBuffer<float> dq  : register(u2);

cbuffer AttnBwdDQParams : register(b0) {
    int push_constant_1_0;  // B
    int push_constant_1_1;  // H
    int push_constant_1_2;  // T
    int push_constant_1_3;  // hd
    int push_constant_1_4;
    int push_constant_1_5;
    int push_constant_1_6;
    int push_constant_1_7;
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int E = H * hd;
    int total = B * H * T * hd;
    if ((int)idx >= total) return;

    int d = (int)idx % hd;
    int t = ((int)idx / hd) % T;
    int h = ((int)idx / (hd * T)) % H;
    int b = (int)idx / (hd * T * H);

    float sum = 0.0;
    for (int tp = 0; tp < T; ++tp) {
        float sv = ds[((b * H + h) * T + t) * T + tp];
        float kv = qkv[(b * T + tp) * (3 * E) + E + h * hd + d];
        sum += sv * kv;
    }
    dq[idx] = sum;
}
)";

inline const char* k_attn_bwd_dk_hlsl = R"(
RWStructuredBuffer<float> ds  : register(u0);
RWStructuredBuffer<float> qkv : register(u1);
RWStructuredBuffer<float> dk  : register(u2);

cbuffer AttnBwdDKParams : register(b0) {
    int push_constant_1_0;  // B
    int push_constant_1_1;  // H
    int push_constant_1_2;  // T
    int push_constant_1_3;  // hd
    int push_constant_1_4;
    int push_constant_1_5;
    int push_constant_1_6;
    int push_constant_1_7;
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int E = H * hd;
    int total = B * H * T * hd;
    if ((int)idx >= total) return;

    int d  = (int)idx % hd;
    int tp = ((int)idx / hd) % T;
    int h  = ((int)idx / (hd * T)) % H;
    int b  = (int)idx / (hd * T * H);

    float sum = 0.0;
    for (int t = 0; t < T; ++t) {
        float sv = ds[((b * H + h) * T + t) * T + tp];
        float qv = qkv[(b * T + t) * (3 * E) + h * hd + d];
        sum += sv * qv;
    }
    dk[idx] = sum;
}
)";

inline const char* k_attn_bwd_scatter_dqkv_hlsl = R"(
RWStructuredBuffer<float> dq   : register(u0);
RWStructuredBuffer<float> dk   : register(u1);
RWStructuredBuffer<float> dv   : register(u2);
RWStructuredBuffer<float> dqkv : register(u3);

cbuffer AttnBwdScatterParams : register(b0) {
    int push_constant_1_0;  // B
    int push_constant_1_1;  // H
    int push_constant_1_2;  // T
    int push_constant_1_3;  // hd
    int push_constant_1_4;  // E
    int push_constant_1_5;
    int push_constant_1_6;
    int push_constant_1_7;
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int E = push_constant_1_4;
    if ((int)idx >= B * T * 3 * E) return;

    int e3 = (int)idx % (3 * E);
    int t  = ((int)idx / (3 * E)) % T;
    int b  = (int)idx / (3 * E * T);

    int feat;
    int which;
    if (e3 < E) {
        feat = e3;
        which = 0;
    } else if (e3 < 2 * E) {
        feat = e3 - E;
        which = 1;
    } else {
        feat = e3 - 2 * E;
        which = 2;
    }
    int h = feat / hd;
    int d = feat % hd;
    int hoff = ((b * H + h) * T + t) * hd + d;

    float v = (which == 0) ? dq[hoff] : ((which == 1) ? dk[hoff] : dv[hoff]);
    dqkv[idx] = v;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// P2 路线 A · fp16 packed 存储变体（约定同 dense/concat fp16 块）。
// 读端 unpack→float、中间量与累加全程 float、写端原子 pack 半字。
// 参数梯度不在本文件（GEMM 复用 dense fp16，dW/db 保持 fp32 plain）。
// ═══════════════════════════════════════════════════════════════════════════

// ── scores fp16 ──
inline const char* k_attn_scores_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Qkv   { uint qkv[]; };
layout(std430, binding = 1) buffer Scores{ uint s[]; };

uniform int push_constant_1_0;
uniform int push_constant_1_1;
uniform int push_constant_1_2;
uniform int push_constant_1_3;

float load_qkv(int i) {
    uint w = qkv[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
void store_s(int i, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { atomicAnd(s[wi], 0xFFFF0000u); atomicOr(s[wi], h); }
    else              { atomicAnd(s[wi], 0x0000FFFFu); atomicOr(s[wi], h << 16); }
}

void main() {
    uint idx = gl_GlobalInvocationID.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int E = H * hd;
    int total = B * H * T * T;
    if (int(idx) >= total) return;

    int tt = int(idx) % T;
    int t  = (int(idx) / T) % T;
    int h  = (int(idx) / (T * T)) % H;
    int b  = int(idx) / (T * T * H);

    float scale = inversesqrt(float(hd));
    float sum = 0.0;
    for (int d = 0; d < hd; ++d) {
        int feat = h * hd + d;
        float qv = load_qkv((b * T + t) * (3 * E) + feat);
        float kv = load_qkv((b * T + tt) * (3 * E) + E + feat);
        sum += qv * kv;
    }
    store_s(int(idx), sum * scale);
}
)";

// ── softmax fp16 ──
inline const char* k_attn_softmax_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Scores { uint s[]; };
layout(std430, binding = 1) buffer Attn   { uint a[]; };

uniform int push_constant_1_0;
uniform int push_constant_1_1;
uniform int push_constant_1_2;
uniform int push_constant_1_3;

float load_s(int i) {
    uint w = s[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
void store_a(int i, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { atomicAnd(a[wi], 0xFFFF0000u); atomicOr(a[wi], h); }
    else              { atomicAnd(a[wi], 0x0000FFFFu); atomicOr(a[wi], h << 16); }
}

void main() {
    uint row = gl_GlobalInvocationID.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int rows = B * H * T;
    if (int(row) >= rows) return;

    int base = int(row) * T;
    float mx = load_s(base);
    for (int c = 1; c < T; ++c) {
        mx = max(mx, load_s(base + c));
    }
    float sum = 0.0;
    for (int c = 0; c < T; ++c) {
        float ex = exp(load_s(base + c) - mx);
        store_a(base + c, ex);
        sum += ex;
    }
    float inv = 1.0 / sum;
    for (int c = 0; c < T; ++c) {
        float ex = unpackHalf2x16(((base + c) & 1) == 0
            ? a[(base + c) >> 1] : (a[(base + c) >> 1] >> 16)).x;
        store_a(base + c, ex * inv);
    }
}
)";

// ── context fp16 ──
inline const char* k_attn_context_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Attn   { uint a[]; };
layout(std430, binding = 1) buffer Qkv    { uint qkv[]; };
layout(std430, binding = 2) buffer Merged { uint m[]; };

uniform int push_constant_1_0;
uniform int push_constant_1_1;
uniform int push_constant_1_2;
uniform int push_constant_1_3;
uniform int push_constant_1_4;

float load_a(int i) {
    uint w = a[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
float load_qkv(int i) {
    uint w = qkv[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
void store_m(int i, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { atomicAnd(m[wi], 0xFFFF0000u); atomicOr(m[wi], h); }
    else              { atomicAnd(m[wi], 0x0000FFFFu); atomicOr(m[wi], h << 16); }
}

void main() {
    uint idx = gl_GlobalInvocationID.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int E = push_constant_1_4;
    if (int(idx) >= B * T * E) return;

    int feat = int(idx) % E;
    int t    = (int(idx) / E) % T;
    int b    = int(idx) / (T * E);
    int h    = feat / hd;
    int d    = feat % hd;

    float sum = 0.0;
    for (int tp = 0; tp < T; ++tp) {
        float av = load_a(((b * H + h) * T + t) * T + tp);
        float vv = load_qkv((b * T + tp) * (3 * E) + 2 * E + h * hd + d);
        sum += av * vv;
    }
    store_m(int(idx), sum);
}
)";

// ── bwd dAttn fp16 ──
inline const char* k_attn_bwd_dattn_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer DCtx  { uint dc[]; };
layout(std430, binding = 1) buffer Qkv   { uint qkv[]; };
layout(std430, binding = 2) buffer DAttn { uint da[]; };

uniform int push_constant_1_0;
uniform int push_constant_1_1;
uniform int push_constant_1_2;
uniform int push_constant_1_3;

float load_dc(int i) {
    uint w = dc[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
float load_qkv(int i) {
    uint w = qkv[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
void store_da(int i, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { atomicAnd(da[wi], 0xFFFF0000u); atomicOr(da[wi], h); }
    else              { atomicAnd(da[wi], 0x0000FFFFu); atomicOr(da[wi], h << 16); }
}

void main() {
    uint idx = gl_GlobalInvocationID.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int E = H * hd;
    int total = B * H * T * T;
    if (int(idx) >= total) return;

    int tp = int(idx) % T;
    int t  = (int(idx) / T) % T;
    int h  = (int(idx) / (T * T)) % H;
    int b  = int(idx) / (T * T * H);

    float sum = 0.0;
    for (int d = 0; d < hd; ++d) {
        float dv = load_dc(((b * H + h) * T + t) * hd + d);
        float vv = load_qkv((b * T + tp) * (3 * E) + 2 * E + h * hd + d);
        sum += dv * vv;
    }
    store_da(int(idx), sum);
}
)";

// ── bwd dV fp16 ──
inline const char* k_attn_bwd_dv_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Attn { uint a[]; };
layout(std430, binding = 1) buffer DCtx { uint dc[]; };
layout(std430, binding = 2) buffer DV   { uint dv[]; };

uniform int push_constant_1_0;
uniform int push_constant_1_1;
uniform int push_constant_1_2;
uniform int push_constant_1_3;

float load_a(int i) {
    uint w = a[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
float load_dc(int i) {
    uint w = dc[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
void store_dv(int i, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { atomicAnd(dv[wi], 0xFFFF0000u); atomicOr(dv[wi], h); }
    else              { atomicAnd(dv[wi], 0x0000FFFFu); atomicOr(dv[wi], h << 16); }
}

void main() {
    uint idx = gl_GlobalInvocationID.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int total = B * H * T * hd;
    if (int(idx) >= total) return;

    int d = int(idx) % hd;
    int t = (int(idx) / hd) % T;
    int h = (int(idx) / (hd * T)) % H;
    int b = int(idx) / (hd * T * H);

    float sum = 0.0;
    for (int tp = 0; tp < T; ++tp) {
        float av = load_a(((b * H + h) * T + tp) * T + t);
        float dv_ = load_dc(((b * H + h) * T + tp) * hd + d);
        sum += av * dv_;
    }
    store_dv(int(idx), sum);
}
)";

// ── bwd dsoftmax fp16 ──
inline const char* k_attn_bwd_dsoftmax_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Attn    { uint a[]; };
layout(std430, binding = 1) buffer DAttn   { uint da[]; };
layout(std430, binding = 2) buffer DScores { uint ds[]; };

uniform int push_constant_1_0;
uniform int push_constant_1_1;
uniform int push_constant_1_2;
uniform int push_constant_1_3;

float load_a(int i) {
    uint w = a[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
float load_da(int i) {
    uint w = da[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
void store_ds(int i, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { atomicAnd(ds[wi], 0xFFFF0000u); atomicOr(ds[wi], h); }
    else              { atomicAnd(ds[wi], 0x0000FFFFu); atomicOr(ds[wi], h << 16); }
}

void main() {
    uint row = gl_GlobalInvocationID.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int rows = B * H * T;
    if (int(row) >= rows) return;

    float scale = inversesqrt(float(hd));
    int base = int(row) * T;
    float dot = 0.0;
    for (int c = 0; c < T; ++c) {
        dot += load_a(base + c) * load_da(base + c);
    }
    for (int c = 0; c < T; ++c) {
        float av = load_a(base + c);
        float dav = load_da(base + c);
        store_ds(base + c, av * (dav - dot) * scale);
    }
}
)";

// ── bwd dQ fp16 ──
inline const char* k_attn_bwd_dq_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer DScores { uint ds[]; };
layout(std430, binding = 1) buffer Qkv     { uint qkv[]; };
layout(std430, binding = 2) buffer DQ      { uint dq[]; };

uniform int push_constant_1_0;
uniform int push_constant_1_1;
uniform int push_constant_1_2;
uniform int push_constant_1_3;

float load_ds(int i) {
    uint w = ds[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
float load_qkv(int i) {
    uint w = qkv[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
void store_dq(int i, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { atomicAnd(dq[wi], 0xFFFF0000u); atomicOr(dq[wi], h); }
    else              { atomicAnd(dq[wi], 0x0000FFFFu); atomicOr(dq[wi], h << 16); }
}

void main() {
    uint idx = gl_GlobalInvocationID.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int E = H * hd;
    int total = B * H * T * hd;
    if (int(idx) >= total) return;

    int d = int(idx) % hd;
    int t = (int(idx) / hd) % T;
    int h = (int(idx) / (hd * T)) % H;
    int b = int(idx) / (hd * T * H);

    float sum = 0.0;
    for (int tp = 0; tp < T; ++tp) {
        float sv = load_ds(((b * H + h) * T + t) * T + tp);
        float kv = load_qkv((b * T + tp) * (3 * E) + E + h * hd + d);
        sum += sv * kv;
    }
    store_dq(int(idx), sum);
}
)";

// ── bwd dK fp16 ──
inline const char* k_attn_bwd_dk_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer DScores { uint ds[]; };
layout(std430, binding = 1) buffer Qkv     { uint qkv[]; };
layout(std430, binding = 2) buffer DK      { uint dk[]; };

uniform int push_constant_1_0;
uniform int push_constant_1_1;
uniform int push_constant_1_2;
uniform int push_constant_1_3;

float load_ds(int i) {
    uint w = ds[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
float load_qkv(int i) {
    uint w = qkv[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
void store_dk(int i, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { atomicAnd(dk[wi], 0xFFFF0000u); atomicOr(dk[wi], h); }
    else              { atomicAnd(dk[wi], 0x0000FFFFu); atomicOr(dk[wi], h << 16); }
}

void main() {
    uint idx = gl_GlobalInvocationID.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int E = H * hd;
    int total = B * H * T * hd;
    if (int(idx) >= total) return;

    int d = int(idx) % hd;
    int tp = (int(idx) / hd) % T;
    int h  = (int(idx) / (hd * T)) % H;
    int b  = int(idx) / (hd * T * H);

    float sum = 0.0;
    for (int t = 0; t < T; ++t) {
        float sv = load_ds(((b * H + h) * T + t) * T + tp);
        float qv = load_qkv((b * T + t) * (3 * E) + h * hd + d);
        sum += sv * qv;
    }
    store_dk(int(idx), sum);
}
)";

// ── bwd scatter dQKV fp16 ──
inline const char* k_attn_bwd_scatter_dqkv_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer DQ    { uint dq[]; };
layout(std430, binding = 1) buffer DK    { uint dk[]; };
layout(std430, binding = 2) buffer DV    { uint dv[]; };
layout(std430, binding = 3) buffer DQkv  { uint dqkv[]; };

uniform int push_constant_1_0;
uniform int push_constant_1_1;
uniform int push_constant_1_2;
uniform int push_constant_1_3;
uniform int push_constant_1_4;

float load_dq(int i) {
    uint w = dq[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
float load_dk(int i) {
    uint w = dk[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
float load_dv(int i) {
    uint w = dv[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
void store_dqkv(int i, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { atomicAnd(dqkv[wi], 0xFFFF0000u); atomicOr(dqkv[wi], h); }
    else              { atomicAnd(dqkv[wi], 0x0000FFFFu); atomicOr(dqkv[wi], h << 16); }
}

void main() {
    uint idx = gl_GlobalInvocationID.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int E = push_constant_1_4;
    if (int(idx) >= B * T * 3 * E) return;

    int e3 = int(idx) % (3 * E);
    int t  = (int(idx) / (3 * E)) % T;
    int b  = int(idx) / (3 * E * T);

    int feat;
    int which;
    if (e3 < E) { feat = e3; which = 0; }
    else if (e3 < 2 * E) { feat = e3 - E; which = 1; }
    else { feat = e3 - 2 * E; which = 2; }
    int h = feat / hd;
    int d = feat % hd;
    int hoff = ((b * H + h) * T + t) * hd + d;

    float v = (which == 0) ? load_dq(hoff) : ((which == 1) ? load_dk(hoff) : load_dv(hoff));
    store_dqkv(int(idx), v);
}
)";

// ── bwd dCtx scatter（通道→多头）fp32 / fp16 ──
inline const char* k_attn_bwd_dctx_scatter_glsl = R"(
#version 430
layout(local_size_x = 256) in;
layout(std430, binding = 0) buffer DM { float dm[]; };
layout(std430, binding = 1) buffer DC { float dc[]; };
uniform int push_constant_1_0;
uniform int push_constant_1_1;
uniform int push_constant_1_2;
uniform int push_constant_1_3;
uniform int push_constant_1_4;
void main() {
    uint idx = gl_GlobalInvocationID.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int E = push_constant_1_4;
    int total = B * H * T * hd;
    if (int(idx) >= total) return;
    int d = int(idx) % hd;
    int t = (int(idx) / hd) % T;
    int h = (int(idx) / (hd * T)) % H;
    int b = int(idx) / (hd * T * H);
    int feat = h * hd + d;
    dc[idx] = dm[(b * T + t) * E + feat];
}
)";

inline const char* k_attn_bwd_dctx_scatter_hlsl = R"(
RWStructuredBuffer<float> dm : register(u0);
RWStructuredBuffer<float> dc : register(u1);
cbuffer AttnDctxParams : register(b0) {
    int push_constant_1_0;
    int push_constant_1_1;
    int push_constant_1_2;
    int push_constant_1_3;
    int push_constant_1_4;
    int push_constant_1_5;
    int push_constant_1_6;
    int push_constant_1_7;
}
[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int E = push_constant_1_4;
    int total = B * H * T * hd;
    if ((int)idx >= total) return;
    int d = (int)idx % hd;
    int t = ((int)idx / hd) % T;
    int h = ((int)idx / (hd * T)) % H;
    int b = ((int)idx / (hd * T * H));
    int feat = h * hd + d;
    dc[idx] = dm[(b * T + t) * E + feat];
}
)";

inline const char* k_attn_bwd_dctx_scatter_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;
layout(std430, binding = 0) buffer DM { uint dm[]; };
layout(std430, binding = 1) buffer DC { uint dc[]; };
uniform int push_constant_1_0;
uniform int push_constant_1_1;
uniform int push_constant_1_2;
uniform int push_constant_1_3;
uniform int push_constant_1_4;
float load_dm(int i) {
    uint w = dm[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
void store_dc(int i, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { atomicAnd(dc[wi], 0xFFFF0000u); atomicOr(dc[wi], h); }
    else              { atomicAnd(dc[wi], 0x0000FFFFu); atomicOr(dc[wi], h << 16); }
}
void main() {
    uint idx = gl_GlobalInvocationID.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int E = push_constant_1_4;
    int total = B * H * T * hd;
    if (int(idx) >= total) return;
    int d = int(idx) % hd;
    int t = (int(idx) / hd) % T;
    int h = (int(idx) / (hd * T)) % H;
    int b = int(idx) / (hd * T * H);
    int feat = h * hd + d;
    store_dc(int(idx), load_dm((b * T + t) * E + feat));
}
)";

inline const char* k_attn_bwd_dctx_scatter_fp16_hlsl = R"(
RWStructuredBuffer<uint> dm : register(u0);
RWStructuredBuffer<uint> dc : register(u1);
cbuffer AttnDctxParams : register(b0) {
    int push_constant_1_0;
    int push_constant_1_1;
    int push_constant_1_2;
    int push_constant_1_3;
    int push_constant_1_4;
    int push_constant_1_5;
    int push_constant_1_6;
    int push_constant_1_7;
}
float load_dm(int i) {
    uint w = dm[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_dc(int i, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { InterlockedAnd(dc[wi], 0xFFFF0000u); InterlockedOr(dc[wi], h); }
    else              { InterlockedAnd(dc[wi], 0x0000FFFFu); InterlockedOr(dc[wi], h << 16); }
}
[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int E = push_constant_1_4;
    int total = B * H * T * hd;
    if ((int)idx >= total) return;
    int d = (int)idx % hd;
    int t = ((int)idx / hd) % T;
    int h = ((int)idx / (hd * T)) % H;
    int b = ((int)idx / (hd * T * H));
    int feat = h * hd + d;
    store_dc((int)idx, load_dm((b * T + t) * E + feat));
}
)";

// ── dropout 掩码乘法（前向 A_drop = A·m；反向 dA·m 可原地）──
// mask 恒 fp32 plain；act/out 随 dtype（fp32 plain / fp16 packed）
inline const char* k_attn_mask_mul_glsl = R"(
#version 430
layout(local_size_x = 256) in;
layout(std430, binding = 0) buffer Act  { float x[]; };
layout(std430, binding = 1) buffer Mask { float m[]; };
layout(std430, binding = 2) buffer Out  { float y[]; };
uniform int push_constant_1_0;
void main() {
    uint i = gl_GlobalInvocationID.x;
    if (int(i) >= push_constant_1_0) return;
    y[i] = x[i] * m[i];
}
)";

inline const char* k_attn_mask_mul_hlsl = R"(
RWStructuredBuffer<float> x  : register(u0);
RWStructuredBuffer<float> m  : register(u1);
RWStructuredBuffer<float> y  : register(u2);
cbuffer AttnMaskParams : register(b0) {
    int push_constant_1_0;
    int push_constant_1_1;
    int push_constant_1_2;
    int push_constant_1_3;
    int push_constant_1_4;
    int push_constant_1_5;
    int push_constant_1_6;
    int push_constant_1_7;
}
[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint i = DTid.x;
    if ((int)i >= push_constant_1_0) return;
    y[i] = x[i] * m[i];
}
)";

inline const char* k_attn_mask_mul_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;
layout(std430, binding = 0) buffer Act  { uint x[]; };
layout(std430, binding = 1) buffer Mask { float m[]; };
layout(std430, binding = 2) buffer Out  { uint y[]; };
uniform int push_constant_1_0;
float load_x(int i) {
    uint w = x[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
void store_y(int i, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { atomicAnd(y[wi], 0xFFFF0000u); atomicOr(y[wi], h); }
    else              { atomicAnd(y[wi], 0x0000FFFFu); atomicOr(y[wi], h << 16); }
}
void main() {
    uint i = gl_GlobalInvocationID.x;
    if (int(i) >= push_constant_1_0) return;
    store_y(int(i), load_x(int(i)) * m[int(i)]);
}
)";

inline const char* k_attn_mask_mul_fp16_hlsl = R"(
RWStructuredBuffer<uint> x  : register(u0);
RWStructuredBuffer<float> m : register(u1);
RWStructuredBuffer<uint> y  : register(u2);
cbuffer AttnMaskParams : register(b0) {
    int push_constant_1_0;
    int push_constant_1_1;
    int push_constant_1_2;
    int push_constant_1_3;
    int push_constant_1_4;
    int push_constant_1_5;
    int push_constant_1_6;
    int push_constant_1_7;
}
float load_x(int i) {
    uint w = x[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_y(int i, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { InterlockedAnd(y[wi], 0xFFFF0000u); InterlockedOr(y[wi], h); }
    else              { InterlockedAnd(y[wi], 0x0000FFFFu); InterlockedOr(y[wi], h << 16); }
}
[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint i = DTid.x;
    if ((int)i >= push_constant_1_0) return;
    store_y((int)i, load_x((int)i) * m[(int)i]);
}
)";

// ── HLSL fp16 变体（f16tof32/f32tof16 + InterlockedAnd/Or，对照 concat）──

inline const char* k_attn_scores_fp16_hlsl = R"(
RWStructuredBuffer<uint> qkv : register(u0);
RWStructuredBuffer<uint> s   : register(u1);

cbuffer AttnScoresParams : register(b0) {
    int push_constant_1_0;
    int push_constant_1_1;
    int push_constant_1_2;
    int push_constant_1_3;
    int push_constant_1_4;
    int push_constant_1_5;
    int push_constant_1_6;
    int push_constant_1_7;
}

float load_qkv(int i) {
    uint w = qkv[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_s(int i, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { InterlockedAnd(s[wi], 0xFFFF0000u); InterlockedOr(s[wi], h); }
    else              { InterlockedAnd(s[wi], 0x0000FFFFu); InterlockedOr(s[wi], h << 16); }
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int E = H * hd;
    int total = B * H * T * T;
    if ((int)idx >= total) return;

    int tt = (int)idx % T;
    int t  = ((int)idx / T) % T;
    int h  = ((int)idx / (T * T)) % H;
    int b  = (int)idx / (T * T * H);

    float scale = rsqrt((float)hd);
    float sum = 0.0;
    for (int d = 0; d < hd; ++d) {
        int feat = h * hd + d;
        float qv = load_qkv((b * T + t) * (3 * E) + feat);
        float kv = load_qkv((b * T + tt) * (3 * E) + E + feat);
        sum += qv * kv;
    }
    store_s((int)idx, sum * scale);
}
)";

inline const char* k_attn_softmax_fp16_hlsl = R"(
RWStructuredBuffer<uint> s : register(u0);
RWStructuredBuffer<uint> a : register(u1);

cbuffer AttnSoftmaxParams : register(b0) {
    int push_constant_1_0;
    int push_constant_1_1;
    int push_constant_1_2;
    int push_constant_1_3;
    int push_constant_1_4;
    int push_constant_1_5;
    int push_constant_1_6;
    int push_constant_1_7;
}

float load_s(int i) {
    uint w = s[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_a(int i, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { InterlockedAnd(a[wi], 0xFFFF0000u); InterlockedOr(a[wi], h); }
    else              { InterlockedAnd(a[wi], 0x0000FFFFu); InterlockedOr(a[wi], h << 16); }
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint row = DTid.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int rows = B * H * T;
    if ((int)row >= rows) return;

    int base = (int)row * T;
    float mx = load_s(base);
    for (int c = 1; c < T; ++c) {
        mx = max(mx, load_s(base + c));
    }
    float sum = 0.0;
    for (int c = 0; c < T; ++c) {
        float ex = exp(load_s(base + c) - mx);
        store_a(base + c, ex);
        sum += ex;
    }
    float inv = 1.0 / sum;
    for (int c = 0; c < T; ++c) {
        int i = base + c;
        float ex = f16tof32(((i & 1) == 0) ? (a[i >> 1] & 0xFFFFu) : (a[i >> 1] >> 16));
        store_a(i, ex * inv);
    }
}
)";

inline const char* k_attn_context_fp16_hlsl = R"(
RWStructuredBuffer<uint> a   : register(u0);
RWStructuredBuffer<uint> qkv : register(u1);
RWStructuredBuffer<uint> m   : register(u2);

cbuffer AttnContextParams : register(b0) {
    int push_constant_1_0;
    int push_constant_1_1;
    int push_constant_1_2;
    int push_constant_1_3;
    int push_constant_1_4;
    int push_constant_1_5;
    int push_constant_1_6;
    int push_constant_1_7;
}

float load_a(int i) {
    uint w = a[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
float load_qkv(int i) {
    uint w = qkv[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_m(int i, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { InterlockedAnd(m[wi], 0xFFFF0000u); InterlockedOr(m[wi], h); }
    else              { InterlockedAnd(m[wi], 0x0000FFFFu); InterlockedOr(m[wi], h << 16); }
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int E = push_constant_1_4;
    if ((int)idx >= B * T * E) return;

    int feat = (int)idx % E;
    int t    = ((int)idx / E) % T;
    int b    = (int)idx / (T * E);
    int h    = feat / hd;
    int d    = feat % hd;

    float sum = 0.0;
    for (int tp = 0; tp < T; ++tp) {
        float av = load_a(((b * H + h) * T + t) * T + tp);
        float vv = load_qkv((b * T + tp) * (3 * E) + 2 * E + h * hd + d);
        sum += av * vv;
    }
    store_m((int)idx, sum);
}
)";

inline const char* k_attn_bwd_dattn_fp16_hlsl = R"(
RWStructuredBuffer<uint> dc  : register(u0);
RWStructuredBuffer<uint> qkv : register(u1);
RWStructuredBuffer<uint> da  : register(u2);

cbuffer AttnBwdDAttnParams : register(b0) {
    int push_constant_1_0;
    int push_constant_1_1;
    int push_constant_1_2;
    int push_constant_1_3;
    int push_constant_1_4;
    int push_constant_1_5;
    int push_constant_1_6;
    int push_constant_1_7;
}

float load_dc(int i) {
    uint w = dc[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
float load_qkv(int i) {
    uint w = qkv[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_da(int i, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { InterlockedAnd(da[wi], 0xFFFF0000u); InterlockedOr(da[wi], h); }
    else              { InterlockedAnd(da[wi], 0x0000FFFFu); InterlockedOr(da[wi], h << 16); }
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int E = H * hd;
    int total = B * H * T * T;
    if ((int)idx >= total) return;

    int tp = (int)idx % T;
    int t  = ((int)idx / T) % T;
    int h  = ((int)idx / (T * T)) % H;
    int b  = (int)idx / (T * T * H);

    float sum = 0.0;
    for (int d = 0; d < hd; ++d) {
        float dv = load_dc(((b * H + h) * T + t) * hd + d);
        float vv = load_qkv((b * T + tp) * (3 * E) + 2 * E + h * hd + d);
        sum += dv * vv;
    }
    store_da((int)idx, sum);
}
)";

inline const char* k_attn_bwd_dv_fp16_hlsl = R"(
RWStructuredBuffer<uint> a  : register(u0);
RWStructuredBuffer<uint> dc : register(u1);
RWStructuredBuffer<uint> dv : register(u2);

cbuffer AttnBwdDVParams : register(b0) {
    int push_constant_1_0;
    int push_constant_1_1;
    int push_constant_1_2;
    int push_constant_1_3;
    int push_constant_1_4;
    int push_constant_1_5;
    int push_constant_1_6;
    int push_constant_1_7;
}

float load_a(int i) {
    uint w = a[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
float load_dc(int i) {
    uint w = dc[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_dv(int i, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { InterlockedAnd(dv[wi], 0xFFFF0000u); InterlockedOr(dv[wi], h); }
    else              { InterlockedAnd(dv[wi], 0x0000FFFFu); InterlockedOr(dv[wi], h << 16); }
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int total = B * H * T * hd;
    if ((int)idx >= total) return;

    int d = (int)idx % hd;
    int t = ((int)idx / hd) % T;
    int h = ((int)idx / (hd * T)) % H;
    int b = (int)idx / (hd * T * H);

    float sum = 0.0;
    for (int tp = 0; tp < T; ++tp) {
        float av = load_a(((b * H + h) * T + tp) * T + t);
        float dv_ = load_dc(((b * H + h) * T + tp) * hd + d);
        sum += av * dv_;
    }
    store_dv((int)idx, sum);
}
)";

inline const char* k_attn_bwd_dsoftmax_fp16_hlsl = R"(
RWStructuredBuffer<uint> a  : register(u0);
RWStructuredBuffer<uint> da : register(u1);
RWStructuredBuffer<uint> ds : register(u2);

cbuffer AttnBwdDSoftmaxParams : register(b0) {
    int push_constant_1_0;
    int push_constant_1_1;
    int push_constant_1_2;
    int push_constant_1_3;
    int push_constant_1_4;
    int push_constant_1_5;
    int push_constant_1_6;
    int push_constant_1_7;
}

float load_a(int i) {
    uint w = a[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
float load_da(int i) {
    uint w = da[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_ds(int i, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { InterlockedAnd(ds[wi], 0xFFFF0000u); InterlockedOr(ds[wi], h); }
    else              { InterlockedAnd(ds[wi], 0x0000FFFFu); InterlockedOr(ds[wi], h << 16); }
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint row = DTid.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int rows = B * H * T;
    if ((int)row >= rows) return;

    float scale = rsqrt((float)hd);
    int base = (int)row * T;
    float dot_ = 0.0;
    for (int c = 0; c < T; ++c) {
        dot_ += load_a(base + c) * load_da(base + c);
    }
    for (int c = 0; c < T; ++c) {
        float av = load_a(base + c);
        float dav = load_da(base + c);
        store_ds(base + c, av * (dav - dot_) * scale);
    }
}
)";

inline const char* k_attn_bwd_dq_fp16_hlsl = R"(
RWStructuredBuffer<uint> ds  : register(u0);
RWStructuredBuffer<uint> qkv : register(u1);
RWStructuredBuffer<uint> dq  : register(u2);

cbuffer AttnBwdDQParams : register(b0) {
    int push_constant_1_0;
    int push_constant_1_1;
    int push_constant_1_2;
    int push_constant_1_3;
    int push_constant_1_4;
    int push_constant_1_5;
    int push_constant_1_6;
    int push_constant_1_7;
}

float load_ds(int i) {
    uint w = ds[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
float load_qkv(int i) {
    uint w = qkv[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_dq(int i, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { InterlockedAnd(dq[wi], 0xFFFF0000u); InterlockedOr(dq[wi], h); }
    else              { InterlockedAnd(dq[wi], 0x0000FFFFu); InterlockedOr(dq[wi], h << 16); }
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int E = H * hd;
    int total = B * H * T * hd;
    if ((int)idx >= total) return;

    int d = (int)idx % hd;
    int t = ((int)idx / hd) % T;
    int h = ((int)idx / (hd * T)) % H;
    int b = (int)idx / (hd * T * H);

    float sum = 0.0;
    for (int tp = 0; tp < T; ++tp) {
        float sv = load_ds(((b * H + h) * T + t) * T + tp);
        float kv = load_qkv((b * T + tp) * (3 * E) + E + h * hd + d);
        sum += sv * kv;
    }
    store_dq((int)idx, sum);
}
)";

inline const char* k_attn_bwd_dk_fp16_hlsl = R"(
RWStructuredBuffer<uint> ds  : register(u0);
RWStructuredBuffer<uint> qkv : register(u1);
RWStructuredBuffer<uint> dk  : register(u2);

cbuffer AttnBwdDKParams : register(b0) {
    int push_constant_1_0;
    int push_constant_1_1;
    int push_constant_1_2;
    int push_constant_1_3;
    int push_constant_1_4;
    int push_constant_1_5;
    int push_constant_1_6;
    int push_constant_1_7;
}

float load_ds(int i) {
    uint w = ds[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
float load_qkv(int i) {
    uint w = qkv[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_dk(int i, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { InterlockedAnd(dk[wi], 0xFFFF0000u); InterlockedOr(dk[wi], h); }
    else              { InterlockedAnd(dk[wi], 0x0000FFFFu); InterlockedOr(dk[wi], h << 16); }
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int E = H * hd;
    int total = B * H * T * hd;
    if ((int)idx >= total) return;

    int d  = (int)idx % hd;
    int tp = ((int)idx / hd) % T;
    int h  = ((int)idx / (hd * T)) % H;
    int b  = (int)idx / (hd * T * H);

    float sum = 0.0;
    for (int t = 0; t < T; ++t) {
        float sv = load_ds(((b * H + h) * T + t) * T + tp);
        float qv = load_qkv((b * T + t) * (3 * E) + h * hd + d);
        sum += sv * qv;
    }
    store_dk((int)idx, sum);
}
)";

inline const char* k_attn_bwd_scatter_dqkv_fp16_hlsl = R"(
RWStructuredBuffer<uint> dq   : register(u0);
RWStructuredBuffer<uint> dk   : register(u1);
RWStructuredBuffer<uint> dv   : register(u2);
RWStructuredBuffer<uint> dqkv : register(u3);

cbuffer AttnBwdScatterParams : register(b0) {
    int push_constant_1_0;
    int push_constant_1_1;
    int push_constant_1_2;
    int push_constant_1_3;
    int push_constant_1_4;
    int push_constant_1_5;
    int push_constant_1_6;
    int push_constant_1_7;
}

float load_dq(int i) {
    uint w = dq[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
float load_dk(int i) {
    uint w = dk[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
float load_dv(int i) {
    uint w = dv[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_dqkv(int i, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { InterlockedAnd(dqkv[wi], 0xFFFF0000u); InterlockedOr(dqkv[wi], h); }
    else              { InterlockedAnd(dqkv[wi], 0x0000FFFFu); InterlockedOr(dqkv[wi], h << 16); }
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    int B = push_constant_1_0;
    int H = push_constant_1_1;
    int T = push_constant_1_2;
    int hd = push_constant_1_3;
    int E = push_constant_1_4;
    if ((int)idx >= B * T * 3 * E) return;

    int e3 = (int)idx % (3 * E);
    int t  = ((int)idx / (3 * E)) % T;
    int b  = (int)idx / (3 * E * T);

    int feat;
    int which;
    if (e3 < E) { feat = e3; which = 0; }
    else if (e3 < 2 * E) { feat = e3 - E; which = 1; }
    else { feat = e3 - 2 * E; which = 2; }
    int h = feat / hd;
    int d = feat % hd;
    int hoff = ((b * H + h) * T + t) * hd + d;

    float v = (which == 0) ? load_dq(hoff) : ((which == 1) ? load_dk(hoff) : load_dv(hoff));
    store_dqkv((int)idx, v);
}
)";

} // namespace AI::neural_network::gpu::shaders
