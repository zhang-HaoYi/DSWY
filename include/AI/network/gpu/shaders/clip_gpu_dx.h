#pragma once

namespace AI::network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// GPU 层间梯度裁剪着色器（CLIP GPU）（DX12/HLSL）
// ═══════════════════════════════════════════════════════════════════════════
// 与 clip_gpu_gl.h 的两个常量语义一一对应。
//
// 两遍实现（GPU 链零传输，不下载梯度本体）：
//   1. CLIP_GPU_REDUCE_DX：求整 buffer 的 max_abs —— 每工作组 shared memory
//      归约局部 max，写 partial[workgroup_id]（CPU 回读 workgroup 数个 float）
//   2. CLIP_GPU_SCALE_DX：就地缩放 data[i] *= scale（仅当 max_abs > max_norm）
//
// float 值（如 scale）通过 asfloat() 从 uint32 位转换；abs/max 直接用于 float。

// ═══════════════════════════════════════════════════════════════════════════
// Reduce — 求整 buffer 的 max_abs
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=data, [1]=partial（每个 workgroup 一个结果）
// push_constants（1 个 int + 3 padding）：
//   [0]=element_count

inline const char* CLIP_GPU_REDUCE_DX = R"(
RWStructuredBuffer<float> data : register(u0);
RWStructuredBuffer<float> partial : register(u1);

cbuffer ClipGpuReduceParams : register(b0) {
    int element_count;  // push_constant_1_0: element_count
    int padding0;
    int padding1;
    int padding2;
};

groupshared float sdata[256];

[numthreads(256, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID, uint3 gtid : SV_GroupThreadID, uint3 gid : SV_GroupID) {
    uint gid_ = tid.x;
    uint lid = gtid.x;
    float v = 0.0;
    if (gid_ < uint(element_count)) {
        v = data[gid_];
        // NaN/inf 防御：替换为 0，防止污染 max 归约
        if (isnan(v) || isinf(v)) v = 0.0;
        v = abs(v);
    }
    sdata[lid] = v;
    GroupMemoryBarrierWithGroupSync();
    for (uint s = 128u; s > 0u; s >>= 1u) {
        if (lid < s) {
            sdata[lid] = max(sdata[lid], sdata[lid + s]);
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (lid == 0u) {
        partial[gid.x] = sdata[0];
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Scale — 就地缩放 data[i] *= scale
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=data
// push_constants（2 个 int + 2 padding）：
//   [0]=element_count, [1]=scale (float 的 uint32 位)

inline const char* CLIP_GPU_SCALE_DX = R"(
RWStructuredBuffer<float> data : register(u0);

cbuffer ClipGpuScaleParams : register(b0) {
    int element_count;  // push_constant_1_0: element_count
    int scale;          // push_constant_1_1: scale (float 的 uint32 位)
    int padding0;
    int padding1;
};

[numthreads(256, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    uint gid = tid.x;
    if (gid < uint(element_count)) {
        float v = data[gid];
        // NaN/inf 防御：替换为 0，防止 NaN 传播
        if (isnan(v) || isinf(v)) v = 0.0;
        data[gid] = v * asfloat(scale);
    }
}
)";

} // namespace AI::network::gpu::shaders
