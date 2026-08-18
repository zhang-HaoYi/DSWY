#pragma once

namespace AI::network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Batch Normalization Statistics Forward — GPU计算 mean/variance/std_dev/normalized
// ═══════════════════════════════════════════════════════════════════════════
//
// binding: [0]=input(B,C,H,W), [1]=mean(C), [2]=var(C), [3]=std_dev(C), [4]=normalized(B,C,H,W)
// push_constants: [0]=C, [1]=element_count, [2]=spatial_size(H*W), [3]=batch_size, [4]=epsilon_bits
//
// 每个线程处理一个feature channel，计算该channel的batch statistics
// 【约束】uniform必须命名为push_constant_1_N，全部为int类型

inline const char* BATCH_STATS_FORWARD_GL = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float X[]; };
layout(std430, binding = 1) buffer Mean { float mean_out[]; };
layout(std430, binding = 2) buffer Var { float var_out[]; };
layout(std430, binding = 3) buffer StdDev { float std_dev_out[]; };
layout(std430, binding = 4) buffer Normalized { float normalized_out[]; };

uniform int push_constant_1_0; // C (num_features)
uniform int push_constant_1_1; // element_count (B*C*H*W)
uniform int push_constant_1_2; // spatial_size (H*W)
uniform int push_constant_1_3; // batch_size
uniform int push_constant_1_4; // epsilon (float的uint32位表示)

void main() {
    uint f = gl_GlobalInvocationID.x;
    if (f >= uint(push_constant_1_0)) return;
    
    int C = push_constant_1_0;
    int S = push_constant_1_2;  // spatial_size
    int N = push_constant_1_3;  // batch_size
    int count = N * S;
    float eps = intBitsToFloat(push_constant_1_4);
    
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
