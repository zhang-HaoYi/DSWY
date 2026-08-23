#pragma once

namespace AI::network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Batch Normalization Statistics Forward — GPU计算 mean/variance/std_dev/normalized（DX12/HLSL）
// ═══════════════════════════════════════════════════════════════════════════
// 与 batch_stats_forward_gl.h 的 BATCH_STATS_FORWARD_GL 语义一一对应。
//
// binding: [0]=input(B,C,H,W), [1]=mean(C), [2]=var(C), [3]=std_dev(C), [4]=normalized(B,C,H,W)
// push_constants（cbuffer，16 字节对齐）:
//   [0]=C, [1]=element_count, [2]=spatial_size(H*W), [3]=batch_size, [4]=epsilon_bits
//   实际 5 个字段，补 3 个 padding 到 8（4 的倍数）
// 每个线程处理一个feature channel，计算该channel的batch statistics
//
// 【HLSL 约束】见 shader_registry.h 头部：RWStructuredBuffer register(uN)、
// cbuffer register(b0)、SV_DispatchThreadID、asfloat 位转换。

inline const char* BATCH_STATS_FORWARD_DX = R"(
RWStructuredBuffer<float> X : register(u0);
RWStructuredBuffer<float> mean_out : register(u1);
RWStructuredBuffer<float> var_out : register(u2);
RWStructuredBuffer<float> std_dev_out : register(u3);
RWStructuredBuffer<float> normalized_out : register(u4);

cbuffer BatchStatsParams : register(b0) {
    int C;              // num_features
    int element_count;  // B*C*H*W
    int spatial_size;   // H*W
    int batch_size;
    int epsilon_bits;   // epsilon (float的uint32位表示)
    int padding0;
    int padding1;
    int padding2;
};

[numthreads(256, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    uint f = tid.x;
    if (f >= uint(C)) return;

    int S = spatial_size;
    int N = batch_size;
    int count = N * S;
    float eps = asfloat(epsilon_bits);

    // 1. 计算 mean
    float sum = 0.0;
    for (int b = 0; b < N; b++) {
        for (int s = 0; s < S; s++) {
            int idx = b * C * S + int(f) * S + s;
            sum += X[idx];
        }
    }
    float m = sum / float(count);
    mean_out[f] = m;

    // 2. 计算 variance 和 std_dev
    float sum_sq = 0.0;
    for (int b = 0; b < N; b++) {
        for (int s = 0; s < S; s++) {
            int idx = b * C * S + int(f) * S + s;
            float diff = X[idx] - m;
            sum_sq += diff * diff;
        }
    }
    float v = sum_sq / float(count);
    var_out[f] = v;
    std_dev_out[f] = sqrt(v + eps);

    // 3. 计算 normalized
    float inv_std = 1.0 / std_dev_out[f];
    for (int b = 0; b < N; b++) {
        for (int s = 0; s < S; s++) {
            int idx = b * C * S + int(f) * S + s;
            normalized_out[idx] = (X[idx] - m) * inv_std;
        }
    }
}
)";

} // namespace AI::network::gpu::shaders
