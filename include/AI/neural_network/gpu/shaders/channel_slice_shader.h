// channel_slice_shader.h - 通道区间拷贝 GPU 计算着色器（GLSL + HLSL）
//
// 职责：把 src 的通道区间 [src_off, src_off+count) 拷贝到 dst 的 [dst_off, dst_off+count)
//   dst[b, dst_off + c, h, w] = src[b, src_off + c, h, w]    c ∈ [0, count)
// 一个原语同时覆盖：前向 chunk 拆分、前向 cat 写入、反向梯度拆分、反向梯度回填。
//
// 【约束】GLSL uniform 必须命名为 push_constant_1_N，全部为 int

#pragma once

namespace AI::neural_network::gpu::shaders {

// binding: [0]=src, [1]=dst
// push_constants: [0]=B, [1]=C_src, [2]=C_dst, [3]=HW, [4]=src_off, [5]=dst_off, [6]=count, [7]=total(B*count*HW)
inline const char* k_channel_slice_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Src { float d[]; } src;
layout(std430, binding = 1) buffer Dst { float d[]; } dst;

uniform int push_constant_1_0;  // B
uniform int push_constant_1_1;  // C_src
uniform int push_constant_1_2;  // C_dst
uniform int push_constant_1_3;  // HW
uniform int push_constant_1_4;  // src_off
uniform int push_constant_1_5;  // dst_off
uniform int push_constant_1_6;  // count
uniform int push_constant_1_7;  // total = B*count*HW

void main() {
    uint gid = gl_GlobalInvocationID.x;
    if (gid >= uint(push_constant_1_7)) return;

    int HW = push_constant_1_3;
    int per_b = push_constant_1_6 * HW;
    int b = int(gid) / per_b;
    int r = int(gid) % per_b;
    int c = r / HW;
    int s = r % HW;

    int src_idx = b * push_constant_1_1 * HW + (push_constant_1_4 + c) * HW + s;
    int dst_idx = b * push_constant_1_2 * HW + (push_constant_1_5 + c) * HW + s;
    dst.d[dst_idx] = src.d[src_idx];
}
)";

// HLSL（DX12 原生）：binding u0=src, u1=dst
// push_constants: [0]=B,[1]=C_src,[2]=C_dst,[3]=HW,[4]=src_off,[5]=dst_off,[6]=count,[7]=total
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
    int push_constant_1_7;  // total
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint gid = DTid.x;
    if (gid >= uint(push_constant_1_7)) return;

    int HW = push_constant_1_3;
    int per_b = push_constant_1_6 * HW;
    int b = int(gid) / per_b;
    int r = int(gid) % per_b;
    int c = r / HW;
    int s = r % HW;

    int src_idx = b * push_constant_1_1 * HW + (push_constant_1_4 + c) * HW + s;
    int dst_idx = b * push_constant_1_2 * HW + (push_constant_1_5 + c) * HW + s;
    dst_buf[dst_idx] = src_buf[src_idx];
}
)";

} // namespace AI::neural_network::gpu::shaders
