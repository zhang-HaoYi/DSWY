// sort_shaders.h - 排序相关计算着色器
// 提供NMS预处理所需的排序GPU加速实现
//
// 支持：
// - 按置信度降序排序（NMS前置操作）
// - 批量排序

#pragma once

#include <string>

namespace AI {
namespace network {
namespace compatible {
namespace gpu {
namespace shaders {

// ========== Bitonic Sort Helper (GLSL 430) ==========
// 双调排序的比较交换操作
inline const char* bitonic_compare_swap_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Scores { float scores[]; };
layout(std430, binding = 1) buffer Indices { int indices[]; };

uniform int stage;
uniform int sub_stage;
uniform int direction;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    uint pair_distance = 1u << sub_stage;
    uint block_size = 1u << (stage + 1);
    
    uint block_idx = idx / block_size;
    uint pair_idx = idx % block_size;
    
    uint left = block_idx * block_size + pair_idx;
    uint right = left + pair_distance;
    
    if (right >= arrayLength(scores)) return;
    
    float left_score = scores[indices[left]];
    float right_score = scores[indices[right]];
    
    bool should_swap;
    if (direction == 0) {
        should_swap = (left_score < right_score);  // 降序
    } else {
        should_swap = (left_score > right_score);  // 升序
    }
    
    if (should_swap) {
        int temp_idx = indices[left];
        indices[left] = indices[right];
        indices[right] = temp_idx;
    }
}
)";

// ========== Bitonic Sort (HLSL) ==========
inline const char* bitonic_compare_swap_hlsl = R"(
RWByteAddressBuffer scores : register(u0);
RWByteAddressBuffer indices : register(u1);

cbuffer SortParams : register(b0) {
    int stage;
    int sub_stage;
    int direction;
    int padding0;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    uint pair_distance = 1u << sub_stage;
    uint block_size = 1u << (stage + 1);
    
    uint block_idx = idx / block_size;
    uint pair_idx = idx % block_size;
    
    uint left = block_idx * block_size + pair_idx;
    uint right = left + pair_distance;
    
    uint num_elements;
    uint stride;
    indices.GetDimensions(num_elements, stride);
    
    if (right >= num_elements) return;
    
    float left_score = asfloat(scores.Load(indices.Load(left * 4) * 4));
    float right_score = asfloat(scores.Load(indices.Load(right * 4) * 4));
    
    bool should_swap;
    if (direction == 0) {
        should_swap = (left_score < right_score);
    } else {
        should_swap = (left_score > right_score);
    }
    
    if (should_swap) {
        int temp_idx = indices.Load(left * 4);
        indices.Store(left * 4, indices.Load(right * 4));
        indices.Store(right * 4, asuint(temp_idx));
    }
}
)";

// ========== Simple Selection Sort (GLSL 430) ==========
// 简单选择排序，适用于小规模数据（<1024个检测框）
inline const char* selection_sort_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Scores { float scores[]; };
layout(std430, binding = 1) buffer Indices { int indices[]; };

uniform int num_elements;

shared float shared_scores[256];
shared int shared_indices[256];

void main() {
    int tid = int(gl_LocalInvocationID.x);
    int gid = int(gl_GlobalInvocationID.x);
    
    if (gid >= num_elements) return;
    
    // 加载到共享内存
    shared_scores[tid] = scores[gid];
    shared_indices[tid] = gid;
    barrier();
    
    // 简单冒泡排序（每个线程处理一部分）
    for (int i = tid; i < num_elements - 1; i += 256) {
        for (int j = i + 1; j < num_elements && j < i + 32; j++) {
            if (shared_scores[i] < shared_scores[j]) {
                float temp_score = shared_scores[i];
                shared_scores[i] = shared_scores[j];
                shared_scores[j] = temp_score;
                
                int temp_idx = shared_indices[i];
                shared_indices[i] = shared_indices[j];
                shared_indices[j] = temp_idx;
            }
        }
    }
    barrier();
    
    // 写回
    scores[gid] = shared_scores[tid];
    indices[gid] = shared_indices[tid];
}
)";

// ========== Simple Selection Sort (HLSL) ==========
inline const char* selection_sort_shader_hlsl = R"(
RWByteAddressBuffer scores : register(u0);
RWByteAddressBuffer indices : register(u1);

cbuffer SortParams : register(b0) {
    int num_elements;
    int padding0;
    int padding1;
    int padding2;
};

groupshared float shared_scores[256];
groupshared int shared_indices[256];

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID, uint3 GTid : SV_GroupThreadID) {
    int tid = int(GTid.x);
    int gid = int(DTid.x);
    
    if (gid >= num_elements) return;
    
    shared_scores[tid] = asfloat(scores.Load(gid * 4));
    shared_indices[tid] = gid;
    GroupMemoryBarrierWithGroupSync();
    
    for (int i = tid; i < num_elements - 1; i += 256) {
        for (int j = i + 1; j < num_elements && j < i + 32; j++) {
            if (shared_scores[i] < shared_scores[j]) {
                float temp_score = shared_scores[i];
                shared_scores[i] = shared_scores[j];
                shared_scores[j] = temp_score;
                
                int temp_idx = shared_indices[i];
                shared_indices[i] = shared_indices[j];
                shared_indices[j] = temp_idx;
            }
        }
    }
    GroupMemoryBarrierWithGroupSync();
    
    scores.Store(gid * 4, asuint(shared_scores[tid]));
    indices.Store(gid * 4, asuint(shared_indices[tid]));
}
)";

} // namespace shaders
} // namespace gpu
} // namespace compatible
} // namespace network
} // namespace AI
