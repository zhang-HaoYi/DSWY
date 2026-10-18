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
// 【精度】阶段 A/B 仅 fp32；fp16 变体后补（守卫层拒绝 fp16 存储）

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

} // namespace AI::neural_network::gpu::shaders
