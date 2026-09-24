// center_weight_shader.h - TAA 中心距离权重计算着色器（GLSL + HLSL）
//
// 职责：
// - 为 GPU 常驻训练路径提供逐元素中心权重核：w = clamp(exp(-x), w_min, 1)
//   （x = d²/2σ²，d 为 anchor 中心到所分配 GT 中心的距离，σ 预先在 CPU/GPU 端算好）
// - 与 CPU 侧 core::exp_neg_clamp（cpu_dispatch.h）语义一致：
//   分配阶段 GPU 常驻时避免 x 数组回传 CPU
// - 复用现有调度约定：binding + push_constant_1_N（int），float 参数经 intBitsToFloat 传入
//
// 调度约定：
//   binding [0] = 输入 x[]，[1] = 输出 w[]
//   push_constant_1_0 = n（元素总数）
//   push_constant_1_1 = w_min 的 IEEE-754 位模式（int，着色器内 intBitsToFloat 还原）

#pragma once

#include <string>

namespace AI::neural_network::gpu::shaders {

// ─── GLSL 430（RHI-GL）───
inline const char* k_center_weight_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer InX { float xin[]; };
layout(std430, binding = 1) buffer OutW { float wout[]; };

// 【约束】uniform必须命名为push_constant_1_N，全部为int类型（旧框架约束）
uniform int push_constant_1_0;  // n：元素总数
uniform int push_constant_1_1;  // w_min 的 IEEE-754 位模式

void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i >= uint(push_constant_1_0)) return;
    float v = exp(-xin[i]);
    float wmin = intBitsToFloat(push_constant_1_1);
    wout[i] = clamp(v, wmin, 1.0);
}
)";

// ─── HLSL（RHI-DX12）───
inline const char* k_center_weight_hlsl = R"(
RWStructuredBuffer<float> xbuf : register(u0);
RWStructuredBuffer<float> wbuf : register(u1);

cbuffer CenterWeightParams : register(b0) {
    int push_constant_1_0;  // n：元素总数
    int push_constant_1_1;  // w_min 的 IEEE-754 位模式
    int push_constant_1_2;  // placeholder (alignment)
    int push_constant_1_3;  // placeholder (alignment)
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint i = DTid.x;
    if (i >= uint(push_constant_1_0)) return;
    float v = exp(-xbuf[i]);
    float wmin = asfloat(push_constant_1_1);
    wbuf[i] = clamp(v, wmin, 1.0);
}
)";

} // namespace AI::neural_network::gpu::shaders
