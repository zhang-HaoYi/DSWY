// concat_shader.h - Concat 算子 GPU 计算着色器（GLSL）
//
// 职责：
// - 沿指定维度拼接多个输入张量（每线程一个输出元素）
// - 支持最多 8 个输入（超出回退 CPU）
//
// 算法（必须与 CPU 版 concat_operator.cpp 的 [p][c][s] 布局逐字对齐）：
//   把输出线性下标 gid 还原为 [p][c][s]：
//     p = gid / (total_dim * suffix)          // prefix 维（最外层）
//     c = (gid / suffix) % total_dim          // concat 维（0..total_dim-1，跨输入连续）
//     s = gid % suffix                        // 后缀维
//   再由 c 定位所属输入 i（cum_i <= c < cum_i + ds_i），输入内索引：
//     src = (p * ds_i + (c - cum_i)) * suffix + s
//   ⇒ out[gid] = in_i[src]
//
// 【注意】早期版本按「每个输入占一段连续 gid（[i][p][c_i][s]）」枚举，并用
// `src = row * prefix + col` 取源 —— 两者在 prefix == 1 时都还看不太出来，
// 但在 prefix > 1 时**写侧与读侧同时错**，且既不回退也不报错（静默错值）。
//
// 【约束】uniform 必须命名为 push_constant_1_N，全部为 int 类型

#pragma once

#include <string>

namespace AI::neural_network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Concat 前向：沿 dim 拼接 N 个输入
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0..7]=输入缓冲（最多8个，未用的绑到输出缓冲）, [8]=输出缓冲
// push_constants:
//   [0]=total_elems, [1]=num_inputs, [2]=prefix, [3]=suffix,
//   [4..11]=dim_sizes[0..7]（各输入在 concat 维度的大小）
//   注：[2]=prefix 已不再被核内读取（新公式只需 suffix + dim_sizes），
//       保留槽位以维持与 CPU 侧 push constant 打包布局一致。
inline const char* k_concat_forward_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer In0  { float d[]; } in0;
layout(std430, binding = 1) buffer In1  { float d[]; } in1;
layout(std430, binding = 2) buffer In2  { float d[]; } in2;
layout(std430, binding = 3) buffer In3  { float d[]; } in3;
layout(std430, binding = 4) buffer In4  { float d[]; } in4;
layout(std430, binding = 5) buffer In5  { float d[]; } in5;
layout(std430, binding = 6) buffer In6  { float d[]; } in6;
layout(std430, binding = 7) buffer In7  { float d[]; } in7;
layout(std430, binding = 8) buffer Out  { float d[]; } out_buf;

uniform int push_constant_1_0;   // total_elems
uniform int push_constant_1_1;   // num_inputs
uniform int push_constant_1_2;   // prefix
uniform int push_constant_1_3;   // suffix
uniform int push_constant_1_4;   // dim_sizes[0]
uniform int push_constant_1_5;   // dim_sizes[1]
uniform int push_constant_1_6;   // dim_sizes[2]
uniform int push_constant_1_7;   // dim_sizes[3]
uniform int push_constant_1_8;   // dim_sizes[4]
uniform int push_constant_1_9;   // dim_sizes[5]
uniform int push_constant_1_10;  // dim_sizes[6]
uniform int push_constant_1_11;  // dim_sizes[7]

// 取第 i 个输入在 concat 维上的大小（i < num_inputs 才有意义）
int dim_size_at(int i) {
    return (i == 0) ? push_constant_1_4 :
           (i == 1) ? push_constant_1_5 :
           (i == 2) ? push_constant_1_6 :
           (i == 3) ? push_constant_1_7 :
           (i == 4) ? push_constant_1_8 :
           (i == 5) ? push_constant_1_9 :
           (i == 6) ? push_constant_1_10 : push_constant_1_11;
}

void main() {
    uint gid = gl_GlobalInvocationID.x;
    if (gid >= uint(push_constant_1_0)) return;

    int num_inputs = push_constant_1_1;
    int suffix = push_constant_1_3;
    if (num_inputs <= 0 || suffix <= 0) return;

    // concat 维总长 = 各输入在 dim 上的大小之和
    int total_dim = 0;
    for (int i = 0; i < num_inputs && i < 8; i++) {
        total_dim += dim_size_at(i);
    }
    if (total_dim <= 0) return;

    // 输出布局 [p][c][s]（与 CPU 版一致）
    uint p = gid / (uint(total_dim) * uint(suffix));
    uint c = (gid / uint(suffix)) % uint(total_dim);
    uint s = gid % uint(suffix);

    // 由 c 定位所属输入：cum <= c < cum + ds
    int cum = 0;
    for (int i = 0; i < num_inputs && i < 8; i++) {
        int ds = dim_size_at(i);
        if (c < uint(cum + ds)) {
            uint src = (p * uint(ds) + (c - uint(cum))) * uint(suffix) + s;
            float val;
            if (i == 0) val = in0.d[src];
            else if (i == 1) val = in1.d[src];
            else if (i == 2) val = in2.d[src];
            else if (i == 3) val = in3.d[src];
            else if (i == 4) val = in4.d[src];
            else if (i == 5) val = in5.d[src];
            else if (i == 6) val = in6.d[src];
            else val = in7.d[src];
            out_buf.d[gid] = val;
            return;
        }
        cum += ds;
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Concat 前向 HLSL（DX12 原生）：沿 dim 拼接 N 个输入
// binding: u0..u7=输入缓冲（最多8个），u8=输出缓冲
// push_constants: [0]=total_elems,[1]=num_inputs,[2]=prefix,[3]=suffix,
//                 [4..11]=dim_sizes[0..7]（[2]=prefix 同 GLSL：保留槽位但核内不再读取）
//
// 算法与 GLSL 版逐字一致（输出布局 [p][c][s]，见上方 GLSL 注释）；
// 注意 c = (gid / suffix) % total_dim 中 total_dim 需先由 dim_sizes 求和得出。
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_concat_forward_hlsl = R"(
RWStructuredBuffer<float> in0_buf : register(u0);
RWStructuredBuffer<float> in1_buf : register(u1);
RWStructuredBuffer<float> in2_buf : register(u2);
RWStructuredBuffer<float> in3_buf : register(u3);
RWStructuredBuffer<float> in4_buf : register(u4);
RWStructuredBuffer<float> in5_buf : register(u5);
RWStructuredBuffer<float> in6_buf : register(u6);
RWStructuredBuffer<float> in7_buf : register(u7);
RWStructuredBuffer<float> out_buf  : register(u8);

cbuffer ConcatParams : register(b0) {
    int push_constant_1_0;   // total_elems
    int push_constant_1_1;   // num_inputs
    int push_constant_1_2;   // prefix
    int push_constant_1_3;   // suffix
    int push_constant_1_4;   // dim_sizes[0]
    int push_constant_1_5;   // dim_sizes[1]
    int push_constant_1_6;   // dim_sizes[2]
    int push_constant_1_7;   // dim_sizes[3]
    int push_constant_1_8;   // dim_sizes[4]
    int push_constant_1_9;   // dim_sizes[5]
    int push_constant_1_10;  // dim_sizes[6]
    int push_constant_1_11;  // dim_sizes[7]
}

// 取第 i 个输入在 concat 维上的大小（i < num_inputs 才有意义）
int dim_size_at(int i) {
    return (i == 0) ? push_constant_1_4 :
           (i == 1) ? push_constant_1_5 :
           (i == 2) ? push_constant_1_6 :
           (i == 3) ? push_constant_1_7 :
           (i == 4) ? push_constant_1_8 :
           (i == 5) ? push_constant_1_9 :
           (i == 6) ? push_constant_1_10 : push_constant_1_11;
}

float load_input(int i, uint src) {
    if (i == 0) return in0_buf[src];
    else if (i == 1) return in1_buf[src];
    else if (i == 2) return in2_buf[src];
    else if (i == 3) return in3_buf[src];
    else if (i == 4) return in4_buf[src];
    else if (i == 5) return in5_buf[src];
    else if (i == 6) return in6_buf[src];
    else return in7_buf[src];
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint gid = DTid.x;
    if (gid >= uint(push_constant_1_0)) return;

    int num_inputs = push_constant_1_1;
    int suffix = push_constant_1_3;
    if (num_inputs <= 0 || suffix <= 0) return;

    // concat 维总长 = 各输入在 dim 上的大小之和
    int total_dim = 0;
    for (int i = 0; i < num_inputs && i < 8; i++) {
        total_dim += dim_size_at(i);
    }
    if (total_dim <= 0) return;

    // 输出布局 [p][c][s]（与 CPU 版一致）
    uint p = gid / (uint(total_dim) * uint(suffix));
    uint c = (gid / uint(suffix)) % uint(total_dim);
    uint s = gid % uint(suffix);

    // 由 c 定位所属输入：cum <= c < cum + ds
    int cum = 0;
    for (int i = 0; i < num_inputs && i < 8; i++) {
        int ds = dim_size_at(i);
        if (c < uint(cum + ds)) {
            uint src = (p * uint(ds) + (c - uint(cum))) * uint(suffix) + s;
            out_buf[gid] = load_input(i, src);
            return;
        }
        cum += ds;
    }
}
)";

} // namespace AI::neural_network::gpu::shaders
