// channel_slice_shader.h - 通道区间拷贝 GPU 计算着色器（GLSL + HLSL）
//
// 职责：把 src 的通道区间 [src_off, src_off+count) 拷贝到 dst 的 [dst_off, dst_off+count)
//   dst[b, dst_off + c, h, w] = src[b, src_off + c, h, w]    c ∈ [0, count)
// 一个原语同时覆盖：前向 chunk 拆分、反向梯度拆分与回填（写入调用方目标缓冲见算子头注释）。
//
// 【整缓冲覆盖（关键语义）】线程数 = B*C_dst*HW，即**目标缓冲的每一个元素都被写入**：
//   - 通道落在 [dst_off, dst_off+count) → 从源区拷贝
//   - 其余通道（含 [0, dst_off)）        → 显式写 0.0
// 缘由：GPU 存储缓冲新分配时内容**未定义**（GL glBufferData(..., nullptr, ...)、DX12 DEFAULT-heap
// UAV 均不保证清零），而训练循环中缓冲反复释放/重分配、驱动会复用脏块。若只写切片区间，
// 目标缓冲前缀会是随机脏值，且与 CPU 路径（显式零填充）语义不等价。
//
// 【部分写（k_channel_slice_into_*）】上面那对 shader 覆盖**整个目标缓冲**，因此不能用于
// "在更宽的目标缓冲里只填一段"的场景（会把相邻分块清零）。C2f 组装 cat 输出正属此类：
// 目标缓冲由调用方一次性分配，随后逐段写入 [i*h, (i+1)*h)，区间外必须**保留原值**。
// 故独立提供第二对 shader，语义**只写不碰**：
//   for c ∈ [0, count): dst[b, dst_off + c, s] = src[b, src_off + c, s]
//   区间外（[0, dst_off) 与 [dst_off+count, C_dst)）一个字节都不写。
// 线程数 = B*count*HW（只扫要写的区域，无需扫全缓冲）。
// 两对 shader 语义相反、互不替代，故不合并为模式位。
//
// 【约束】GLSL uniform 必须命名为 push_constant_1_N，全部为 int

#pragma once

namespace AI::neural_network::gpu::shaders {

// binding: [0]=src, [1]=dst
// push_constants: [0]=B, [1]=C_src, [2]=C_dst, [3]=HW, [4]=src_off, [5]=dst_off, [6]=count, [7]=total(B*C_dst*HW)
inline const char* k_channel_slice_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Src { float d[]; } src_buf;
layout(std430, binding = 1) buffer Dst { float d[]; } dst_buf;

uniform int push_constant_1_0;  // B
uniform int push_constant_1_1;  // C_src
uniform int push_constant_1_2;  // C_dst
uniform int push_constant_1_3;  // HW
uniform int push_constant_1_4;  // src_off
uniform int push_constant_1_5;  // dst_off
uniform int push_constant_1_6;  // count
uniform int push_constant_1_7;  // total = B*C_dst*HW（目标缓冲全量）

void main() {
    uint gid = gl_GlobalInvocationID.x;
    if (gid >= uint(push_constant_1_7)) return;

    int HW = push_constant_1_3;
    int C_dst = push_constant_1_2;
    int idx = int(gid);
    int s = idx % HW;
    int c_dst = (idx / HW) % C_dst;
    int b = idx / (C_dst * HW);

    // 切片区间之外的目标通道显式写 0，保证整缓冲都有定义值
    int c_lo = push_constant_1_5;
    int c_hi = c_lo + push_constant_1_6;
    if (c_dst < c_lo || c_dst >= c_hi) {
        dst_buf.d[idx] = 0.0;
        return;
    }

    int c = c_dst - c_lo;  // 源侧相对通道
    int src_idx = b * push_constant_1_1 * HW + (push_constant_1_4 + c) * HW + s;
    dst_buf.d[idx] = src_buf.d[src_idx];
}
)";

// HLSL（DX12 原生）：binding u0=src, u1=dst
// push_constants: [0]=B,[1]=C_src,[2]=C_dst,[3]=HW,[4]=src_off,[5]=dst_off,[6]=count,[7]=total(B*C_dst*HW)
inline const char* k_channel_slice_hlsl = R"(
RWStructuredBuffer<float> src_buf : register(u0);
RWStructuredBuffer<float> dst_buf : register(u1);

cbuffer ChannelSliceParams : register(b0) {
    int push_constant_1_0;  // B
    int push_constant_1_1;  // C_src
    int push_constant_1_2;  // C_dst
    int push_constant_1_3;  // HW
    int push_constant_1_4;  // src_off
    int push_constant_1_5;  // dst_off
    int push_constant_1_6;  // count
    int push_constant_1_7;  // total = B*C_dst*HW（目标缓冲全量）
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint gid = DTid.x;
    if (gid >= uint(push_constant_1_7)) return;

    int HW = push_constant_1_3;
    int C_dst = push_constant_1_2;
    int idx = int(gid);
    int s = idx % HW;
    int c_dst = (idx / HW) % C_dst;
    int b = idx / (C_dst * HW);

    // 切片区间之外的目标通道显式写 0，保证整缓冲都有定义值
    int c_lo = push_constant_1_5;
    int c_hi = c_lo + push_constant_1_6;
    if (c_dst < c_lo || c_dst >= c_hi) {
        dst_buf[idx] = 0.0;
        return;
    }

    int c = c_dst - c_lo;  // 源侧相对通道
    int src_idx = b * push_constant_1_1 * HW + (push_constant_1_4 + c) * HW + s;
    dst_buf[idx] = src_buf[src_idx];
}
)";

// ── 部分写版本：只在目标缓冲的指定通道区间内写入，区间外一律不碰（保留原值）──
// 用于 C2f 组装 cat 输出：目标缓冲已由调用方分配（宽度 = cat 通道总数），逐段填充。
// 线程数 = B*count*HW（仅覆盖要写的区域）；不再需要 C_dst 参与索引分解，
// 但 C_dst 必须传（用于按真实目标布局计算 dst 步长）。
// binding: [0]=src, [1]=dst
// push_constants: [0]=B, [1]=C_src, [2]=C_dst, [3]=HW, [4]=src_off, [5]=dst_off,
//                 [6]=count, [7]=total(B*count*HW)
inline const char* k_channel_slice_into_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Src { float d[]; } src_buf;
layout(std430, binding = 1) buffer Dst { float d[]; } dst_buf;

uniform int push_constant_1_0;  // B
uniform int push_constant_1_1;  // C_src
uniform int push_constant_1_2;  // C_dst
uniform int push_constant_1_3;  // HW
uniform int push_constant_1_4;  // src_off
uniform int push_constant_1_5;  // dst_off
uniform int push_constant_1_6;  // count
uniform int push_constant_1_7;  // total = B*count*HW（仅写入区）

void main() {
    uint gid = gl_GlobalInvocationID.x;
    if (gid >= uint(push_constant_1_7)) return;

    int HW = push_constant_1_3;
    int count = push_constant_1_6;
    int idx = int(gid);
    // 写入区按 (b, c, s) 行主序展开，c 是**相对**切片通道（∈ [0, count)）
    int s = idx % HW;
    int c = (idx / HW) % count;
    int b = idx / (count * HW);

    int src_idx = b * push_constant_1_1 * HW
                + (push_constant_1_4 + c) * HW + s;
    int dst_idx = b * push_constant_1_2 * HW
                + (push_constant_1_5 + c) * HW + s;
    // 只写这一段：区间外不参与、不置零
    dst_buf.d[dst_idx] = src_buf.d[src_idx];
}
)";

// HLSL（DX12 原生）：binding u0=src, u1=dst
// push_constants: [0]=B,[1]=C_src,[2]=C_dst,[3]=HW,[4]=src_off,[5]=dst_off,[6]=count,[7]=total(B*count*HW)
inline const char* k_channel_slice_into_hlsl = R"(
RWStructuredBuffer<float> src_buf : register(u0);
RWStructuredBuffer<float> dst_buf : register(u1);

cbuffer ChannelSliceIntoParams : register(b0) {
    int push_constant_1_0;  // B
    int push_constant_1_1;  // C_src
    int push_constant_1_2;  // C_dst
    int push_constant_1_3;  // HW
    int push_constant_1_4;  // src_off
    int push_constant_1_5;  // dst_off
    int push_constant_1_6;  // count
    int push_constant_1_7;  // total = B*count*HW（仅写入区）
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint gid = DTid.x;
    if (gid >= uint(push_constant_1_7)) return;

    int HW = push_constant_1_3;
    int count = push_constant_1_6;
    int idx = int(gid);
    // 写入区按 (b, c, s) 行主序展开，c 是**相对**切片通道（∈ [0, count)）
    int s = idx % HW;
    int c = (idx / HW) % count;
    int b = idx / (count * HW);

    int src_idx = b * push_constant_1_1 * HW
                + (push_constant_1_4 + c) * HW + s;
    int dst_idx = b * push_constant_1_2 * HW
                + (push_constant_1_5 + c) * HW + s;
    // 只写这一段：区间外不参与、不置零
    dst_buf[dst_idx] = src_buf[src_idx];
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// P2 路线 A · fp16 packed 变体（约定同 conv2d_gemm_shader.h P2 块）。
// 纯搬运半字：索引/区间语义与 fp32 版逐 token 相同；区间外写 0 = pack(+0)。
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_channel_slice_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Src { uint d[]; } src_buf;
layout(std430, binding = 1) buffer Dst { uint d[]; } dst_buf;

uniform int push_constant_1_0;  // B
uniform int push_constant_1_1;  // C_src
uniform int push_constant_1_2;  // C_dst
uniform int push_constant_1_3;  // HW
uniform int push_constant_1_4;  // src_off
uniform int push_constant_1_5;  // dst_off
uniform int push_constant_1_6;  // count
uniform int push_constant_1_7;  // total = B*C_dst*HW

float load_src(int i) {
    uint w = src_buf.d[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
void store_dst(int i, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { atomicAnd(dst_buf.d[wi], 0xFFFF0000u); atomicOr(dst_buf.d[wi], h); }
    else              { atomicAnd(dst_buf.d[wi], 0x0000FFFFu); atomicOr(dst_buf.d[wi], h << 16); }
}

void main() {
    uint gid = gl_GlobalInvocationID.x;
    if (gid >= uint(push_constant_1_7)) return;

    int HW = push_constant_1_3;
    int C_dst = push_constant_1_2;
    int idx = int(gid);
    int s = idx % HW;
    int c_dst = (idx / HW) % C_dst;
    int b = idx / (C_dst * HW);

    int c_lo = push_constant_1_5;
    int c_hi = c_lo + push_constant_1_6;
    if (c_dst < c_lo || c_dst >= c_hi) {
        store_dst(idx, 0.0);
        return;
    }

    int c = c_dst - c_lo;
    int src_idx = b * push_constant_1_1 * HW + (push_constant_1_4 + c) * HW + s;
    store_dst(idx, load_src(src_idx));
}
)";

inline const char* k_channel_slice_fp16_hlsl = R"(
RWStructuredBuffer<uint> src_buf : register(u0);
RWStructuredBuffer<uint> dst_buf : register(u1);

cbuffer ChannelSliceParams : register(b0) {
    int push_constant_1_0;  // B
    int push_constant_1_1;  // C_src
    int push_constant_1_2;  // C_dst
    int push_constant_1_3;  // HW
    int push_constant_1_4;  // src_off
    int push_constant_1_5;  // dst_off
    int push_constant_1_6;  // count
    int push_constant_1_7;  // total = B*C_dst*HW
}

float load_src(int i) {
    uint w = src_buf[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_dst(int i, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = (uint)i >> 1;
    if ((i & 1) == 0) { InterlockedAnd(dst_buf[wi], 0xFFFF0000u); InterlockedOr(dst_buf[wi], h); }
    else              { InterlockedAnd(dst_buf[wi], 0x0000FFFFu); InterlockedOr(dst_buf[wi], h << 16); }
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint gid = DTid.x;
    if (gid >= uint(push_constant_1_7)) return;

    int HW = push_constant_1_3;
    int C_dst = push_constant_1_2;
    int idx = int(gid);
    int s = idx % HW;
    int c_dst = (idx / HW) % C_dst;
    int b = idx / (C_dst * HW);

    int c_lo = push_constant_1_5;
    int c_hi = c_lo + push_constant_1_6;
    if (c_dst < c_lo || c_dst >= c_hi) {
        store_dst(idx, 0.0);
        return;
    }

    int c = c_dst - c_lo;
    int src_idx = b * push_constant_1_1 * HW + (push_constant_1_4 + c) * HW + s;
    store_dst(idx, load_src(src_idx));
}
)";

inline const char* k_channel_slice_into_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Src { uint d[]; } src_buf;
layout(std430, binding = 1) buffer Dst { uint d[]; } dst_buf;

uniform int push_constant_1_0;  // B
uniform int push_constant_1_1;  // C_src
uniform int push_constant_1_2;  // C_dst
uniform int push_constant_1_3;  // HW
uniform int push_constant_1_4;  // src_off
uniform int push_constant_1_5;  // dst_off
uniform int push_constant_1_6;  // count
uniform int push_constant_1_7;  // total = B*count*HW（仅写入区）

float load_src(int i) {
    uint w = src_buf.d[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
void store_dst(int i, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { atomicAnd(dst_buf.d[wi], 0xFFFF0000u); atomicOr(dst_buf.d[wi], h); }
    else              { atomicAnd(dst_buf.d[wi], 0x0000FFFFu); atomicOr(dst_buf.d[wi], h << 16); }
}

void main() {
    uint gid = gl_GlobalInvocationID.x;
    if (gid >= uint(push_constant_1_7)) return;

    int HW = push_constant_1_3;
    int count = push_constant_1_6;
    int idx = int(gid);
    int s = idx % HW;
    int c = (idx / HW) % count;
    int b = idx / (count * HW);

    int src_idx = b * push_constant_1_1 * HW
                + (push_constant_1_4 + c) * HW + s;
    int dst_idx = b * push_constant_1_2 * HW
                + (push_constant_1_5 + c) * HW + s;
    store_dst(dst_idx, load_src(src_idx));
}
)";

inline const char* k_channel_slice_into_fp16_hlsl = R"(
RWStructuredBuffer<uint> src_buf : register(u0);
RWStructuredBuffer<uint> dst_buf : register(u1);

cbuffer ChannelSliceIntoParams : register(b0) {
    int push_constant_1_0;  // B
    int push_constant_1_1;  // C_src
    int push_constant_1_2;  // C_dst
    int push_constant_1_3;  // HW
    int push_constant_1_4;  // src_off
    int push_constant_1_5;  // dst_off
    int push_constant_1_6;  // count
    int push_constant_1_7;  // total = B*count*HW
}

float load_src(int i) {
    uint w = src_buf[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_dst(int i, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = (uint)i >> 1;
    if ((i & 1) == 0) { InterlockedAnd(dst_buf[wi], 0xFFFF0000u); InterlockedOr(dst_buf[wi], h); }
    else              { InterlockedAnd(dst_buf[wi], 0x0000FFFFu); InterlockedOr(dst_buf[wi], h << 16); }
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint gid = DTid.x;
    if (gid >= uint(push_constant_1_7)) return;

    int HW = push_constant_1_3;
    int count = push_constant_1_6;
    int idx = int(gid);
    int s = idx % HW;
    int c = (idx / HW) % count;
    int b = idx / (count * HW);

    int src_idx = b * push_constant_1_1 * HW
                + (push_constant_1_4 + c) * HW + s;
    int dst_idx = b * push_constant_1_2 * HW
                + (push_constant_1_5 + c) * HW + s;
    store_dst(dst_idx, load_src(src_idx));
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// T8 融合拆分（MYLIB_V3_C2F_BWD_SLICE_FIXED）：把 grad_cat 的 (n+2) 个通道段
// **一次 dispatch** 写进各自目标缓冲，替代 (n+2) 次 k_channel_slice_into_*。
// c2f 反向的段→目标映射（与逐段版逐位一致）：
//   seg0        → dst0 = grad_cv1（通道步长 2h、基址 0 —— 直接落进 grad_cv1 的
//                  前半 [0,h)，使后面的 merge 只需回填 grad_f[1] 一段）
//   seg i (i≥1) → dst_i = grad_f[i]（通道步长 h、基址 0）
// 语义仍是「只写本段、区间外一个字节不碰」（与 k_channel_slice_into_* 相同）。
//
// binding: [0]=src, [1]=dst0, [2..8]=dst1..dst7（未用到的 dst 绑到 dst0：根签名
//          要求全部绑定；shader 只在 seg<count 时写对应槽，未用槽永不写）
// push_constants: [0]=B, [1]=C_src(=count*h), [2]=HW, [3]=count, [4]=total,
//                 [5]=h, [6..7]=占位（cbuffer 16B 对齐）
// 覆盖上限 count ≤ 8（= n+2 ≤ 8 ⇒ n ≤ 6）；超出时 c2f 回退逐段路径。
// 仅提供 fp32 变体：融合路径在 c2f 内按 dtype==fp32 门控，fp16 走回退路径。
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_channel_split_fused_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Src { float d[]; } src_buf;
layout(std430, binding = 1) buffer Dst0 { float d[]; } dst0;
layout(std430, binding = 2) buffer Dst1 { float d[]; } dst1;
layout(std430, binding = 3) buffer Dst2 { float d[]; } dst2;
layout(std430, binding = 4) buffer Dst3 { float d[]; } dst3;
layout(std430, binding = 5) buffer Dst4 { float d[]; } dst4;
layout(std430, binding = 6) buffer Dst5 { float d[]; } dst5;
layout(std430, binding = 7) buffer Dst6 { float d[]; } dst6;
layout(std430, binding = 8) buffer Dst7 { float d[]; } dst7;

uniform int push_constant_1_0;  // B
uniform int push_constant_1_1;  // C_src = count*h
uniform int push_constant_1_2;  // HW
uniform int push_constant_1_3;  // count
uniform int push_constant_1_4;  // total = count*B*h*HW
uniform int push_constant_1_5;  // h（每段通道数）
uniform int push_constant_1_6;  // 占位
uniform int push_constant_1_7;  // 占位

void main() {
    uint gid = gl_GlobalInvocationID.x;
    int total = push_constant_1_4;
    if (gid >= uint(total)) return;

    int B = push_constant_1_0;
    int C_src = push_constant_1_1;
    int HW = push_constant_1_2;
    int count = push_constant_1_3;
    int h = push_constant_1_5;

    int segvol = B * h * HW;
    int idx = int(gid);
    int seg = idx / segvol;
    if (seg >= count) return;            // 未用到的 dst 槽永不写
    int rem = idx - seg * segvol;
    int s = rem % HW;
    int c = (rem / HW) % h;
    int b = rem / (HW * h);

    int src_idx = b * C_src * HW + (seg * h + c) * HW + s;
    float v = src_buf.d[src_idx];

    if (seg == 0) {
        // dst0 = grad_cv1：通道步长 2h、基址 0（只写前半 [0,h)）
        dst0.d[b * (2 * h) * HW + c * HW + s] = v;
        return;
    }
    int d = b * h * HW + c * HW + s;
    if (seg == 1)      dst1.d[d] = v;
    else if (seg == 2) dst2.d[d] = v;
    else if (seg == 3) dst3.d[d] = v;
    else if (seg == 4) dst4.d[d] = v;
    else if (seg == 5) dst5.d[d] = v;
    else if (seg == 6) dst6.d[d] = v;
    else               dst7.d[d] = v;
}
)";

// HLSL（DX12 原生）：u0=src, u1=dst0, u2..u8=dst1..dst7；push_constants 同上（8 个 int）
inline const char* k_channel_split_fused_hlsl = R"(
RWStructuredBuffer<float> src_buf : register(u0);
RWStructuredBuffer<float> dst0 : register(u1);
RWStructuredBuffer<float> dst1 : register(u2);
RWStructuredBuffer<float> dst2 : register(u3);
RWStructuredBuffer<float> dst3 : register(u4);
RWStructuredBuffer<float> dst4 : register(u5);
RWStructuredBuffer<float> dst5 : register(u6);
RWStructuredBuffer<float> dst6 : register(u7);
RWStructuredBuffer<float> dst7 : register(u8);

cbuffer ChannelSplitFusedParams : register(b0) {
    int push_constant_1_0;  // B
    int push_constant_1_1;  // C_src = count*h
    int push_constant_1_2;  // HW
    int push_constant_1_3;  // count
    int push_constant_1_4;  // total = count*B*h*HW
    int push_constant_1_5;  // h（每段通道数）
    int push_constant_1_6;  // 占位
    int push_constant_1_7;  // 占位
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint gid = DTid.x;
    int total = push_constant_1_4;
    if (gid >= uint(total)) return;

    int B = push_constant_1_0;
    int C_src = push_constant_1_1;
    int HW = push_constant_1_2;
    int count = push_constant_1_3;
    int h = push_constant_1_5;

    int segvol = B * h * HW;
    int idx = int(gid);
    int seg = idx / segvol;
    if (seg >= count) return;
    int rem = idx - seg * segvol;
    int s = rem % HW;
    int c = (rem / HW) % h;
    int b = rem / (HW * h);

    int src_idx = b * C_src * HW + (seg * h + c) * HW + s;
    float v = src_buf[src_idx];

    if (seg == 0) {
        dst0[b * (2 * h) * HW + c * HW + s] = v;
        return;
    }
    int d = b * h * HW + c * HW + s;
    if (seg == 1)      dst1[d] = v;
    else if (seg == 2) dst2[d] = v;
    else if (seg == 3) dst3[d] = v;
    else if (seg == 4) dst4[d] = v;
    else if (seg == 5) dst5[d] = v;
    else if (seg == 6) dst6[d] = v;
    else               dst7[d] = v;
}
)";

// T14：融合拆分的 packed half 变体（与 fp32 版同一映射/同一 push_constants；纯搬运，
// half→float→half 往返精确 ⇒ 与路线 A/fp32 逐位一致）。name 不含 `_fp16_native`
//（无 float16_t 计算，不需要 DXC cs_6_2），由 c2f 按 dtype 直接选源。
inline const char* k_channel_split_fused_fp16_hlsl = R"(
RWStructuredBuffer<uint> src_buf : register(u0);
RWStructuredBuffer<uint> dst0 : register(u1);
RWStructuredBuffer<uint> dst1 : register(u2);
RWStructuredBuffer<uint> dst2 : register(u3);
RWStructuredBuffer<uint> dst3 : register(u4);
RWStructuredBuffer<uint> dst4 : register(u5);
RWStructuredBuffer<uint> dst5 : register(u6);
RWStructuredBuffer<uint> dst6 : register(u7);
RWStructuredBuffer<uint> dst7 : register(u8);

cbuffer ChannelSplitFusedFp16Params : register(b0) {
    int push_constant_1_0;  // B
    int push_constant_1_1;  // C_src = count*h
    int push_constant_1_2;  // HW
    int push_constant_1_3;  // count
    int push_constant_1_4;  // total = count*B*h*HW
    int push_constant_1_5;  // h（每段通道数）
    int push_constant_1_6;  // 占位
    int push_constant_1_7;  // 占位
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint gid = DTid.x;
    int total = push_constant_1_4;
    if (gid >= uint(total)) return;

    int B = push_constant_1_0;
    int C_src = push_constant_1_1;
    int HW = push_constant_1_2;
    int count = push_constant_1_3;
    int h = push_constant_1_5;

    int segvol = B * h * HW;
    int idx = int(gid);
    int seg = idx / segvol;
    if (seg >= count) return;
    int rem = idx - seg * segvol;
    int s = rem % HW;
    int c = (rem / HW) % h;
    int b = rem / (HW * h);

    int src_idx = b * C_src * HW + (seg * h + c) * HW + s;
    uint sw = src_buf[src_idx >> 1];
    float v = f16tof32(((src_idx & 1) == 0) ? (sw & 0xFFFFu) : (sw >> 16));

    uint hh = f32tof16(v) & 0xFFFFu;
    int d = b * h * HW + c * HW + s;
    if (seg == 0) d = b * (2 * h) * HW + c * HW + s;
    uint wi = (uint)d >> 1;
    uint mask = ((d & 1) == 0) ? 0xFFFF0000u : 0x0000FFFFu;
    uint ins = ((d & 1) == 0) ? hh : (hh << 16);
    if (seg == 0)      { InterlockedAnd(dst0[wi], mask); InterlockedOr(dst0[wi], ins); }
    else if (seg == 1) { InterlockedAnd(dst1[wi], mask); InterlockedOr(dst1[wi], ins); }
    else if (seg == 2) { InterlockedAnd(dst2[wi], mask); InterlockedOr(dst2[wi], ins); }
    else if (seg == 3) { InterlockedAnd(dst3[wi], mask); InterlockedOr(dst3[wi], ins); }
    else if (seg == 4) { InterlockedAnd(dst4[wi], mask); InterlockedOr(dst4[wi], ins); }
    else if (seg == 5) { InterlockedAnd(dst5[wi], mask); InterlockedOr(dst5[wi], ins); }
    else if (seg == 6) { InterlockedAnd(dst6[wi], mask); InterlockedOr(dst6[wi], ins); }
    else               { InterlockedAnd(dst7[wi], mask); InterlockedOr(dst7[wi], ins); }
}
)";

} // namespace AI::neural_network::gpu::shaders
