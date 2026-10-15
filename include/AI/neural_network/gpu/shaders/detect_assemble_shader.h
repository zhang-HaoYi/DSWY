// detect_assemble_shader.h - Detect 头多尺度 logits 组装计算着色器（GLSL + HLSL）
//
// 职责（N2 路径 B）：
// - 把各尺度 cls/reg 头输出（各为 NCHW，GPU 驻留）按 CPU `forward_multi` 的
//   「样本外层 + 尺度内层 + [reg|cls] 块序」重排为 1D flat logits
// - 不做 NMS/DFL 解码；loss 仍吃与 CPU 完全一致的 raw logits 布局
//
// 输入绑定（最多 8 个头缓冲，按 scale 交错 cls,reg；未用槽位绑到输出避免 validation）：
//   u0=cls0, u1=reg0, u2=cls1, u3=reg1, u4=cls2, u5=reg2, u6=cls3, u7=reg3
//   u8=输出
//
// push_constants（int，与全库命名约束一致）：
//   [0] = total_out         输出总长 N * Σ(cls+reg)*sp
//   [1] = N                 batch
//   [2] = cls_out           每尺度分类通道
//   [3] = reg_out           每尺度回归通道（reg_max*4）
//   [4] = reg_first         1=块序 reg 在前，0=cls 在前
//   [5] = num_scales        尺度数（1..4）
//   [6] = total_per_sample  单样本总长
//   [7..10] = sp0..sp3      各尺度空间 H*W（不足槽位填 0）
//
// 线程映射：每输出元素一线程；与 CPU 组装循环逐元素同构。

#pragma once

#include <string>

namespace AI::neural_network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Detect 组装 Forward（GLSL 430）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_detect_assemble_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Cls0 { float c0[]; };
layout(std430, binding = 1) buffer Reg0 { float r0[]; };
layout(std430, binding = 2) buffer Cls1 { float c1[]; };
layout(std430, binding = 3) buffer Reg1 { float r1[]; };
layout(std430, binding = 4) buffer Cls2 { float c2[]; };
layout(std430, binding = 5) buffer Reg2 { float r2[]; };
layout(std430, binding = 6) buffer Cls3 { float c3[]; };
layout(std430, binding = 7) buffer Reg3 { float r3[]; };
layout(std430, binding = 8) buffer Out  { float y[]; };

// 【约束】uniform必须命名为push_constant_1_N，全部为int类型
uniform int push_constant_1_0;   // total_out
uniform int push_constant_1_1;   // N
uniform int push_constant_1_2;   // cls_out
uniform int push_constant_1_3;   // reg_out
uniform int push_constant_1_4;   // reg_first
uniform int push_constant_1_5;   // num_scales
uniform int push_constant_1_6;   // total_per_sample
uniform int push_constant_1_7;   // sp0
uniform int push_constant_1_8;   // sp1
uniform int push_constant_1_9;   // sp2
uniform int push_constant_1_10;  // sp3

float load_head(int scale, int is_reg, uint idx) {
    if (is_reg != 0) {
        if (scale == 0) return r0[idx];
        if (scale == 1) return r1[idx];
        if (scale == 2) return r2[idx];
        return r3[idx];
    }
    if (scale == 0) return c0[idx];
    if (scale == 1) return c1[idx];
    if (scale == 2) return c2[idx];
    return c3[idx];
}

void main() {
    uint gid = gl_GlobalInvocationID.x;
    int total = push_constant_1_0;
    int N     = push_constant_1_1;
    int co    = push_constant_1_2;
    int ro    = push_constant_1_3;
    int rf    = push_constant_1_4;
    int ns    = push_constant_1_5;
    int tps   = push_constant_1_6;
    if (total <= 0 || N <= 0 || co <= 0 || ro <= 0 || ns <= 0 || ns > 4 || tps <= 0) return;
    if (int(gid) >= total) return;

    int sp[4];
    sp[0] = push_constant_1_7;
    sp[1] = push_constant_1_8;
    sp[2] = push_constant_1_9;
    sp[3] = push_constant_1_10;

    int n   = int(gid) / tps;
    int rem = int(gid) % tps;
    int block = (co + ro);  // 占位；真实 block 含 sp，见下

    int scale = 0;
    int local = rem;
    for (int s = 0; s < ns; ++s) {
        int b = (co + ro) * sp[s];
        if (b <= 0) return;          // 几何不自洽（宿主已保证 sp>0）
        if (local < b) { scale = s; break; }
        local -= b;
        if (s == ns - 1) return;     // 不可达（宿主 total_per_sample 自洽）
    }

    int sps = sp[scale];
    int cls_span = co * sps;
    int reg_span = ro * sps;
    int is_reg = 0;
    int head_local = 0;
    if (rf != 0) {
        if (local < reg_span) { is_reg = 1; head_local = local; }
        else { is_reg = 0; head_local = local - reg_span; }
    } else {
        if (local < cls_span) { is_reg = 0; head_local = local; }
        else { is_reg = 1; head_local = local - cls_span; }
    }

    int ch = is_reg != 0 ? ro : co;
    uint src = uint(n) * uint(ch * sps) + uint(head_local);
    y[gid] = load_head(scale, is_reg, src);
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Detect 组装 Forward（DX12/HLSL）：与 GLSL 语义逐字一致
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_detect_assemble_hlsl = R"(
RWStructuredBuffer<float> c0 : register(u0);
RWStructuredBuffer<float> r0 : register(u1);
RWStructuredBuffer<float> c1 : register(u2);
RWStructuredBuffer<float> r1 : register(u3);
RWStructuredBuffer<float> c2 : register(u4);
RWStructuredBuffer<float> r2 : register(u5);
RWStructuredBuffer<float> c3 : register(u6);
RWStructuredBuffer<float> r3 : register(u7);
RWStructuredBuffer<float> y  : register(u8);

cbuffer DetectAssembleParams : register(b0) {
    int push_constant_1_0;    // total_out
    int push_constant_1_1;    // N
    int push_constant_1_2;    // cls_out
    int push_constant_1_3;    // reg_out
    int push_constant_1_4;    // reg_first
    int push_constant_1_5;    // num_scales
    int push_constant_1_6;    // total_per_sample
    int push_constant_1_7;    // sp0
    int push_constant_1_8;    // sp1
    int push_constant_1_9;    // sp2
    int push_constant_1_10;   // sp3
}

float load_head(int scale, int is_reg, uint idx) {
    if (is_reg != 0) {
        if (scale == 0) return r0[idx];
        if (scale == 1) return r1[idx];
        if (scale == 2) return r2[idx];
        return r3[idx];
    }
    if (scale == 0) return c0[idx];
    if (scale == 1) return c1[idx];
    if (scale == 2) return c2[idx];
    return c3[idx];
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint gid = DTid.x;
    int total = push_constant_1_0;
    int N     = push_constant_1_1;
    int co    = push_constant_1_2;
    int ro    = push_constant_1_3;
    int rf    = push_constant_1_4;
    int ns    = push_constant_1_5;
    int tps   = push_constant_1_6;
    if (total <= 0 || N <= 0 || co <= 0 || ro <= 0 || ns <= 0 || ns > 4 || tps <= 0) return;
    if (int(gid) >= total) return;

    int sp[4];
    sp[0] = push_constant_1_7;
    sp[1] = push_constant_1_8;
    sp[2] = push_constant_1_9;
    sp[3] = push_constant_1_10;

    int n   = int(gid) / tps;
    int rem = int(gid) % tps;

    int scale = 0;
    int local = rem;
    for (int s = 0; s < ns; ++s) {
        int b = (co + ro) * sp[s];
        if (b <= 0) return;
        if (local < b) { scale = s; break; }
        local -= b;
        if (s == ns - 1) return;
    }

    int sps = sp[scale];
    int cls_span = co * sps;
    int reg_span = ro * sps;
    int is_reg = 0;
    int head_local = 0;
    if (rf != 0) {
        if (local < reg_span) { is_reg = 1; head_local = local; }
        else { is_reg = 0; head_local = local - reg_span; }
    } else {
        if (local < cls_span) { is_reg = 0; head_local = local; }
        else { is_reg = 1; head_local = local - cls_span; }
    }

    int ch = is_reg != 0 ? ro : co;
    uint src = uint(n) * uint(ch * sps) + uint(head_local);
    y[gid] = load_head(scale, is_reg, src);
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// P2 路线 A · fp16 packed 变体（约定同 conv2d_gemm_shader.h P2 块）。
// 纯重排搬运：头缓冲与输出均为 packed half，索引/块序逻辑与 fp32 版逐 token
// 相同；终端输出经 get_as_cpu 的转换收口②展开成 fp32 进 loss（方案 §3.1）。
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_detect_assemble_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Cls0 { uint c0[]; };
layout(std430, binding = 1) buffer Reg0 { uint r0[]; };
layout(std430, binding = 2) buffer Cls1 { uint c1[]; };
layout(std430, binding = 3) buffer Reg1 { uint r1[]; };
layout(std430, binding = 4) buffer Cls2 { uint c2[]; };
layout(std430, binding = 5) buffer Reg2 { uint r2[]; };
layout(std430, binding = 6) buffer Cls3 { uint c3[]; };
layout(std430, binding = 7) buffer Reg3 { uint r3[]; };
layout(std430, binding = 8) buffer Out  { uint y[]; };

uniform int push_constant_1_0;   // total_out
uniform int push_constant_1_1;   // N
uniform int push_constant_1_2;   // cls_out
uniform int push_constant_1_3;   // reg_out
uniform int push_constant_1_4;   // reg_first
uniform int push_constant_1_5;   // num_scales
uniform int push_constant_1_6;   // total_per_sample
uniform int push_constant_1_7;   // sp0
uniform int push_constant_1_8;   // sp1
uniform int push_constant_1_9;   // sp2
uniform int push_constant_1_10;  // sp3

float uh(uint w, uint idx) {
    return unpackHalf2x16((idx & 1u) == 0u ? w : (w >> 16)).x;
}
float load_head(int scale, int is_reg, uint idx) {
    if (is_reg != 0) {
        if (scale == 0) return uh(r0[idx >> 1], idx);
        if (scale == 1) return uh(r1[idx >> 1], idx);
        if (scale == 2) return uh(r2[idx >> 1], idx);
        return uh(r3[idx >> 1], idx);
    }
    if (scale == 0) return uh(c0[idx >> 1], idx);
    if (scale == 1) return uh(c1[idx >> 1], idx);
    if (scale == 2) return uh(c2[idx >> 1], idx);
    return uh(c3[idx >> 1], idx);
}

void main() {
    uint gid = gl_GlobalInvocationID.x;
    int total = push_constant_1_0;
    int N     = push_constant_1_1;
    int co    = push_constant_1_2;
    int ro    = push_constant_1_3;
    int rf    = push_constant_1_4;
    int ns    = push_constant_1_5;
    int tps   = push_constant_1_6;
    if (total <= 0 || N <= 0 || co <= 0 || ro <= 0 || ns <= 0 || ns > 4 || tps <= 0) return;
    if (int(gid) >= total) return;

    int sp[4];
    sp[0] = push_constant_1_7;
    sp[1] = push_constant_1_8;
    sp[2] = push_constant_1_9;
    sp[3] = push_constant_1_10;

    int n   = int(gid) / tps;
    int rem = int(gid) % tps;

    int scale = 0;
    int local = rem;
    for (int s = 0; s < ns; ++s) {
        int b = (co + ro) * sp[s];
        if (b <= 0) return;
        if (local < b) { scale = s; break; }
        local -= b;
        if (s == ns - 1) return;
    }

    int sps = sp[scale];
    int cls_span = co * sps;
    int reg_span = ro * sps;
    int is_reg = 0;
    int head_local = 0;
    if (rf != 0) {
        if (local < reg_span) { is_reg = 1; head_local = local; }
        else { is_reg = 0; head_local = local - reg_span; }
    } else {
        if (local < cls_span) { is_reg = 0; head_local = local; }
        else { is_reg = 1; head_local = local - cls_span; }
    }

    int ch = is_reg != 0 ? ro : co;
    uint src = uint(n) * uint(ch * sps) + uint(head_local);
    float val = load_head(scale, is_reg, src);
    uint h = packHalf2x16(vec2(val, 0.0)) & 0xFFFFu;
    uint wi = gid >> 1;
    if ((gid & 1u) == 0u) { atomicAnd(y[wi], 0xFFFF0000u); atomicOr(y[wi], h); }
    else                  { atomicAnd(y[wi], 0x0000FFFFu); atomicOr(y[wi], h << 16); }
}
)";

inline const char* k_detect_assemble_fp16_hlsl = R"(
RWStructuredBuffer<uint> c0 : register(u0);
RWStructuredBuffer<uint> r0 : register(u1);
RWStructuredBuffer<uint> c1 : register(u2);
RWStructuredBuffer<uint> r1 : register(u3);
RWStructuredBuffer<uint> c2 : register(u4);
RWStructuredBuffer<uint> r2 : register(u5);
RWStructuredBuffer<uint> c3 : register(u6);
RWStructuredBuffer<uint> r3 : register(u7);
RWStructuredBuffer<uint> y  : register(u8);

cbuffer DetectAssembleParams : register(b0) {
    int push_constant_1_0;    // total_out
    int push_constant_1_1;    // N
    int push_constant_1_2;    // cls_out
    int push_constant_1_3;    // reg_out
    int push_constant_1_4;    // reg_first
    int push_constant_1_5;    // num_scales
    int push_constant_1_6;    // total_per_sample
    int push_constant_1_7;    // sp0
    int push_constant_1_8;    // sp1
    int push_constant_1_9;    // sp2
    int push_constant_1_10;   // sp3
}

float uh(uint w, uint idx) {
    return f16tof32(((idx & 1u) == 0u) ? (w & 0xFFFFu) : (w >> 16));
}
float load_head(int scale, int is_reg, uint idx) {
    if (is_reg != 0) {
        if (scale == 0) return uh(r0[idx >> 1], idx);
        if (scale == 1) return uh(r1[idx >> 1], idx);
        if (scale == 2) return uh(r2[idx >> 1], idx);
        return uh(r3[idx >> 1], idx);
    }
    if (scale == 0) return uh(c0[idx >> 1], idx);
    if (scale == 1) return uh(c1[idx >> 1], idx);
    if (scale == 2) return uh(c2[idx >> 1], idx);
    return uh(c3[idx >> 1], idx);
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint gid = DTid.x;
    int total = push_constant_1_0;
    int N     = push_constant_1_1;
    int co    = push_constant_1_2;
    int ro    = push_constant_1_3;
    int rf    = push_constant_1_4;
    int ns    = push_constant_1_5;
    int tps   = push_constant_1_6;
    if (total <= 0 || N <= 0 || co <= 0 || ro <= 0 || ns <= 0 || ns > 4 || tps <= 0) return;
    if (int(gid) >= total) return;

    int sp[4];
    sp[0] = push_constant_1_7;
    sp[1] = push_constant_1_8;
    sp[2] = push_constant_1_9;
    sp[3] = push_constant_1_10;

    int n   = int(gid) / tps;
    int rem = int(gid) % tps;

    int scale = 0;
    int local = rem;
    for (int s = 0; s < ns; ++s) {
        int b = (co + ro) * sp[s];
        if (b <= 0) return;
        if (local < b) { scale = s; break; }
        local -= b;
        if (s == ns - 1) return;
    }

    int sps = sp[scale];
    int cls_span = co * sps;
    int reg_span = ro * sps;
    int is_reg = 0;
    int head_local = 0;
    if (rf != 0) {
        if (local < reg_span) { is_reg = 1; head_local = local; }
        else { is_reg = 0; head_local = local - reg_span; }
    } else {
        if (local < cls_span) { is_reg = 0; head_local = local; }
        else { is_reg = 1; head_local = local - cls_span; }
    }

    int ch = is_reg != 0 ? ro : co;
    uint src = uint(n) * uint(ch * sps) + uint(head_local);
    float val = load_head(scale, is_reg, src);
    uint h = f32tof16(val) & 0xFFFFu;
    uint wi = gid >> 1;
    if ((gid & 1u) == 0u) { InterlockedAnd(y[wi], 0xFFFF0000u); InterlockedOr(y[wi], h); }
    else                  { InterlockedAnd(y[wi], 0x0000FFFFu); InterlockedOr(y[wi], h << 16); }
}
)";

} // namespace AI::neural_network::gpu::shaders
