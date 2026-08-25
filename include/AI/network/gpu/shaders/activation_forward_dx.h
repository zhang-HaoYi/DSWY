#pragma once

namespace AI::network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Activation Forward — ReLU / LeakyReLU / SiLU / Sigmoid compute shader（DX12/HLSL）
// ═══════════════════════════════════════════════════════════════════════════
// 与 activation_forward_gl.h 的 ACTIVATION_FORWARD_GL 语义一一对应。
//
// binding: [0]=input/output（原地操作）
// push_constants（cbuffer，16 字节对齐）:
//   [0]=element_count, [1]=act_type（与 CPU activate_type 枚举一致）
//   实际 2 个字段，补 2 个 padding 到 4 的倍数（dispatcher 侧传 4 个值）
//
// 【HLSL 约束】见 shader_registry.h 头部：RWStructuredBuffer register(uN)、
// cbuffer register(b0)、SV_DispatchThreadID、asfloat 位转换。

inline const char* ACTIVATION_FORWARD_DX = R"(
RWStructuredBuffer<float> data : register(u0);

cbuffer ActivationParams : register(b0) {
    int element_count;
    int act_type;
    int padding0;
    int padding1;
};

[numthreads(256, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    int idx = int(tid.x);
    if (idx >= element_count) return;

    float x = data[idx];

    if (act_type == 0) {
        // 官方普通 ReLU：正半轴直通，无 6 上界（与 CPU activate.h 一致）
        data[idx] = max(x, 0.0);
    } else if (act_type == 1) {
        // Sigmoid
        data[idx] = 1.0 / (1.0 + exp(-x));
    } else if (act_type == 2) {
        // Tanh
        data[idx] = tanh(x);
    } else if (act_type == 3) {
        // LeakyReLU (alpha=0.01)
        data[idx] = x > 0.0 ? x : 0.01 * x;
    } else if (act_type == 5) {
        // SiLU = x * sigmoid(x)
        float s = 1.0 / (1.0 + exp(-x));
        data[idx] = x * s;
    }
}
)";

} // namespace AI::network::gpu::shaders
