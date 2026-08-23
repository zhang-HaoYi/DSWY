#pragma once

namespace AI::network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// MaxPool Forward — compute shader（DX12/HLSL）
// ═══════════════════════════════════════════════════════════════════════════
// 与 pool_forward_gl.h 的 MAXPOOL_FORWARD_GL 语义一一对应。
//
// Padding 语义由 push constant 参数化：
//   pad=0        → valid 语义（窗口 = [oy*S, oy*S + K)，与原实现一致）
//   pad=K/2      → same 语义，与 CPU max_pool_same（sppf_layer.h）对齐：
//                  窗口 = [oy*S - pad, oy*S - pad + K)，越界 clamp 到边界重复取边值
//                  （CPU: ih = clamp(h + kh - pad, 0, H-1)）
//
// binding: [0]=input(N,IC,IH,IW), [1]=output(N,IC,OH,OW)
// push_constants（cbuffer，16 字节对齐）:
//   [0]=IC, [1]=IH, [2]=IW, [3]=OH, [4]=OW, [5]=K, [6]=S, [7]=N(batch), [8]=PAD
//   实际 9 个字段，补 3 个 padding 到 12（4 的倍数）
//
// 【HLSL 约束】见 shader_registry.h 头部：RWStructuredBuffer register(uN)、
// cbuffer register(b0)、SV_DispatchThreadID、asfloat 位转换。

inline const char* MAXPOOL_FORWARD_DX = R"(
RWStructuredBuffer<float> X : register(u0);
RWStructuredBuffer<float> Y : register(u1);

cbuffer MaxPoolParams : register(b0) {
    int IC;
    int IH;
    int IW;
    int OH;
    int OW;
    int K;    // pool kernel
    int S;    // pool stride
    int N;    // batch size
    int PAD;
    int padding0;
    int padding1;
    int padding2;
};

[numthreads(16, 16, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    int ox = int(tid.x);
    int oy = int(tid.y);
    int plane = int(tid.z);

    int b = plane / IC;
    int ic = plane % IC;
    if (ox >= OW || oy >= OH || b >= N) return;

    int in_offset = (b * IC + ic) * IH * IW;
    int out_offset = (b * IC + ic) * OH * OW;

    float max_val = -1e30;
    for (int ky = 0; ky < K; ky++) {
        for (int kx = 0; kx < K; kx++) {
            // 窗口平移 -pad，越界 clamp（pad=0 时窗口界内即原 valid 语义）
            int iy = clamp(oy * S + ky - PAD, 0, IH - 1);
            int ix = clamp(ox * S + kx - PAD, 0, IW - 1);
            float v = X[in_offset + iy * IW + ix];
            max_val = max(max_val, v);
        }
    }
    Y[out_offset + oy * OW + ox] = max_val;
}
)";

} // namespace AI::network::gpu::shaders
