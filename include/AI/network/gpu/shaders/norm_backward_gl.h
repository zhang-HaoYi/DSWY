#pragma once

namespace AI::network::gpu::shaders {

// 【约束】uniform 必须命名为 push_constant_1_N，且全部为 int 类型
// 详见 shader_registry.h 头部注释
// float 值（如 epsilon）通过 intBitsToFloat() 从 uint32 位转换

inline const char* BATCHNORM_BACKWARD_GL = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer GradOutput { float grad_out[]; };
layout(std430, binding = 2) buffer Gamma { float gamma[]; };
layout(std430, binding = 3) buffer Mean { float mean[]; };
layout(std430, binding = 4) buffer Variance { float variance[]; };
layout(std430, binding = 5) buffer GradInput { float grad_in[]; };
layout(std430, binding = 6) buffer GradGamma { float grad_gamma[]; };
layout(std430, binding = 7) buffer GradBeta { float grad_beta[]; };

uniform int push_constant_1_0; // num_features
uniform int push_constant_1_1; // element_count
uniform int push_constant_1_2; // epsilon (float 的 uint32 位表示)

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx >= uint(push_constant_1_0)) return;

    float epsilon = intBitsToFloat(push_constant_1_2);
    int f = int(idx);
    int batch_elem = push_constant_1_1 / push_constant_1_0;

    float m = mean[f];
    float v = variance[f];
    float g = gamma[f];

    float dg = 0.0;
    float db = 0.0;
    for (int i = 0; i < batch_elem; i++) {
        int iidx = i * push_constant_1_0 + f;
        float x_norm = (data_in[iidx] - m) / sqrt(v + epsilon);
        dg += grad_out[iidx] * x_norm;
        db += grad_out[iidx];
    }
    grad_gamma[f] = dg;
    grad_beta[f] = db;

    float inv_std = 1.0 / sqrt(v + epsilon);

    float sum_grad = 0.0;
    float sum_grad_xhat = 0.0;
    for (int i = 0; i < batch_elem; i++) {
        int iidx = i * push_constant_1_0 + f;
        sum_grad += grad_out[iidx];
        // 必须使用归一化的 x_hat，与 CPU norm_layer.cpp:131-165 一致
        float x_hat_i = (data_in[iidx] - m) * inv_std;
        sum_grad_xhat += grad_out[iidx] * x_hat_i;
    }

    for (int i = 0; i < batch_elem; i++) {
        int iidx = i * push_constant_1_0 + f;
        float x_hat = (data_in[iidx] - m) * inv_std;
        // din = γ/σ * (dout - mean(dout) - x̂ * mean(dout * x̂))
        // 与 CPU 公式完全一致：分母无额外 (v+epsilon)
        grad_in[iidx] = g * inv_std * (grad_out[iidx] - sum_grad / float(batch_elem) - x_hat * sum_grad_xhat / float(batch_elem));
    }
}
)";

inline const char* LAYERNORM_BACKWARD_GL = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer GradOutput { float grad_out[]; };
layout(std430, binding = 2) buffer Gamma { float gamma[]; };
layout(std430, binding = 3) buffer Mean { float mean[]; };
layout(std430, binding = 4) buffer Variance { float variance[]; };
layout(std430, binding = 5) buffer GradInput { float grad_in[]; };
layout(std430, binding = 6) buffer GradGamma { float grad_gamma[]; };
layout(std430, binding = 7) buffer GradBeta { float grad_beta[]; };

uniform int push_constant_1_0; // num_features
uniform int push_constant_1_1; // element_count
uniform int push_constant_1_2; // epsilon (float 的 uint32 位表示)

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx >= uint(push_constant_1_1)) return;

    float epsilon = intBitsToFloat(push_constant_1_2);
    int sample_idx = int(idx) / push_constant_1_0;
    int f = int(idx) % push_constant_1_0;
    int base = sample_idx * push_constant_1_0;

    float m = mean[sample_idx];
    float v = variance[sample_idx];
    float g = gamma[f];
    float inv_std = 1.0 / sqrt(v + epsilon);

    float x_hat = (data_in[idx] - m) * inv_std;

    atomicAdd(grad_gamma[f], grad_out[idx] * x_hat);
    atomicAdd(grad_beta[f], grad_out[idx]);

    float sum_grad = 0.0;
    float sum_grad_xhat = 0.0;
    for (int i = 0; i < push_constant_1_0; i++) {
        int iidx = base + i;
        sum_grad += grad_out[iidx];
        sum_grad_xhat += grad_out[iidx] * (data_in[iidx] - m) * inv_std;
    }

    grad_in[idx] = g * inv_std * (grad_out[idx] - sum_grad / float(push_constant_1_0) - x_hat * sum_grad_xhat / float(push_constant_1_0));
}
)";

} // namespace AI::network::gpu::shaders
