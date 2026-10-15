// elementwise_add_shader.h - 逐元素相加 GPU 计算着色器（GLSL + HLSL）
//
// 职责：out[i] = a[i] + b[i]，结果非有限（NaN / ±inf）时置 0
// 用途（两者共用同一原语）：
//   1) C2f bottleneck 的 shortcut 前向：f_{i+2} = t + f_{i+1}（残差相加）
//   2) C2f 反向的梯度累加：grad_f[i+1] += g_res / grad_f[i+1] += g_out
//
// 【NaN/inf 防护为何下沉到本原语（关键设计）】
// 本原语覆盖 C2f 反向的**add 累加点**（grad_f[i+1] += g_res / += g_out）；
// 把 sanitize 放在这些累加点上，就能用**零额外 kernel、零额外传输**的代价
// 阻断"经累加传播"的 NaN：一旦某个卷积输出先出现 NaN，它随后会被累加进上层梯度，
// 若此处不置 0，NaN 会污染整条反向链（并让 MSVC 非有限算术在后续 shader 中放大成 inf）。
// **注意：这不是对 CPU 版 sanitize_grad 的功能等价** —— CPU 版是在整条 cv1 反向链跑完后
// 对 grad_input 做**一次统一置零**（c2f_operator.cpp:490 的 sanitize_grad(g_cv1)），
// 而本原语只 sanitize"累加点上的和"。未被本原语覆盖的至少有：cv1 反向链的输出本身，
// 以及只经 _channel_slice、从不参与任何 add 的 grad_f[0] —— 它们正是 CPU 版修复的那些张量。
// 故对 grad_input 的**最终** sanitize（含非 add 路径）必须在 C2f 层次显式再做一次（见 plan Task 5）。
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

// ═══════════════════════════════════════════════════════════════════════════
// P2 路线 A · fp16 packed 变体（约定同 conv2d_gemm_shader.h P2 块）
// out[i] = sanitize(a[i]+b[i])：读端 unpack→float、加法在 float 域完成（累加/
// 舍入只在写端落一次 half）、写端 16 位半字原子；c2f 反向 add 累加点的
// 舍入进 ON 轨对拍（方案 §10 P2 ③）。
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_elementwise_add_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer A   { uint d[]; } a_buf;
layout(std430, binding = 1) buffer B   { uint d[]; } b_buf;
layout(std430, binding = 2) buffer Out { uint d[]; } out_buf;

uniform int push_constant_1_0;  // n：元素总数（线程数 / 边界上界）

float load_a(int i) {
    uint w = a_buf.d[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
float load_b(int i) {
    uint w = b_buf.d[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
void store_o(int i, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { atomicAnd(out_buf.d[wi], 0xFFFF0000u); atomicOr(out_buf.d[wi], h); }
    else              { atomicAnd(out_buf.d[wi], 0x0000FFFFu); atomicOr(out_buf.d[wi], h << 16); }
}

void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i >= uint(push_constant_1_0)) return;
    float v = load_a(int(i)) + load_b(int(i));
    // 非有限值置 0（与 fp32 版同语义；half 溢出 inf 同样被拦）
    store_o(int(i), (isnan(v) || isinf(v)) ? 0.0 : v);
}
)";

inline const char* k_elementwise_add_fp16_hlsl = R"(
RWStructuredBuffer<uint> a_buf   : register(u0);
RWStructuredBuffer<uint> b_buf   : register(u1);
RWStructuredBuffer<uint> out_buf : register(u2);

cbuffer ElementwiseAddParams : register(b0) {
    int push_constant_1_0;  // n：元素总数（线程数 / 边界上界）
    int push_constant_1_1;  // placeholder (alignment)
    int push_constant_1_2;  // placeholder (alignment)
    int push_constant_1_3;  // placeholder (alignment)
}

float load_a(int i) {
    uint w = a_buf[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
float load_b(int i) {
    uint w = b_buf[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_o(int i, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = (uint)i >> 1;
    if ((i & 1) == 0) { InterlockedAnd(out_buf[wi], 0xFFFF0000u); InterlockedOr(out_buf[wi], h); }
    else              { InterlockedAnd(out_buf[wi], 0x0000FFFFu); InterlockedOr(out_buf[wi], h << 16); }
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint i = DTid.x;
    if (i >= uint(push_constant_1_0)) return;
    float v = load_a(int(i)) + load_b(int(i));
    store_o(int(i), (isnan(v) || isinf(v)) ? 0.0f : v);
}
)";

} // namespace AI::neural_network::gpu::shaders
