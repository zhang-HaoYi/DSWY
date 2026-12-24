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

// ═══════════════════════════════════════════════════════════════════════════
// Detect 拆分 Backward（GLSL 430）—— assemble 的严格逆映射
// ═══════════════════════════════════════════════════════════════════════════
// 职责：读 flat 梯度 [N, Σ(cls+reg)*sp]，按与 assemble 完全相同的
//   gid → (n, scale, is_reg, head_local) 映射写回各头缓冲：
//   head_buf[dst] = flat[gid]，dst = n*(is_reg?ro:co)*sp + head_local
// 绑定：u0=flat 梯度（读）、u1..u8=cls0,reg0,cls1,reg1,cls2,reg2,cls3,reg3
//   （写，共 8 头槽 = 4 尺度；与 assemble u0..u7 头 + u8 输出的 9 绑定面对称）。
//   ns<4 时未用头槽由宿主绑 flat 防 validation，且 scale>=ns 的写在映射循环内
//   不可达（store_head 的 scale==3 分支同理不可达，ns<=3 调用方零行为变化）。
// 双射：assemble 每输出元素恰读一个头元素 ⇒ 逆向每 flat 元素恰写一个头
//   元素；Σ_{s<ns} N*(co+ro)*sp[s] == total_out ⇒ 全量覆盖、无未写槽。
// push_constants 与 assemble 完全同 11 槽布局（[0..10]，无第 12 槽）。
// 线程数 = total_out（每 flat 元素一线程）。
inline const char* k_detect_disassemble_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Flat { float flat_g[]; };
layout(std430, binding = 1) buffer Cls0 { float c0[]; };
layout(std430, binding = 2) buffer Reg0 { float r0[]; };
layout(std430, binding = 3) buffer Cls1 { float c1[]; };
layout(std430, binding = 4) buffer Reg1 { float r1[]; };
layout(std430, binding = 5) buffer Cls2 { float c2[]; };
layout(std430, binding = 6) buffer Reg2 { float r2[]; };
layout(std430, binding = 7) buffer Cls3 { float c3[]; };
layout(std430, binding = 8) buffer Reg3 { float r3[]; };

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

void store_head(int scale, int is_reg, uint idx, float val) {
    if (is_reg != 0) {
        if (scale == 0) { r0[idx] = val; return; }
        if (scale == 1) { r1[idx] = val; return; }
        if (scale == 2) { r2[idx] = val; return; }
        r3[idx] = val; return;
    }
    if (scale == 0) { c0[idx] = val; return; }
    if (scale == 1) { c1[idx] = val; return; }
    if (scale == 2) { c2[idx] = val; return; }
    c3[idx] = val;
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
    uint dst = uint(n) * uint(ch * sps) + uint(head_local);
    store_head(scale, is_reg, dst, flat_g[gid]);
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Detect 拆分 Backward（DX12/HLSL）：与 GLSL 语义逐字一致
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_detect_disassemble_hlsl = R"(
RWStructuredBuffer<float> flat_g : register(u0);
RWStructuredBuffer<float> c0 : register(u1);
RWStructuredBuffer<float> r0 : register(u2);
RWStructuredBuffer<float> c1 : register(u3);
RWStructuredBuffer<float> r1 : register(u4);
RWStructuredBuffer<float> c2 : register(u5);
RWStructuredBuffer<float> r2 : register(u6);
RWStructuredBuffer<float> c3 : register(u7);
RWStructuredBuffer<float> r3 : register(u8);

cbuffer DetectDisassembleParams : register(b0) {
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

void store_head(int scale, int is_reg, uint idx, float val) {
    if (is_reg != 0) {
        if (scale == 0) { r0[idx] = val; return; }
        if (scale == 1) { r1[idx] = val; return; }
        if (scale == 2) { r2[idx] = val; return; }
        r3[idx] = val; return;
    }
    if (scale == 0) { c0[idx] = val; return; }
    if (scale == 1) { c1[idx] = val; return; }
    if (scale == 2) { c2[idx] = val; return; }
    c3[idx] = val;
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
    uint dst = uint(n) * uint(ch * sps) + uint(head_local);
    store_head(scale, is_reg, dst, flat_g[gid]);
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Detect 拆分 Backward · fp16 packed 变体（约定同 assemble P2 块）
// 读端 unpack half、写端原子半字 pack——多头写不同缓冲无跨头竞争；
// 同一缓冲内 odd/even 相邻共享 word，须 atomicAnd/Or（与 assemble 写端同型）。
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_detect_disassemble_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Flat { uint flat_g[]; };
layout(std430, binding = 1) buffer Cls0 { uint c0[]; };
layout(std430, binding = 2) buffer Reg0 { uint r0[]; };
layout(std430, binding = 3) buffer Cls1 { uint c1[]; };
layout(std430, binding = 4) buffer Reg1 { uint r1[]; };
layout(std430, binding = 5) buffer Cls2 { uint c2[]; };
layout(std430, binding = 6) buffer Reg2 { uint r2[]; };
layout(std430, binding = 7) buffer Cls3 { uint c3[]; };
layout(std430, binding = 8) buffer Reg3 { uint r3[]; };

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
float load_flat(uint idx) {
    return uh(flat_g[idx >> 1], idx);
}
void store_head(int scale, int is_reg, uint idx, float val) {
    uint h = packHalf2x16(vec2(val, 0.0)) & 0xFFFFu;
    uint wi = idx >> 1;
    bool even = (idx & 1u) == 0u;
    if (is_reg != 0) {
        if (scale == 0) {
            if (even) { atomicAnd(r0[wi], 0xFFFF0000u); atomicOr(r0[wi], h); }
            else      { atomicAnd(r0[wi], 0x0000FFFFu); atomicOr(r0[wi], h << 16); }
            return;
        }
        if (scale == 1) {
            if (even) { atomicAnd(r1[wi], 0xFFFF0000u); atomicOr(r1[wi], h); }
            else      { atomicAnd(r1[wi], 0x0000FFFFu); atomicOr(r1[wi], h << 16); }
            return;
        }
        if (scale == 2) {
            if (even) { atomicAnd(r2[wi], 0xFFFF0000u); atomicOr(r2[wi], h); }
            else      { atomicAnd(r2[wi], 0x0000FFFFu); atomicOr(r2[wi], h << 16); }
            return;
        }
        if (even) { atomicAnd(r3[wi], 0xFFFF0000u); atomicOr(r3[wi], h); }
        else      { atomicAnd(r3[wi], 0x0000FFFFu); atomicOr(r3[wi], h << 16); }
        return;
    }
    if (scale == 0) {
        if (even) { atomicAnd(c0[wi], 0xFFFF0000u); atomicOr(c0[wi], h); }
        else      { atomicAnd(c0[wi], 0x0000FFFFu); atomicOr(c0[wi], h << 16); }
        return;
    }
    if (scale == 1) {
        if (even) { atomicAnd(c1[wi], 0xFFFF0000u); atomicOr(c1[wi], h); }
        else      { atomicAnd(c1[wi], 0x0000FFFFu); atomicOr(c1[wi], h << 16); }
        return;
    }
    if (scale == 2) {
        if (even) { atomicAnd(c2[wi], 0xFFFF0000u); atomicOr(c2[wi], h); }
        else      { atomicAnd(c2[wi], 0x0000FFFFu); atomicOr(c2[wi], h << 16); }
        return;
    }
    if (even) { atomicAnd(c3[wi], 0xFFFF0000u); atomicOr(c3[wi], h); }
    else      { atomicAnd(c3[wi], 0x0000FFFFu); atomicOr(c3[wi], h << 16); }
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
    uint dst = uint(n) * uint(ch * sps) + uint(head_local);
    store_head(scale, is_reg, dst, load_flat(gid));
}
)";

inline const char* k_detect_disassemble_fp16_hlsl = R"(
RWStructuredBuffer<uint> flat_g : register(u0);
RWStructuredBuffer<uint> c0 : register(u1);
RWStructuredBuffer<uint> r0 : register(u2);
RWStructuredBuffer<uint> c1 : register(u3);
RWStructuredBuffer<uint> r1 : register(u4);
RWStructuredBuffer<uint> c2 : register(u5);
RWStructuredBuffer<uint> r2 : register(u6);
RWStructuredBuffer<uint> c3 : register(u7);
RWStructuredBuffer<uint> r3 : register(u8);

cbuffer DetectDisassembleParams : register(b0) {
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
float load_flat(uint idx) {
    return uh(flat_g[idx >> 1], idx);
}
void store_head(int scale, int is_reg, uint idx, float val) {
    uint h = f32tof16(val) & 0xFFFFu;
    uint wi = idx >> 1;
    bool even = (idx & 1u) == 0u;
    if (is_reg != 0) {
        if (scale == 0) {
            if (even) { InterlockedAnd(r0[wi], 0xFFFF0000u); InterlockedOr(r0[wi], h); }
            else      { InterlockedAnd(r0[wi], 0x0000FFFFu); InterlockedOr(r0[wi], h << 16); }
            return;
        }
        if (scale == 1) {
            if (even) { InterlockedAnd(r1[wi], 0xFFFF0000u); InterlockedOr(r1[wi], h); }
            else      { InterlockedAnd(r1[wi], 0x0000FFFFu); InterlockedOr(r1[wi], h << 16); }
            return;
        }
        if (scale == 2) {
            if (even) { InterlockedAnd(r2[wi], 0xFFFF0000u); InterlockedOr(r2[wi], h); }
            else      { InterlockedAnd(r2[wi], 0x0000FFFFu); InterlockedOr(r2[wi], h << 16); }
            return;
        }
        if (even) { InterlockedAnd(r3[wi], 0xFFFF0000u); InterlockedOr(r3[wi], h); }
        else      { InterlockedAnd(r3[wi], 0x0000FFFFu); InterlockedOr(r3[wi], h << 16); }
        return;
    }
    if (scale == 0) {
        if (even) { InterlockedAnd(c0[wi], 0xFFFF0000u); InterlockedOr(c0[wi], h); }
        else      { InterlockedAnd(c0[wi], 0x0000FFFFu); InterlockedOr(c0[wi], h << 16); }
        return;
    }
    if (scale == 1) {
        if (even) { InterlockedAnd(c1[wi], 0xFFFF0000u); InterlockedOr(c1[wi], h); }
        else      { InterlockedAnd(c1[wi], 0x0000FFFFu); InterlockedOr(c1[wi], h << 16); }
        return;
    }
    if (scale == 2) {
        if (even) { InterlockedAnd(c2[wi], 0xFFFF0000u); InterlockedOr(c2[wi], h); }
        else      { InterlockedAnd(c2[wi], 0x0000FFFFu); InterlockedOr(c2[wi], h << 16); }
        return;
    }
    if (even) { InterlockedAnd(c3[wi], 0xFFFF0000u); InterlockedOr(c3[wi], h); }
    else      { InterlockedAnd(c3[wi], 0x0000FFFFu); InterlockedOr(c3[wi], h << 16); }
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
    uint dst = uint(n) * uint(ch * sps) + uint(head_local);
    store_head(scale, is_reg, dst, load_flat(gid));
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// T9：阶段 C 头 dx 就地融合加（DX12 HLSL，fp32 专用；每尺度 cls_dx += reg_dx）
//
// 把 ns 次 add 合并为 1 次 dispatch，并就地写回 cls 头 dx（result 复用该缓冲，省 ns 次
// 分配）。binding u0..u7 = cls0,reg0,cls1,reg1,cls2,reg2,cls3,reg3；输出写回 cls 槽。
// push_constants: [0]=total（Σ cnt）, [1]=ns, [2..5]=off0..off3（虚拟拼接起点）,
//                 [6..9]=cnt0..cnt3（各尺度 dx 元素数）
// grid: total 线程（local 256）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_detect_bwd_add_fused_hlsl = R"(
RWStructuredBuffer<float> C0 : register(u0);
RWStructuredBuffer<float> R0 : register(u1);
RWStructuredBuffer<float> C1 : register(u2);
RWStructuredBuffer<float> R1 : register(u3);
RWStructuredBuffer<float> C2 : register(u4);
RWStructuredBuffer<float> R2 : register(u5);
RWStructuredBuffer<float> C3 : register(u6);
RWStructuredBuffer<float> R3 : register(u7);

cbuffer DetectBwdAddFusedParams : register(b0) {
    int push_constant_1_0;   // total
    int push_constant_1_1;   // ns
    int push_constant_1_2;   // off0
    int push_constant_1_3;   // off1
    int push_constant_1_4;   // off2
    int push_constant_1_5;   // off3
    int push_constant_1_6;   // cnt0
    int push_constant_1_7;   // cnt1
    int push_constant_1_8;   // cnt2
    int push_constant_1_9;   // cnt3
    int push_constant_1_10;  // placeholder
    int push_constant_1_11;  // placeholder
    int push_constant_1_12;  // placeholder
    int push_constant_1_13;  // placeholder
    int push_constant_1_14;  // placeholder
    int push_constant_1_15;  // placeholder
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int idx = int(DTid.x);
    int total = push_constant_1_0;
    if (idx >= total) return;
    int ns = push_constant_1_1;
    int o0 = push_constant_1_2, o1 = push_constant_1_3;
    int o2 = push_constant_1_4, o3 = push_constant_1_5;
    int c0 = push_constant_1_6, c1 = push_constant_1_7;
    int c2 = push_constant_1_8, c3 = push_constant_1_9;
    if (idx >= o0 && idx < o0 + c0) {
        int l = idx - o0;
        C0[l] = C0[l] + R0[l];
    } else if (ns > 1 && idx >= o1 && idx < o1 + c1) {
        int l = idx - o1;
        C1[l] = C1[l] + R1[l];
    } else if (ns > 2 && idx >= o2 && idx < o2 + c2) {
        int l = idx - o2;
        C2[l] = C2[l] + R2[l];
    } else if (ns > 3 && idx >= o3 && idx < o3 + c3) {
        int l = idx - o3;
        C3[l] = C3[l] + R3[l];
    }
}
)";

// T14：阶段 C 头 dx 就地融合加的 packed half 变体（与 fp32 版同一映射/push_constants；
// cls += reg 在 half 域逐元素做，两 half 操作数的和经 float 精确求和再舍入 half 与
// 路线 A 的 float 相加写 half 逐位一致）。name 不含 `_fp16_native`（无需 DXC）。
inline const char* k_detect_bwd_add_fused_fp16_hlsl = R"(
RWStructuredBuffer<uint> C0 : register(u0);
RWStructuredBuffer<uint> R0 : register(u1);
RWStructuredBuffer<uint> C1 : register(u2);
RWStructuredBuffer<uint> R1 : register(u3);
RWStructuredBuffer<uint> C2 : register(u4);
RWStructuredBuffer<uint> R2 : register(u5);
RWStructuredBuffer<uint> C3 : register(u6);
RWStructuredBuffer<uint> R3 : register(u7);

cbuffer DetectBwdAddFusedFp16Params : register(b0) {
    int push_constant_1_0;   // total
    int push_constant_1_1;   // ns
    int push_constant_1_2;   // off0
    int push_constant_1_3;   // off1
    int push_constant_1_4;   // off2
    int push_constant_1_5;   // off3
    int push_constant_1_6;   // cnt0
    int push_constant_1_7;   // cnt1
    int push_constant_1_8;   // cnt2
    int push_constant_1_9;   // cnt3
    int push_constant_1_10;  // placeholder
    int push_constant_1_11;  // placeholder
    int push_constant_1_12;  // placeholder
    int push_constant_1_13;  // placeholder
    int push_constant_1_14;  // placeholder
    int push_constant_1_15;  // placeholder
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int idx = int(DTid.x);
    int total = push_constant_1_0;
    if (idx >= total) return;
    int ns = push_constant_1_1;
    int o0 = push_constant_1_2, o1 = push_constant_1_3;
    int o2 = push_constant_1_4, o3 = push_constant_1_5;
    int c0 = push_constant_1_6, c1 = push_constant_1_7;
    int c2 = push_constant_1_8, c3 = push_constant_1_9;
    int l = -1;
    uint wc = 0u, wr = 0u;
    if (idx >= o0 && idx < o0 + c0) {
        l = idx - o0;
        wc = C0[l >> 1]; wr = R0[l >> 1];
        uint hc = f32tof16(((l & 1) == 0 ? f16tof32(wc & 0xFFFFu) : f16tof32(wc >> 16))
                           + ((l & 1) == 0 ? f16tof32(wr & 0xFFFFu) : f16tof32(wr >> 16))) & 0xFFFFu;
        uint mask = ((l & 1) == 0) ? 0xFFFF0000u : 0x0000FFFFu;
        uint ins = ((l & 1) == 0) ? hc : (hc << 16);
        InterlockedAnd(C0[l >> 1], mask); InterlockedOr(C0[l >> 1], ins);
    } else if (ns > 1 && idx >= o1 && idx < o1 + c1) {
        l = idx - o1;
        wc = C1[l >> 1]; wr = R1[l >> 1];
        uint hc = f32tof16(((l & 1) == 0 ? f16tof32(wc & 0xFFFFu) : f16tof32(wc >> 16))
                           + ((l & 1) == 0 ? f16tof32(wr & 0xFFFFu) : f16tof32(wr >> 16))) & 0xFFFFu;
        uint mask = ((l & 1) == 0) ? 0xFFFF0000u : 0x0000FFFFu;
        uint ins = ((l & 1) == 0) ? hc : (hc << 16);
        InterlockedAnd(C1[l >> 1], mask); InterlockedOr(C1[l >> 1], ins);
    } else if (ns > 2 && idx >= o2 && idx < o2 + c2) {
        l = idx - o2;
        wc = C2[l >> 1]; wr = R2[l >> 1];
        uint hc = f32tof16(((l & 1) == 0 ? f16tof32(wc & 0xFFFFu) : f16tof32(wc >> 16))
                           + ((l & 1) == 0 ? f16tof32(wr & 0xFFFFu) : f16tof32(wr >> 16))) & 0xFFFFu;
        uint mask = ((l & 1) == 0) ? 0xFFFF0000u : 0x0000FFFFu;
        uint ins = ((l & 1) == 0) ? hc : (hc << 16);
        InterlockedAnd(C2[l >> 1], mask); InterlockedOr(C2[l >> 1], ins);
    } else if (ns > 3 && idx >= o3 && idx < o3 + c3) {
        l = idx - o3;
        wc = C3[l >> 1]; wr = R3[l >> 1];
        uint hc = f32tof16(((l & 1) == 0 ? f16tof32(wc & 0xFFFFu) : f16tof32(wc >> 16))
                           + ((l & 1) == 0 ? f16tof32(wr & 0xFFFFu) : f16tof32(wr >> 16))) & 0xFFFFu;
        uint mask = ((l & 1) == 0) ? 0xFFFF0000u : 0x0000FFFFu;
        uint ins = ((l & 1) == 0) ? hc : (hc << 16);
        InterlockedAnd(C3[l >> 1], mask); InterlockedOr(C3[l >> 1], ins);
    }
}
)";

} // namespace AI::neural_network::gpu::shaders
