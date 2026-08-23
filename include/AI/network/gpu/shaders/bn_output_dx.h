#pragma once

namespace AI::network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// BN Output 重建 — bn_out = gamma * normalized + beta（DX12/HLSL）
// ═══════════════════════════════════════════════════════════════════════════
// 与 bn_output_gl.h 的 BN_OUTPUT_GL 语义一一对应。
// 重建 BN 输出（Activation 输入）：bn_out = gamma * normalized + beta
//
// binding: [0]=normalized(B,C,H,W), [1]=gamma(C), [2]=beta(C), [3]=output(B,C,H,W)
// push_constants（cbuffer，16 字节对齐）:
//   [0]=C, [1]=element_count, [2]=spatial_size(H*W)
//   实际 3 个字段，补 1 个 padding 到 4（4 的倍数）
// 布局说明：normalized 为 [B*C*H*W]，channel f = (idx / spatial) % C
//
// 【HLSL 约束】见 shader_registry.h 头部：RWStructuredBuffer register(uN)、
// cbuffer register(b0)、SV_DispatchThreadID、asfloat 位转换。

inline const char* BN_OUTPUT_DX = R"(
RWStructuredBuffer<float> data_norm : register(u0);
RWStructuredBuffer<float> gamma : register(u1);
RWStructuredBuffer<float> beta : register(u2);
RWStructuredBuffer<float> data_out : register(u3);

cbuffer BnOutputParams : register(b0) {
    int C;              // num_features
    int element_count;  // B*C*H*W
    int spatial_size;   // H*W
    int padding0;
};

[numthreads(256, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    uint idx = tid.x;
    if (idx >= uint(element_count)) return;

    int f = (int(idx) / spatial_size) % C;
    data_out[idx] = gamma[f] * data_norm[idx] + beta[f];
}
)";

} // namespace AI::network::gpu::shaders
