// batch_norm_shader.h - 批归一化算子 GPU 计算着色器（GLSL）
//
// 职责：
// - batch_stats_forward: 训练态计算 mean/var/std_dev/normalized
// - bn_output: 重建输出 = gamma * normalized + beta
// - batchnorm_backward: 计算 grad_input/grad_gamma/grad_beta
//
// 参考旧框架 batch_stats_forward_gl.h / bn_output_gl.h / norm_backward_gl.h
// 【约束】uniform必须命名为push_constant_1_N，全部为int类型

#pragma once

#include <string>

namespace AI::neural_network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// BatchNorm Stats Forward: 计算 mean/var/std_dev/normalized
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=input(B,C,H,W), [1]=mean(C), [2]=var(C), [3]=std_dev(C), [4]=normalized(B,C,H,W)
// push_constants: [0]=C, [1]=element_count, [2]=spatial_size(H*W), [3]=batch_size, [4]=epsilon_bits
inline const char* k_bn_stats_forward_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input      { float X[]; };
layout(std430, binding = 1) buffer Mean        { float mean_out[]; };
layout(std430, binding = 2) buffer Var         { float var_out[]; };
layout(std430, binding = 3) buffer StdDev      { float std_dev_out[]; };
layout(std430, binding = 4) buffer Normalized  { float normalized_out[]; };

uniform int push_constant_1_0;  // C (num_features)
uniform int push_constant_1_1;  // element_count (B*C*H*W)
uniform int push_constant_1_2;  // spatial_size (H*W)
uniform int push_constant_1_3;  // batch_size
uniform int push_constant_1_4;  // epsilon (float的uint32位表示)

void main() {
    uint f = gl_GlobalInvocationID.x;
    int C = push_constant_1_0;
    if (int(f) >= C) return;

    int S = push_constant_1_2;
    int N = push_constant_1_3;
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

// ═══════════════════════════════════════════════════════════════════════════
// BN Output: 重建输出 = gamma * normalized + beta
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=normalized(B,C,H,W), [1]=gamma(C), [2]=beta(C), [3]=output(B,C,H,W)
// push_constants: [0]=C, [1]=element_count, [2]=spatial_size(H*W)
inline const char* k_bn_output_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Normalized { float data_norm[]; };
layout(std430, binding = 1) buffer Gamma      { float gamma[]; };
layout(std430, binding = 2) buffer Beta       { float beta[]; };
layout(std430, binding = 3) buffer Output     { float data_out[]; };

uniform int push_constant_1_0;  // C (num_features)
uniform int push_constant_1_1;  // element_count (B*C*H*W)
uniform int push_constant_1_2;  // spatial_size (H*W)

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (int(idx) >= push_constant_1_1) return;

    int f = (int(idx) / push_constant_1_2) % push_constant_1_0;
    data_out[idx] = gamma[f] * data_norm[idx] + beta[f];
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// BatchNorm Backward: grad_input / grad_gamma / grad_beta
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=input, [1]=grad_out, [2]=gamma, [3]=mean, [4]=var,
//          [5]=grad_in, [6]=grad_gamma, [7]=grad_beta
// push_constants: [0]=C, [1]=element_count, [2]=epsilon_bits, [3]=spatial_size
inline const char* k_bn_backward_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input     { float X[]; };
layout(std430, binding = 1) buffer GradOut   { float dY[]; };
layout(std430, binding = 2) buffer Gamma     { float gamma[]; };
layout(std430, binding = 3) buffer Mean      { float mean[]; };
layout(std430, binding = 4) buffer Var       { float variance[]; };
layout(std430, binding = 5) buffer GradIn    { float dX[]; };
layout(std430, binding = 6) buffer GradGamma { float dgamma[]; };
layout(std430, binding = 7) buffer GradBeta  { float dbeta[]; };

uniform int push_constant_1_0;  // C
uniform int push_constant_1_1;  // element_count
uniform int push_constant_1_2;  // epsilon_bits
uniform int push_constant_1_3;  // spatial_size (H*W)

void main() {
    uint f = gl_GlobalInvocationID.x;
    int C = push_constant_1_0;
    if (int(f) >= C) return;

    int S = push_constant_1_3;
    int EC = push_constant_1_1;
    int N = EC / (C * S);
    float eps = intBitsToFloat(push_constant_1_2);

    // binding[0] X 为前向缓存的归一化 x_hat；mean/var 仅用于 inv_std（=1/sqrt(var+eps)）
    float v = variance[f];
    float g = gamma[f];
    float inv_std = 1.0 / sqrt(v + eps);

    // grad_gamma = sum_over_spatial_and_batch(dY * x_hat)
    // grad_beta  = sum_over_spatial_and_batch(dY)
    // 索引按 [B,C,H,W] batch-major：通道 f 数据 = b*C*S + f*S + s
    float dg = 0.0;
    float db = 0.0;
    for (int b = 0; b < N; b++) {
        for (int s = 0; s < S; s++) {
            int idx = b * C * S + int(f) * S + s;
            dg += dY[idx] * X[idx];
            db += dY[idx];
        }
    }
    dgamma[f] = dg;
    dbeta[f] = db;

    // grad_input: dX = (1/(N*S)) * g * inv_std * (N*dY - sum(dY) - x_hat * sum(dY*x_hat))
    float sum_dy = 0.0;
    float sum_dy_xhat = 0.0;
    for (int b = 0; b < N; b++) {
        for (int s = 0; s < S; s++) {
            int idx = b * C * S + int(f) * S + s;
            float x_hat = X[idx];
            sum_dy += dY[idx];
            sum_dy_xhat += dY[idx] * x_hat;
        }
    }
    float scale = g * inv_std / float(N * S);
    for (int b = 0; b < N; b++) {
        for (int s = 0; s < S; s++) {
            int idx = b * C * S + int(f) * S + s;
            float x_hat = X[idx];
            dX[idx] = scale * (float(N * S) * dY[idx] - sum_dy - x_hat * sum_dy_xhat);
        }
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// BatchNorm Inference Forward: 使用 running_mean/running_var 单 pass 归一化
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=input(B,C,H,W), [1]=gamma(C), [2]=beta(C),
//          [3]=running_mean(C), [4]=running_var(C), [5]=output(B,C,H,W)
// push_constants: [0]=C, [1]=element_count, [2]=spatial_size(H*W), [3]=epsilon_bits
inline const char* k_bn_inference_forward_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input       { float X[]; };
layout(std430, binding = 1) buffer Gamma        { float gamma[]; };
layout(std430, binding = 2) buffer Beta         { float beta[]; };
layout(std430, binding = 3) buffer RunningMean  { float running_mean[]; };
layout(std430, binding = 4) buffer RunningVar   { float running_var[]; };
layout(std430, binding = 5) buffer Output       { float Y[]; };

uniform int push_constant_1_0;  // C (num_features / channels)
uniform int push_constant_1_1;  // element_count (B*C*H*W)
uniform int push_constant_1_2;  // spatial_size (H*W)
uniform int push_constant_1_3;  // epsilon (float的uint32位表示)

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (int(idx) >= push_constant_1_1) return;

    int C = push_constant_1_0;
    int S = push_constant_1_2;
    float eps = intBitsToFloat(push_constant_1_3);

    // 从线性偏移计算通道索引：idx = b*C*S + c*S + s  =>  c = (idx / S) % C
    int c = (int(idx) / S) % C;

    float norm = (X[idx] - running_mean[c]) / sqrt(running_var[c] + eps);
    Y[idx] = gamma[c] * norm + beta[c];
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// BatchNorm Stats Forward HLSL（DX12 原生）
// binding: u0=input(B,C,H,W), u1=mean(C), u2=var(C), u3=std_dev(C), u4=normalized(B,C,H,W)
// push_constants: [0]=C,[1]=element_count,[2]=spatial_size(H*W),[3]=batch_size,[4]=epsilon_bits
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_bn_stats_forward_hlsl = R"(
RWStructuredBuffer<float> Xbuf           : register(u0);
RWStructuredBuffer<float> mean_out_buf   : register(u1);
RWStructuredBuffer<float> var_out_buf    : register(u2);
RWStructuredBuffer<float> std_dev_out_buf: register(u3);
RWStructuredBuffer<float> normalized_buf : register(u4);

cbuffer BNStatsForwardParams : register(b0) {
    int push_constant_1_0;  // C (num_features)
    int push_constant_1_1;  // element_count (B*C*H*W)
    int push_constant_1_2;  // spatial_size (H*W)
    int push_constant_1_3;  // batch_size
    int push_constant_1_4;  // epsilon (float的uint32位表示)
    int push_constant_1_5;  // placeholder (alignment)
    int push_constant_1_6;  // placeholder (alignment)
    int push_constant_1_7;  // placeholder (alignment)
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint f = DTid.x;
    int C = push_constant_1_0;
    if (int(f) >= C) return;

    int S = push_constant_1_2;
    int N = push_constant_1_3;
    int count = N * S;
    float eps = asfloat(push_constant_1_4);

    // 1. 计算 mean
    float sum = 0.0;
    for (int b = 0; b < N; b++) {
        for (int s = 0; s < S; s++) {
            int idx = b * C * S + int(f) * S + s;
            sum += Xbuf[idx];
        }
    }
    float m = sum / float(count);
    mean_out_buf[f] = m;

    // 2. 计算 variance 和 std_dev
    float sum_sq = 0.0;
    for (int b = 0; b < N; b++) {
        for (int s = 0; s < S; s++) {
            int idx = b * C * S + int(f) * S + s;
            float diff = Xbuf[idx] - m;
            sum_sq += diff * diff;
        }
    }
    float v = sum_sq / float(count);
    var_out_buf[f] = v;
    std_dev_out_buf[f] = sqrt(v + eps);

    // 3. 计算 normalized
    float inv_std = 1.0 / std_dev_out_buf[f];
    for (int b = 0; b < N; b++) {
        for (int s = 0; s < S; s++) {
            int idx = b * C * S + int(f) * S + s;
            normalized_buf[idx] = (Xbuf[idx] - m) * inv_std;
        }
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// BN Output HLSL：重建输出 = gamma * normalized + beta
// binding: u0=normalized(B,C,H,W), u1=gamma(C), u2=beta(C), u3=output(B,C,H,W)
// push_constants: [0]=C,[1]=element_count,[2]=spatial_size(H*W)
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_bn_output_hlsl = R"(
RWStructuredBuffer<float> norm_buf : register(u0);
RWStructuredBuffer<float> gamma_buf: register(u1);
RWStructuredBuffer<float> beta_buf : register(u2);
RWStructuredBuffer<float> out_buf  : register(u3);

cbuffer BNOutputParams : register(b0) {
    int push_constant_1_0;  // C (num_features)
    int push_constant_1_1;  // element_count (B*C*H*W)
    int push_constant_1_2;  // spatial_size (H*W)
    int push_constant_1_3;  // placeholder (alignment)
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (int(idx) >= push_constant_1_1) return;

    int f = (int(idx) / push_constant_1_2) % push_constant_1_0;
    out_buf[idx] = gamma_buf[f] * norm_buf[idx] + beta_buf[f];
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// BatchNorm Backward HLSL：grad_input / grad_gamma / grad_beta
// binding: u0=input, u1=grad_out, u2=gamma, u3=mean, u4=var,
//          u5=grad_in, u6=grad_gamma, u7=grad_beta
// push_constants: [0]=C,[1]=element_count,[2]=epsilon_bits,[3]=spatial_size
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_bn_backward_hlsl = R"(
RWStructuredBuffer<float> Xbuf     : register(u0);
RWStructuredBuffer<float> dYbuf    : register(u1);
RWStructuredBuffer<float> gamma_buf: register(u2);
RWStructuredBuffer<float> mean_buf : register(u3);
RWStructuredBuffer<float> var_buf  : register(u4);
RWStructuredBuffer<float> dXbuf    : register(u5);
RWStructuredBuffer<float> dg_buf   : register(u6);
RWStructuredBuffer<float> db_buf   : register(u7);

cbuffer BNBackwardParams : register(b0) {
    int push_constant_1_0;  // C
    int push_constant_1_1;  // element_count
    int push_constant_1_2;  // epsilon_bits
    int push_constant_1_3;  // spatial_size (H*W)
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint f = DTid.x;
    int C = push_constant_1_0;
    if (int(f) >= C) return;

    int S  = push_constant_1_3;
    int EC = push_constant_1_1;
    int N  = EC / (C * S);
    float eps = asfloat(push_constant_1_2);

    float v = var_buf[f];
    float g = gamma_buf[f];
    float inv_std = 1.0 / sqrt(v + eps);

    // grad_gamma = sum_over_spatial_and_batch(dY * x_hat)
    // grad_beta  = sum_over_spatial_and_batch(dY)
    float dg = 0.0;
    float db = 0.0;
    for (int b = 0; b < N; b++) {
        for (int s = 0; s < S; s++) {
            int idx = b * C * S + int(f) * S + s;
            dg += dYbuf[idx] * Xbuf[idx];
            db += dYbuf[idx];
        }
    }
    dg_buf[f] = dg;
    db_buf[f] = db;

    // grad_input: dX = (1/(N*S)) * g * inv_std * (N*dY - sum(dY) - x_hat * sum(dY*x_hat))
    float sum_dy = 0.0;
    float sum_dy_xhat = 0.0;
    for (int b = 0; b < N; b++) {
        for (int s = 0; s < S; s++) {
            int idx = b * C * S + int(f) * S + s;
            float x_hat = Xbuf[idx];
            sum_dy += dYbuf[idx];
            sum_dy_xhat += dYbuf[idx] * x_hat;
        }
    }
    float scale = g * inv_std / float(N * S);
    for (int b = 0; b < N; b++) {
        for (int s = 0; s < S; s++) {
            int idx = b * C * S + int(f) * S + s;
            float x_hat = Xbuf[idx];
            dXbuf[idx] = scale * (float(N * S) * dYbuf[idx] - sum_dy - x_hat * sum_dy_xhat);
        }
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// BatchNorm Inference Forward HLSL：使用 running_mean/running_var 单 pass 归一化
// binding: u0=input(B,C,H,W), u1=gamma(C), u2=beta(C),
//          u3=running_mean(C), u4=running_var(C), u5=output(B,C,H,W)
// push_constants: [0]=C,[1]=element_count,[2]=spatial_size(H*W),[3]=epsilon_bits
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_bn_inference_forward_hlsl = R"(
RWStructuredBuffer<float> Xbuf       : register(u0);
RWStructuredBuffer<float> gamma_buf  : register(u1);
RWStructuredBuffer<float> beta_buf   : register(u2);
RWStructuredBuffer<float> rm_buf     : register(u3);
RWStructuredBuffer<float> rv_buf     : register(u4);
RWStructuredBuffer<float> Ybuf       : register(u5);

cbuffer BNInferenceForwardParams : register(b0) {
    int push_constant_1_0;  // C (num_features / channels)
    int push_constant_1_1;  // element_count (B*C*H*W)
    int push_constant_1_2;  // spatial_size (H*W)
    int push_constant_1_3;  // epsilon (float的uint32位表示)
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (int(idx) >= push_constant_1_1) return;

    int C = push_constant_1_0;
    int S = push_constant_1_2;
    float eps = asfloat(push_constant_1_3);

    int c = (int(idx) / S) % C;

    float norm = (Xbuf[idx] - rm_buf[c]) / sqrt(rv_buf[c] + eps);
    Ybuf[idx] = gamma_buf[c] * norm + beta_buf[c];
}
)";

} // namespace AI::neural_network::gpu::shaders
