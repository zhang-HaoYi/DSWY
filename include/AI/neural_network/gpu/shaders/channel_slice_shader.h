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

} // namespace AI::neural_network::gpu::shaders
