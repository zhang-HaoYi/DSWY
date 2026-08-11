#pragma once

namespace AI::network::gpu::shaders {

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

uniform int num_features;
uniform int element_count;
uniform float epsilon;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx >= uint(num_features)) return;

    int f = int(idx);
    int batch_elem = element_count / num_features;

    float m = mean[f];
    float v = variance[f];
    float g = gamma[f];

    float dg = 0.0;
    float db = 0.0;
    for (int i = 0; i < batch_elem; i++) {
        int iidx = i * num_features + f;
        float x_norm = (data_in[iidx] - m) / sqrt(v + epsilon);
        dg += grad_out[iidx] * x_norm;
        db += grad_out[iidx];
    }
    grad_gamma[f] = dg;
    grad_beta[f] = db;

    float sum_grad = 0.0;
    float sum_grad_xhat = 0.0;
    for (int i = 0; i < batch_elem; i++) {
        int iidx = i * num_features + f;
        sum_grad += grad_out[iidx];
        sum_grad_xhat += grad_out[iidx] * (data_in[iidx] - m);
    }

    float inv_std = 1.0 / sqrt(v + epsilon);
    for (int i = 0; i < batch_elem; i++) {
        int iidx = i * num_features + f;
        float x_hat = (data_in[iidx] - m) * inv_std;
        grad_in[iidx] = g * inv_std * (grad_out[iidx] - sum_grad / float(batch_elem) - x_hat * sum_grad_xhat / (float(batch_elem) * (v + epsilon)));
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

uniform int num_features;
uniform int element_count;
uniform float epsilon;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx >= element_count) return;

    int sample_idx = int(idx) / num_features;
    int f = int(idx) % num_features;
    int base = sample_idx * num_features;

    float m = mean[sample_idx];
    float v = variance[sample_idx];
    float g = gamma[f];
    float inv_std = 1.0 / sqrt(v + epsilon);

    float x_hat = (data_in[idx] - m) * inv_std;

    atomicAdd(grad_gamma[f], grad_out[idx] * x_hat);
    atomicAdd(grad_beta[f], grad_out[idx]);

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
