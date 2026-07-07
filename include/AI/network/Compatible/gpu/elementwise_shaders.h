// elementwise_shaders.h - 逐元素运算计算着色器
// 提供逐元素加法和乘法的GPU加速实现
//
// 支持：
// - 逐元素加法（残差连接）
// - 逐元素乘法（门控机制）
// - 广播支持

#pragma once

#include <string>

namespace AI {
namespace network {
namespace compatible {
namespace gpu {
namespace shaders {

// ========== Elementwise Add (GLSL 430) ==========
// 用于C2f中的残差连接: output = input + shortcut
inline const char* elementwise_add_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer InputA { float data_a[]; };
layout(std430, binding = 1) buffer InputB { float data_b[]; };
layout(std430, binding = 2) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // element_count

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < element_count) {
        data_out[idx] = data_a[idx] + data_b[idx];
    }
}
)";

// ========== Elementwise Add (HLSL) ==========
inline const char* elementwise_add_shader_hlsl = R"(
RWByteAddressBuffer data_a : register(u0);
RWByteAddressBuffer data_b : register(u1);
RWByteAddressBuffer data_out : register(u2);

cbuffer ElementwiseParams : register(b0) {
    uint element_count;
    uint padding0;
    uint padding1;
    uint padding2;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (idx < element_count) {
        float a = asfloat(data_a.Load(idx * 4));
        float b = asfloat(data_b.Load(idx * 4));
        data_out.Store(idx * 4, asuint(a + b));
    }
}
)";

// ========== Elementwise Multiply (GLSL 430) ==========
// 用于门控机制: output = input * gate
inline const char* elementwise_mul_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer InputA { float data_a[]; };
layout(std430, binding = 1) buffer InputB { float data_b[]; };
layout(std430, binding = 2) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // element_count

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < element_count) {
        data_out[idx] = data_a[idx] * data_b[idx];
    }
}
)";

// ========== Elementwise Multiply (HLSL) ==========
inline const char* elementwise_mul_shader_hlsl = R"(
RWByteAddressBuffer data_a : register(u0);
RWByteAddressBuffer data_b : register(u1);
RWByteAddressBuffer data_out : register(u2);

cbuffer ElementwiseParams : register(b0) {
    uint element_count;
    uint padding0;
    uint padding1;
    uint padding2;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (idx < element_count) {
        float a = asfloat(data_a.Load(idx * 4));
        float b = asfloat(data_b.Load(idx * 4));
        data_out.Store(idx * 4, asuint(a * b));
    }
}
)";

// ========== Elementwise Add with Scale (GLSL 430) ==========
// 带缩放的残差连接: output = input + alpha * shortcut
inline const char* elementwise_add_scale_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer InputA { float data_a[]; };
layout(std430, binding = 1) buffer InputB { float data_b[]; };
layout(std430, binding = 2) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // element_count
uniform float alpha;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < element_count) {
        data_out[idx] = data_a[idx] + alpha * data_b[idx];
    }
}
)";

// ========== Elementwise Add with Scale (HLSL) ==========
inline const char* elementwise_add_scale_shader_hlsl = R"(
RWByteAddressBuffer data_a : register(u0);
RWByteAddressBuffer data_b : register(u1);
RWByteAddressBuffer data_out : register(u2);

cbuffer ElementwiseParams : register(b0) {
    uint element_count;
    float alpha;
    uint padding0;
    uint padding1;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (idx < element_count) {
        float a = asfloat(data_a.Load(idx * 4));
        float b = asfloat(data_b.Load(idx * 4));
        data_out.Store(idx * 4, asuint(a + alpha * b));
    }
}
)";

// ========== Scalar Multiply (GLSL 430) ==========
// 标量乘法: output = scalar * input
inline const char* scalar_mul_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // element_count
uniform float scalar;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < element_count) {
        data_out[idx] = scalar * data_in[idx];
    }
}
)";

// ========== Scalar Multiply (HLSL) ==========
inline const char* scalar_mul_shader_hlsl = R"(
RWByteAddressBuffer data_in : register(u0);
RWByteAddressBuffer data_out : register(u1);

cbuffer ScalarParams : register(b0) {
    uint element_count;
    float scalar;
    uint padding0;
    uint padding1;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (idx < element_count) {
        float x = asfloat(data_in.Load(idx * 4));
        data_out.Store(idx * 4, asuint(scalar * x));
    }
}
)";

} // namespace shaders
} // namespace gpu
} // namespace compatible
} // namespace network
} // namespace AI
