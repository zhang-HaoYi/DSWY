// elementwise_add_shader.h - 逐元素相加 GPU 计算着色器（GLSL + HLSL）
//
// 职责：out[i] = a[i] + b[i]，结果非有限（NaN / ±inf）时置 0
// 用途（两者共用同一原语）：
//   1) C2f bottleneck 的 shortcut 前向：f_{i+2} = t + f_{i+1}（残差相加）
//   2) C2f 反向的梯度累加：grad_f[i+1] += g_res / grad_f[i+1] += g_out
//
// 【NaN/inf 防护为何下沉到本原语（关键设计）】
// C2f 反向的**全部**梯度累加点都经过本原语，因此把 sanitize 放在这里，
// 就能用**零额外 kernel、零额外传输**的代价阻断 NaN 沿反向链传播：
// 一旦某个卷积输出先出现 NaN，它随后会被累加进上层梯度；若此处不置 0，
// NaN 会污染整条反向链（并让 MSVC 非有限算术在后续 shader 中放大成 inf）。
// 代价是"前向残差相加"也一并 sanitize —— 这是刻意的语义选择：前向里的
// NaN 同样只可能来自上游已损坏的数值，静默置 0 比让整轮训练归零更可诊断。
//
// 【约束】GLSL uniform / HLSL cbuffer 变量名统一为 push_constant_1_N，全部为 int

#pragma once

namespace AI::neural_network::gpu::shaders {

// binding: [0]=a, [1]=b, [2]=out
// push_constants: [0]=n（元素总数）
inline const char* k_elementwise_add_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer A   { float d[]; } a_buf;
layout(std430, binding = 1) buffer B   { float d[]; } b_buf;
layout(std430, binding = 2) buffer Out { float d[]; } out_buf;

uniform int push_constant_1_0;  // n：元素总数（线程数 / 边界上界）

void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i >= uint(push_constant_1_0)) return;
    float v = a_buf.d[i] + b_buf.d[i];
    // 非有限值置 0：反向累加点全部走这里，故此处即"零额外开销"的 NaN 传播阻断点
    out_buf.d[i] = (isnan(v) || isinf(v)) ? 0.0 : v;
}
)";

// HLSL（DX12 原生，不经 GLSL→HLSL 翻译器）：u0=a, u1=b, u2=out
// push_constants: [0]=n；[1..3] 为占位符（cbuffer 16 字节对齐，只为 1 个常量时仍需声明 4 个 int）
inline const char* k_elementwise_add_hlsl = R"(
RWStructuredBuffer<float> a_buf   : register(u0);
RWStructuredBuffer<float> b_buf   : register(u1);
RWStructuredBuffer<float> out_buf : register(u2);

cbuffer ElementwiseAddParams : register(b0) {
    int push_constant_1_0;  // n：元素总数（线程数 / 边界上界）
    int push_constant_1_1;  // placeholder (alignment)
    int push_constant_1_2;  // placeholder (alignment)
    int push_constant_1_3;  // placeholder (alignment)
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint i = DTid.x;
    if (i >= uint(push_constant_1_0)) return;
    float v = a_buf[i] + b_buf[i];
    // 与 GLSL 版逐行语义一致：非有限值置 0
    out_buf[i] = (isnan(v) || isinf(v)) ? 0.0f : v;
}
)";

} // namespace AI::neural_network::gpu::shaders
