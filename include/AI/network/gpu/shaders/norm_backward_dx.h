#pragma once

namespace AI::network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Norm Backward — BatchNorm / LayerNorm 梯度回传（DX12/HLSL）
// ═══════════════════════════════════════════════════════════════════════════
// 与 norm_backward_gl.h 的两个常量语义一一对应。
//
// binding（两个常量共用）：[0]=data_in, [1]=grad_out, [2]=gamma,
//   [3]=mean, [4]=variance, [5]=grad_in, [6]=grad_gamma, [7]=grad_beta
//
// 【LAYERNORM 竞态说明】GL 用 atomicAdd 累加 grad_gamma/grad_beta：
//   同一特征 f 会被 batch 中多个 sample 的线程并发累加 → 存在写竞争。
//   HLSL 不支持 float 原子加，改为 RWStructuredBuffer<float> 常规读写 +=，
//   结果未定义（丢失部分累加）→ 该算子 DX12 路径应回退 CPU。

inline const char* BATCHNORM_BACKWARD_DX = R"(
RWStructuredBuffer<float> data_in : register(u0);
RWStructuredBuffer<float> grad_out : register(u1);
RWStructuredBuffer<float> gamma : register(u2);
RWStructuredBuffer<float> mean : register(u3);
RWStructuredBuffer<float> variance : register(u4);
RWStructuredBuffer<float> grad_in : register(u5);
RWStructuredBuffer<float> grad_gamma : register(u6);
RWStructuredBuffer<float> grad_beta : register(u7);

cbuffer BatchNormBackwardParams : register(b0) {
    int num_features_tile;  // push_constant_1_0: 本块特征数（guard 用）
    int element_count;      // push_constant_1_1: B*C*H*W（全局）
    int epsilon;            // push_constant_1_2: float 的 uint32 位表示
    int spatial_size;       // push_constant_1_3: H*W
    int num_features_total; // push_constant_1_4: 全局 C（布局步长用）
    int feature_offset;     // push_constant_1_5: 特征起始偏移
    int padding0;
    int padding1;
};

[numthreads(256, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    uint idx = tid.x;
    if (idx >= uint(num_features_tile)) return;

    float eps = asfloat(epsilon);
    int C = num_features_total;        // 全局特征总数（布局步长）
    int f = feature_offset + int(idx); // 全局特征索引（分块偏移）
    int S = spatial_size;
    int batch_elem = element_count / num_features_total;  // B*S

    float m = mean[f];
    float v = variance[f];
    float g = gamma[f];

    // 【布局】与 BN forward（batch_stats_forward_gl.h）一致：NCHW，
    // 元素索引 iidx = (b*C + f)*S + s；i 遍历 (b,s) → b = i/S, s = i%S
    float dg = 0.0;
    float db = 0.0;
    for (int i = 0; i < batch_elem; i++) {
        int iidx = (i / S) * C * S + f * S + (i % S);
        float x_norm = (data_in[iidx] - m) / sqrt(v + eps);
        dg += grad_out[iidx] * x_norm;
        db += grad_out[iidx];
    }
    // 每线程写不同 f，无竞争
    grad_gamma[f] = dg;
    grad_beta[f] = db;

    float inv_std = 1.0 / sqrt(v + eps);

    float sum_grad = 0.0;
    float sum_grad_xhat = 0.0;
    for (int i = 0; i < batch_elem; i++) {
        int iidx = (i / S) * C * S + f * S + (i % S);
        sum_grad += grad_out[iidx];
        // 必须使用归一化的 x_hat，与 CPU norm_layer.cpp:131-165 一致
        float x_hat_i = (data_in[iidx] - m) * inv_std;
        sum_grad_xhat += grad_out[iidx] * x_hat_i;
    }

    // γ/σ clamp 与 CPU norm_layer.cpp:143-144 一致（防止 σ 极小时梯度被放大）
    float g_scale = g * inv_std;
    g_scale = clamp(g_scale, -10.0, 10.0);

    for (int i = 0; i < batch_elem; i++) {
        int iidx = (i / S) * C * S + f * S + (i % S);
        float x_hat = (data_in[iidx] - m) * inv_std;
        // din = γ/σ * (dout - mean(dout) - x̂ * mean(dout * x̂))
        // 与 CPU 公式完全一致：分母无额外 (v+epsilon)
        grad_in[iidx] = g_scale * (grad_out[iidx] - sum_grad / float(batch_elem) - x_hat * sum_grad_xhat / float(batch_elem));
    }
}
)";

inline const char* LAYERNORM_BACKWARD_DX = R"(
RWStructuredBuffer<float> data_in : register(u0);
RWStructuredBuffer<float> grad_out : register(u1);
RWStructuredBuffer<float> gamma : register(u2);
RWStructuredBuffer<float> mean : register(u3);
RWStructuredBuffer<float> variance : register(u4);
RWStructuredBuffer<float> grad_in : register(u5);
RWStructuredBuffer<float> grad_gamma : register(u6);
RWStructuredBuffer<float> grad_beta : register(u7);

cbuffer LayerNormBackwardParams : register(b0) {
    int num_features;   // push_constant_1_0: num_features
    int element_count;  // push_constant_1_1: element_count
    int epsilon;        // push_constant_1_2: float 的 uint32 位表示
    int padding0;
};

[numthreads(256, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    uint idx = tid.x;
    if (idx >= uint(element_count)) return;

    float eps = asfloat(epsilon);
    int sample_idx = int(idx) / num_features;
    int f = int(idx) % num_features;
    int base = sample_idx * num_features;

    float m = mean[sample_idx];
    float v = variance[sample_idx];
    float g = gamma[f];
    float inv_std = 1.0 / sqrt(v + eps);

    float x_hat = (data_in[idx] - m) * inv_std;

    // 【竞态告警】GL 原子加 grad_gamma/grad_beta：同一 f 被 batch 内多个
    // sample 的线程并发累加 → 存在写竞争。HLSL 无 float 原子加，改常规读写 +=，
    // 会丢失部分累加 → DX12 路径该算子应回退 CPU。
    grad_gamma[f] += grad_out[idx] * x_hat;
    grad_beta[f] += grad_out[idx];

    float sum_grad = 0.0;
    float sum_grad_xhat = 0.0;
    for (int i = 0; i < num_features; i++) {
        int iidx = base + i;
        sum_grad += grad_out[iidx];
        sum_grad_xhat += grad_out[iidx] * (data_in[iidx] - m) * inv_std;
    }

    grad_in[idx] = g * inv_std * (grad_out[idx] - sum_grad / float(num_features) - x_hat * sum_grad_xhat / float(num_features));
}
)";

} // namespace AI::network::gpu::shaders
