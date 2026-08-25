#pragma once

namespace AI::network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// GPU 层间梯度裁剪着色器（CLIP GPU）
// ═══════════════════════════════════════════════════════════════════════════
//
// 语义：与 CPU 路径 clip_gradient_inplace / conv_layer.cpp:894-906 一致，
//       max_abs(data) > max_norm 时整体缩放，防止层间梯度指数爆炸。
// 两遍实现（GPU 链零传输，不下载梯度本体）：
//   1. CLIP_GPU_REDUCE_GL：求整 buffer 的 max_abs —— 每工作组 shared memory
//      归约局部 max，写 partial[workgroup_id]（CPU 回读 workgroup 数个 float，
//      属小标量回读，参考 BN running stats 回读先例）
//   2. CLIP_GPU_SCALE_GL：就地缩放 data[i] *= scale（仅当 max_abs > max_norm）
//
// 【约束】uniform 必须命名为 push_constant_1_N，且全部为 int 类型
// float 值（如 scale）通过 intBitsToFloat() 从 uint32 位转换

inline const char* CLIP_GPU_REDUCE_GL = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Data { float data[]; };
layout(std430, binding = 1) buffer Partial { float partial[]; };

uniform int push_constant_1_0; // element_count

shared float sdata[256];

void main() {
    uint gid = gl_GlobalInvocationID.x;
    uint lid = gl_LocalInvocationID.x;
    float v = 0.0;
    if (gid < uint(push_constant_1_0)) {
        v = data[gid];
        // NaN/inf 防御：替换为 0，防止污染 max 归约
        if (isnan(v) || isinf(v)) v = 0.0;
        v = abs(v);
    }
    sdata[lid] = v;
    barrier();
    for (uint s = 128u; s > 0u; s >>= 1u) {
        if (lid < s) {
            sdata[lid] = max(sdata[lid], sdata[lid + s]);
        }
        barrier();
    }
    if (lid == 0u) {
        partial[gl_WorkGroupID.x] = sdata[0];
    }
}
)";

inline const char* CLIP_GPU_SCALE_GL = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Data { float data[]; };

uniform int push_constant_1_0; // element_count
uniform int push_constant_1_1; // scale (float 的 uint32 位)

void main() {
    uint gid = gl_GlobalInvocationID.x;
    if (gid < uint(push_constant_1_0)) {
        float v = data[gid];
        // NaN/inf 防御：替换为 0，防止 NaN 传播
        if (isnan(v) || isinf(v)) v = 0.0;
        data[gid] = v * intBitsToFloat(push_constant_1_1);
    }
}
)";

} // namespace AI::network::gpu::shaders
