#pragma once

namespace AI::network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Concat Forward — 通道维度拼接 compute shader（DX12/HLSL，支持 batch）
// ═══════════════════════════════════════════════════════════════════════════
// 与 concat_forward_gl.h 的 CONCAT_FORWARD_GL 语义一一对应。
// 将 2 个 [N, C_i, H, W] 的输入沿通道维度拼接为 [N, sum(C_i), H, W]
//
// binding: [0]=input0, [1]=input1, [2]=output
// push_constants（cbuffer，16 字节对齐）:
//   [0]=total_elements, [1]=H, [2]=W, [3]=C0, [4]=C1, [5]=N(batch)
//   实际 6 个字段，补 2 个 padding 到 8（4 的倍数）
//
// 【HLSL 约束】见 shader_registry.h 头部：RWStructuredBuffer register(uN)、
// cbuffer register(b0)、SV_DispatchThreadID、asfloat 位转换。

inline const char* CONCAT_FORWARD_DX = R"(
RWStructuredBuffer<float> I0 : register(u0);
RWStructuredBuffer<float> I1 : register(u1);
RWStructuredBuffer<float> Y  : register(u2);

cbuffer ConcatParams : register(b0) {
    int total_elements;
    int H;
    int W;
    int C0;  // input0 channels
    int C1;  // input1 channels
    int N;   // batch size
    int padding0;
    int padding1;
};

[numthreads(256, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    int idx = int(tid.x);
    if (idx >= total_elements) return;

    int C  = C0 + C1;
    int HW = H * W;

    // idx → [b, c, h, w]
    int hw = idx % HW;
    int c  = (idx / HW) % C;
    int b  = idx / (C * HW);

    if (b >= N) return;

    int h = hw / W;
    int w = hw % W;

    if (c < C0) {
        Y[(b * C + c) * HW + h * W + w] = I0[(b * C0 + c) * HW + h * W + w];
    } else {
        int c1 = c - C0;
        Y[(b * C + c) * HW + h * W + w] = I1[(b * C1 + c1) * HW + h * W + w];
    }
}
)";

} // namespace AI::network::gpu::shaders
