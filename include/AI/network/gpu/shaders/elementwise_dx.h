#pragma once

namespace AI::network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Elementwise Add / Mul — compute shader（DX12/HLSL）
// ═══════════════════════════════════════════════════════════════════════════
// 与 elementwise_gl.h 的 ELEMENTWISE_ADD_GL / ELEMENTWISE_MUL_GL 语义一一对应。
//
// binding: [0]=inputA, [1]=inputB, [2]=output
// push_constants（cbuffer，16 字节对齐）:
//   [0]=element_count
//   实际 1 个字段，补 3 个 padding 到 4（4 的倍数）
//
// 【HLSL 约束】见 shader_registry.h 头部：RWStructuredBuffer register(uN)、
// cbuffer register(b0)、SV_DispatchThreadID、asfloat 位转换。

inline const char* ELEMENTWISE_ADD_DX = R"(
RWStructuredBuffer<float> data_a : register(u0);
RWStructuredBuffer<float> data_b : register(u1);
RWStructuredBuffer<float> data_out : register(u2);

cbuffer ElementwiseParams : register(b0) {
    int element_count;
    int padding0;
    int padding1;
    int padding2;
};

[numthreads(256, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    uint idx = tid.x;
    if (idx < uint(element_count)) {
        data_out[idx] = data_a[idx] + data_b[idx];
    }
}
)";

inline const char* ELEMENTWISE_MUL_DX = R"(
RWStructuredBuffer<float> data_a : register(u0);
RWStructuredBuffer<float> data_b : register(u1);
RWStructuredBuffer<float> data_out : register(u2);

cbuffer ElementwiseParams : register(b0) {
    int element_count;
    int padding0;
    int padding1;
    int padding2;
};

[numthreads(256, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    uint idx = tid.x;
    if (idx < uint(element_count)) {
        data_out[idx] = data_a[idx] * data_b[idx];
    }
}
)";

} // namespace AI::network::gpu::shaders
