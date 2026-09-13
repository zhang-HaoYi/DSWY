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

} // namespace AI::neural_network::gpu::shaders
