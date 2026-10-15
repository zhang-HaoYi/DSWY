// elementwise_shader.h - 逐元素运算计算着色器（GLSL）
//
// 职责：
// - 提供激活函数等逐元素 GPU 核的 GLSL 源码（首批 GLSL 先行，DX12 后补 HLSL）
// - 独立成文件，不写入弃用文件 rhi/compute_shader.h（见 GPU spec 1.5）
//
// 激活类型常量（push_constant[1]）：
//   0 = ReLU, 1 = Sigmoid, 2 = Tanh, 3 = LeakyReLU

#pragma once

#include <string>

namespace AI::neural_network::gpu::shaders {

// 激活函数逐元素计算着色器（GLSL 430）
inline const char* k_elementwise_activation_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input  { float x[]; };
layout(std430, binding = 1) buffer Output { float y[]; };

// 【约束】uniform必须命名为push_constant_1_N，全部为int类型（旧框架约束）
uniform int push_constant_1_0;  // n：元素总数
uniform int push_constant_1_1;  // act：激活类型 0=ReLU 1=Sigmoid 2=Tanh 3=LeakyReLU

void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i >= uint(push_constant_1_0)) return;
    float v = x[i];
    if (push_constant_1_1 == 0) {
        y[i] = v > 0.0 ? v : 0.0;
    } else if (push_constant_1_1 == 1) {
        y[i] = 1.0 / (1.0 + exp(-v));
    } else if (push_constant_1_1 == 2) {
        y[i] = tanh(v);
    } else {
        y[i] = v > 0.0 ? v : 0.01 * v;
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// 激活函数逐元素反向着色器：dX = dY * activation_derivative(X)
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=cached_input(前向输入), [1]=grad_output, [2]=grad_input
// push_constants: [0]=n, [1]=act_type
inline const char* k_elementwise_activation_backward_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer CachedInput { float x[]; };
layout(std430, binding = 1) buffer GradOut     { float dy[]; };
layout(std430, binding = 2) buffer GradIn      { float dx[]; };

uniform int push_constant_1_0;  // n：元素总数
uniform int push_constant_1_1;  // act：激活类型

void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i >= uint(push_constant_1_0)) return;
    float v = x[i];
    float g = dy[i];
    float d = 0.0;
    if (push_constant_1_1 == 0) {
        // ReLU: d = v > 0 ? 1 : 0
        d = v > 0.0 ? 1.0 : 0.0;
    } else if (push_constant_1_1 == 1) {
        // Sigmoid: d = s * (1 - s)，s = 1/(1+exp(-v))
        float s = 1.0 / (1.0 + exp(-v));
        d = s * (1.0 - s);
    } else if (push_constant_1_1 == 2) {
        // Tanh: d = 1 - t^2
        float t = tanh(v);
        d = 1.0 - t * t;
    } else {
        // LeakyReLU: d = v > 0 ? 1 : 0.01
        d = v > 0.0 ? 1.0 : 0.01;
    }
    dx[i] = g * d;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// SiLU 激活逐元素前向：y = x * sigmoid(x)
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=输入 x, [1]=输出 y
// push_constants: [0]=n
inline const char* k_elementwise_silu_forward_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input  { float x[]; };
layout(std430, binding = 1) buffer Output { float y[]; };

uniform int push_constant_1_0;  // n：元素总数

void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i >= uint(push_constant_1_0)) return;
    float v = x[i];
    float sig = 1.0 / (1.0 + exp(-v));
    y[i] = v * sig;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// SiLU 激活逐元素反向：dX = dY * (sig + x*sig*(1-sig))
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=cached_input(前向输入), [1]=grad_output, [2]=grad_input
// push_constants: [0]=n
inline const char* k_elementwise_silu_backward_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer CachedInput { float x[]; };
layout(std430, binding = 1) buffer GradOut     { float dy[]; };
layout(std430, binding = 2) buffer GradIn      { float dx[]; };

uniform int push_constant_1_0;  // n：元素总数

void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i >= uint(push_constant_1_0)) return;
    float v = x[i];
    float sig = 1.0 / (1.0 + exp(-v));
    float d = sig + v * sig * (1.0 - sig);   // d(silu)/dx
    dx[i] = dy[i] * d;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// SiLU 逐元素前向 HLSL（DX12 原生，RHI 就繁：后端差异按后端最优实现）
// 与 GLSL 版逻辑逐字对应：y = x * sigmoid(x)
// binding/常量约定同 GLSL：u0=输入 x, u1=输出 y；push[0]=n
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_elementwise_silu_forward_hlsl = R"(
RWStructuredBuffer<float> xbuf : register(u0);
RWStructuredBuffer<float> ybuf : register(u1);

cbuffer SiLUForwardParams : register(b0) {
    int push_constant_1_0;  // n：元素总数
    int push_constant_1_1;  // placeholder (alignment)
    int push_constant_1_2;  // placeholder (alignment)
    int push_constant_1_3;  // placeholder (alignment)
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint i = DTid.x;
    if (i >= uint(push_constant_1_0)) return;
    float v = xbuf[i];
    float sig = 1.0 / (1.0 + exp(-v));
    ybuf[i] = v * sig;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// SiLU 逐元素反向 HLSL（DX12 原生）：dX = dY * (sig + x*sig*(1-sig))
// binding：u0=输入 x, u1=grad_output, u2=grad_input；push[0]=n
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_elementwise_silu_backward_hlsl = R"(
RWStructuredBuffer<float> xbuf  : register(u0);
RWStructuredBuffer<float> dybuf : register(u1);
RWStructuredBuffer<float> dxbuf : register(u2);

cbuffer SiLUBackwardParams : register(b0) {
    int push_constant_1_0;  // n：元素总数
    int push_constant_1_1;  // placeholder (alignment)
    int push_constant_1_2;  // placeholder (alignment)
    int push_constant_1_3;  // placeholder (alignment)
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint i = DTid.x;
    if (i >= uint(push_constant_1_0)) return;
    float v = xbuf[i];
    float sig = 1.0 / (1.0 + exp(-v));
    dxbuf[i] = dybuf[i] * (sig + v * sig * (1.0 - sig));
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// 激活函数逐元素前向 HLSL（DX12 原生）
// binding: u0=输入 x, u1=输出 y；push[0]=n, push[1]=act
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_elementwise_activation_hlsl = R"(
RWStructuredBuffer<float> xbuf : register(u0);
RWStructuredBuffer<float> ybuf : register(u1);

cbuffer ActivationForwardParams : register(b0) {
    int push_constant_1_0;  // n：元素总数
    int push_constant_1_1;  // act：激活类型 0=ReLU 1=Sigmoid 2=Tanh 3=LeakyReLU
    int push_constant_1_2;  // placeholder (alignment)
    int push_constant_1_3;  // placeholder (alignment)
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint i = DTid.x;
    if (i >= uint(push_constant_1_0)) return;
    float v = xbuf[i];
    if (push_constant_1_1 == 0) {
        ybuf[i] = v > 0.0 ? v : 0.0;
    } else if (push_constant_1_1 == 1) {
        ybuf[i] = 1.0 / (1.0 + exp(-v));
    } else if (push_constant_1_1 == 2) {
        ybuf[i] = tanh(v);
    } else {
        ybuf[i] = v > 0.0 ? v : 0.01 * v;
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// 激活函数逐元素反向 HLSL（DX12 原生）：dX = dY * activation_derivative(X)
// binding: u0=cached_input(前向输入), u1=grad_output, u2=grad_input
// push[0]=n, push[1]=act_type
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_elementwise_activation_backward_hlsl = R"(
RWStructuredBuffer<float> xbuf  : register(u0);
RWStructuredBuffer<float> dybuf : register(u1);
RWStructuredBuffer<float> dxbuf : register(u2);

cbuffer ActivationBackwardParams : register(b0) {
    int push_constant_1_0;  // n：元素总数
    int push_constant_1_1;  // act：激活类型
    int push_constant_1_2;  // placeholder (alignment)
    int push_constant_1_3;  // placeholder (alignment)
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint i = DTid.x;
    if (i >= uint(push_constant_1_0)) return;
    float v = xbuf[i];
    float g = dybuf[i];
    float d = 0.0;
    if (push_constant_1_1 == 0) {
        d = v > 0.0 ? 1.0 : 0.0;
    } else if (push_constant_1_1 == 1) {
        float s = 1.0 / (1.0 + exp(-v));
        d = s * (1.0 - s);
    } else if (push_constant_1_1 == 2) {
        float t = tanh(v);
        d = 1.0 - t * t;
    } else {
        d = v > 0.0 ? 1.0 : 0.01;
    }
    dxbuf[i] = g * d;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// P2 路线 A · fp16 packed 存储变体（约定同 conv2d_gemm_shader.h P2 块：
// packed 半字布局 / 读端 unpack→float / 写端 16 位半字原子 / 算式与 fp32 版
// 逐 token 同构 / cfg.name 独立 `_fp16` 后缀 / OFF 轨不选中）。
// 逐点算子无归约（§6）：读入转 float 点算、写端落一次 half。
// ═══════════════════════════════════════════════════════════════════════════

// 激活函数逐元素前向（fp16 变体）
inline const char* k_elementwise_activation_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input  { uint x[]; };
layout(std430, binding = 1) buffer Output { uint y[]; };

uniform int push_constant_1_0;  // n：元素总数
uniform int push_constant_1_1;  // act：激活类型 0=ReLU 1=Sigmoid 2=Tanh 3=LeakyReLU

float load_x(int i) {
    uint w = x[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
void store_y(int i, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { atomicAnd(y[wi], 0xFFFF0000u); atomicOr(y[wi], h); }
    else              { atomicAnd(y[wi], 0x0000FFFFu); atomicOr(y[wi], h << 16); }
}

void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i >= uint(push_constant_1_0)) return;
    float v = load_x(int(i));
    float r;
    if (push_constant_1_1 == 0) {
        r = v > 0.0 ? v : 0.0;
    } else if (push_constant_1_1 == 1) {
        r = 1.0 / (1.0 + exp(-v));
    } else if (push_constant_1_1 == 2) {
        r = tanh(v);
    } else {
        r = v > 0.0 ? v : 0.01 * v;
    }
    store_y(int(i), r);
}
)";

// 激活函数逐元素反向（fp16 变体）：dX = dY * activation_derivative(X)
inline const char* k_elementwise_activation_backward_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer CachedInput { uint x[]; };
layout(std430, binding = 1) buffer GradOut     { uint dy[]; };
layout(std430, binding = 2) buffer GradIn      { uint dx[]; };

uniform int push_constant_1_0;  // n：元素总数
uniform int push_constant_1_1;  // act：激活类型

float load_x(int i) {
    uint w = x[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
float load_dy(int i) {
    uint w = dy[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
void store_dx(int i, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { atomicAnd(dx[wi], 0xFFFF0000u); atomicOr(dx[wi], h); }
    else              { atomicAnd(dx[wi], 0x0000FFFFu); atomicOr(dx[wi], h << 16); }
}

void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i >= uint(push_constant_1_0)) return;
    float v = load_x(int(i));
    float g = load_dy(int(i));
    float d = 0.0;
    if (push_constant_1_1 == 0) {
        d = v > 0.0 ? 1.0 : 0.0;
    } else if (push_constant_1_1 == 1) {
        float s = 1.0 / (1.0 + exp(-v));
        d = s * (1.0 - s);
    } else if (push_constant_1_1 == 2) {
        float t = tanh(v);
        d = 1.0 - t * t;
    } else {
        d = v > 0.0 ? 1.0 : 0.01;
    }
    store_dx(int(i), g * d);
}
)";

// SiLU 激活逐元素前向（fp16 变体）
inline const char* k_elementwise_silu_forward_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input  { uint x[]; };
layout(std430, binding = 1) buffer Output { uint y[]; };

uniform int push_constant_1_0;  // n：元素总数

float load_x(int i) {
    uint w = x[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
void store_y(int i, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { atomicAnd(y[wi], 0xFFFF0000u); atomicOr(y[wi], h); }
    else              { atomicAnd(y[wi], 0x0000FFFFu); atomicOr(y[wi], h << 16); }
}

void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i >= uint(push_constant_1_0)) return;
    float v = load_x(int(i));
    float sig = 1.0 / (1.0 + exp(-v));
    store_y(int(i), v * sig);
}
)";

// SiLU 激活逐元素反向（fp16 变体）：dX = dY * (sig + x*sig*(1-sig))
inline const char* k_elementwise_silu_backward_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer CachedInput { uint x[]; };
layout(std430, binding = 1) buffer GradOut     { uint dy[]; };
layout(std430, binding = 2) buffer GradIn      { uint dx[]; };

uniform int push_constant_1_0;  // n：元素总数

float load_x(int i) {
    uint w = x[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
float load_dy(int i) {
    uint w = dy[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
void store_dx(int i, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { atomicAnd(dx[wi], 0xFFFF0000u); atomicOr(dx[wi], h); }
    else              { atomicAnd(dx[wi], 0x0000FFFFu); atomicOr(dx[wi], h << 16); }
}

void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i >= uint(push_constant_1_0)) return;
    float v = load_x(int(i));
    float sig = 1.0 / (1.0 + exp(-v));
    float d = sig + v * sig * (1.0 - sig);
    store_dx(int(i), load_dy(int(i)) * d);
}
)";

// ── HLSL fp16 变体（DX12 原生；f32tof16/f16tof32 SM4+ 内建，零新工具链）──

inline const char* k_elementwise_silu_forward_fp16_hlsl = R"(
RWStructuredBuffer<uint> xbuf : register(u0);
RWStructuredBuffer<uint> ybuf : register(u1);

cbuffer SiLUForwardParams : register(b0) {
    int push_constant_1_0;  // n：元素总数
    int push_constant_1_1;  // placeholder (alignment)
    int push_constant_1_2;  // placeholder (alignment)
    int push_constant_1_3;  // placeholder (alignment)
}

float load_x(int i) {
    uint w = xbuf[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_y(int i, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = (uint)i >> 1;
    if ((i & 1) == 0) { InterlockedAnd(ybuf[wi], 0xFFFF0000u); InterlockedOr(ybuf[wi], h); }
    else              { InterlockedAnd(ybuf[wi], 0x0000FFFFu); InterlockedOr(ybuf[wi], h << 16); }
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint i = DTid.x;
    if (i >= uint(push_constant_1_0)) return;
    float v = load_x(int(i));
    float sig = 1.0 / (1.0 + exp(-v));
    store_y(int(i), v * sig);
}
)";

inline const char* k_elementwise_silu_backward_fp16_hlsl = R"(
RWStructuredBuffer<uint> xbuf  : register(u0);
RWStructuredBuffer<uint> dybuf : register(u1);
RWStructuredBuffer<uint> dxbuf : register(u2);

cbuffer SiLUBackwardParams : register(b0) {
    int push_constant_1_0;  // n：元素总数
    int push_constant_1_1;  // placeholder (alignment)
    int push_constant_1_2;  // placeholder (alignment)
    int push_constant_1_3;  // placeholder (alignment)
}

float load_x(int i) {
    uint w = xbuf[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
float load_dy(int i) {
    uint w = dybuf[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_dx(int i, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = (uint)i >> 1;
    if ((i & 1) == 0) { InterlockedAnd(dxbuf[wi], 0xFFFF0000u); InterlockedOr(dxbuf[wi], h); }
    else              { InterlockedAnd(dxbuf[wi], 0x0000FFFFu); InterlockedOr(dxbuf[wi], h << 16); }
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint i = DTid.x;
    if (i >= uint(push_constant_1_0)) return;
    float v = load_x(int(i));
    float sig = 1.0 / (1.0 + exp(-v));
    store_dx(int(i), load_dy(int(i)) * (sig + v * sig * (1.0 - sig)));
}
)";

inline const char* k_elementwise_activation_fp16_hlsl = R"(
RWStructuredBuffer<uint> xbuf : register(u0);
RWStructuredBuffer<uint> ybuf : register(u1);

cbuffer ActivationForwardParams : register(b0) {
    int push_constant_1_0;  // n：元素总数
    int push_constant_1_1;  // act：激活类型 0=ReLU 1=Sigmoid 2=Tanh 3=LeakyReLU
    int push_constant_1_2;  // placeholder (alignment)
    int push_constant_1_3;  // placeholder (alignment)
}

float load_x(int i) {
    uint w = xbuf[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_y(int i, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = (uint)i >> 1;
    if ((i & 1) == 0) { InterlockedAnd(ybuf[wi], 0xFFFF0000u); InterlockedOr(ybuf[wi], h); }
    else              { InterlockedAnd(ybuf[wi], 0x0000FFFFu); InterlockedOr(ybuf[wi], h << 16); }
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint i = DTid.x;
    if (i >= uint(push_constant_1_0)) return;
    float v = load_x(int(i));
    float r;
    if (push_constant_1_1 == 0) {
        r = v > 0.0 ? v : 0.0;
    } else if (push_constant_1_1 == 1) {
        r = 1.0 / (1.0 + exp(-v));
    } else if (push_constant_1_1 == 2) {
        r = tanh(v);
    } else {
        r = v > 0.0 ? v : 0.01 * v;
    }
    store_y(int(i), r);
}
)";

inline const char* k_elementwise_activation_backward_fp16_hlsl = R"(
RWStructuredBuffer<uint> xbuf  : register(u0);
RWStructuredBuffer<uint> dybuf : register(u1);
RWStructuredBuffer<uint> dxbuf : register(u2);

cbuffer ActivationBackwardParams : register(b0) {
    int push_constant_1_0;  // n：元素总数
    int push_constant_1_1;  // act：激活类型
    int push_constant_1_2;  // placeholder (alignment)
    int push_constant_1_3;  // placeholder (alignment)
}

float load_x(int i) {
    uint w = xbuf[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
float load_dy(int i) {
    uint w = dybuf[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_dx(int i, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = (uint)i >> 1;
    if ((i & 1) == 0) { InterlockedAnd(dxbuf[wi], 0xFFFF0000u); InterlockedOr(dxbuf[wi], h); }
    else              { InterlockedAnd(dxbuf[wi], 0x0000FFFFu); InterlockedOr(dxbuf[wi], h << 16); }
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint i = DTid.x;
    if (i >= uint(push_constant_1_0)) return;
    float v = load_x(int(i));
    float g = load_dy(int(i));
    float d = 0.0;
    if (push_constant_1_1 == 0) {
        d = v > 0.0 ? 1.0 : 0.0;
    } else if (push_constant_1_1 == 1) {
        float s = 1.0 / (1.0 + exp(-v));
        d = s * (1.0 - s);
    } else if (push_constant_1_1 == 2) {
        float t = tanh(v);
        d = 1.0 - t * t;
    } else {
        d = v > 0.0 ? 1.0 : 0.01;
    }
    store_dx(int(i), g * d);
}
)";

} // namespace AI::neural_network::gpu::shaders