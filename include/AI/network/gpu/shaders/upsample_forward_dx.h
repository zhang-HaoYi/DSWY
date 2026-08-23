#pragma once

namespace AI::network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Upsample Forward — 最近邻插值 compute shader（DX12/HLSL）
// ═══════════════════════════════════════════════════════════════════════════
// 与 upsample_forward_gl.h 的 UPSAMPLE_FORWARD_GL 语义一一对应。
//
// binding: [0]=input(N,IC,IH,IW), [1]=output(N,IC,OH,OW)
// push_constants（cbuffer，16 字节对齐）:
//   [0]=IC, [1]=IH, [2]=IW, [3]=OH, [4]=OW, [5]=scale_factor, [6]=N(batch)
//   实际 7 个字段，补 1 个 padding 到 8（4 的倍数）
//
// 【HLSL 约束】见 shader_registry.h 头部：RWStructuredBuffer register(uN)、
// cbuffer register(b0)、SV_DispatchThreadID、asfloat 位转换。

inline const char* UPSAMPLE_FORWARD_DX = R"(
RWStructuredBuffer<float> X : register(u0);
RWStructuredBuffer<float> Y : register(u1);

cbuffer UpsampleParams : register(b0) {
    int IC;
    int IH;
    int IW;
    int OH;
    int OW;
    int S;  // scale_factor
    int N;  // batch size
    int padding0;
};

[numthreads(16, 16, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    int ox = int(tid.x);
    int oy = int(tid.y);
    int plane = int(tid.z);

    int b = plane / IC;
    int ic = plane % IC;
    if (ox >= OW || oy >= OH || b >= N) return;

    // 最近邻插值
    int ix = ox / S;
    int iy = oy / S;
    if (ix >= IW) ix = IW - 1;
    if (iy >= IH) iy = IH - 1;

    int in_offset = (b * IC + ic) * IH * IW;
    int out_offset = (b * IC + ic) * OH * OW;
    Y[out_offset + oy * OW + ox] = X[in_offset + iy * IW + ix];
}
)";

} // namespace AI::network::gpu::shaders
