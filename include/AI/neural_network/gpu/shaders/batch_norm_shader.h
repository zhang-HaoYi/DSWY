// batch_norm_shader.h - 批归一化算子 GPU 计算着色器（GLSL + HLSL）
//
// 职责：
// - batch_stats_forward: 训练态计算 mean/var/std_dev/normalized
// - bn_output: 重建输出 = gamma * normalized + beta
// - batchnorm_backward: 计算 grad_input/grad_gamma/grad_beta
// - bn_inference_forward: 推理态用 running 统计单 pass 归一化
// （每种各有 fp32 现状版 + P3 fp16 packed 存储变体，共 4 对 GLSL+HLSL）
//
// 参考旧框架 batch_stats_forward_gl.h / bn_output_gl.h / norm_backward_gl.h
// 【约束】uniform必须命名为push_constant_1_N，全部为int类型
//
// ── P3（fp16/fp32 混合精度 BN 专项，方案 §5）存储分工硬约束 ──
// - 输入/输出/normalized 中间量：half packed 存储（i/2、i&1 布局，读端
//   unpack→float、写端 16 位半字原子 And+Or 定式，约定同 P2 各变体）；
// - mean/var/std_dev、gamma/beta、running_mean/var、dgamma/dbeta：
//   **plain fp32 缓冲**（C 长小缓冲，§5.2——不 pack，声明保持 float）；
// - var+eps / sqrt / inv_std **全程 fp32 域**（eps=1e-5 在 half 为 denormal
//   区、遇 FTZ 直接清零 ⇒ sqrt(var) 失真；C3 核心）；
// - 归约 fp32（§6/C4）：half 输入读入即转 float，sum/sum_sq/dg/db/sum_dy
//   累加器全程 float；
// - eps 经 push constant 以 fp32 位传入（epsilon_bits，与 fp32 版逐位同构）；
// - cfg.name 独立 `_fp16` 后缀（set_shader 缓存键 name 优先，R6）；
// - HLSL 侧 f32tof16 本机实测 RTZ（1ulp，用户裁决不补偿）：half 写出端
//   ON 轨包络计入 +2^-11（测试侧推导，见 test_gpu_batch_norm_fp16）。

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

// ═══════════════════════════════════════════════════════════════════════════
// P3 路线 A · fp16 packed 存储变体（约定同 P2 各算子块：packed 半字布局 /
// 读端 unpack→float / 写端 16 位半字原子 And+Or / 算式与 fp32 版逐 token 同构 /
// cfg.name 独立 `_fp16` 后缀 / OFF 轨不选中）。
// 存储分工（文件头 P3 硬约束）：激活系 pack，统计/参数系 plain float；
// 归约与 var+eps/rsqrt 全程 float（§6/C4/C3）。
// ═══════════════════════════════════════════════════════════════════════════

// ── BN Stats Forward fp16 变体 ──
// binding: [0]=input packed half, [1]=mean(C) fp32, [2]=var(C) fp32,
//          [3]=std_dev(C) fp32, [4]=normalized packed half
// push_constants: [0]=C, [1]=element_count, [2]=spatial_size(H*W), [3]=batch_size, [4]=epsilon_bits
inline const char* k_bn_stats_forward_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input      { uint X[]; };
layout(std430, binding = 1) buffer Mean        { float mean_out[]; };
layout(std430, binding = 2) buffer Var         { float var_out[]; };
layout(std430, binding = 3) buffer StdDev      { float std_dev_out[]; };
layout(std430, binding = 4) buffer Normalized  { uint normalized_out[]; };

uniform int push_constant_1_0;  // C (num_features)
uniform int push_constant_1_1;  // element_count (B*C*H*W)
uniform int push_constant_1_2;  // spatial_size (H*W)
uniform int push_constant_1_3;  // batch_size
uniform int push_constant_1_4;  // epsilon (float的uint32位表示)

float load_x(int i) {
    uint w = X[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
void store_norm(int i, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { atomicAnd(normalized_out[wi], 0xFFFF0000u); atomicOr(normalized_out[wi], h); }
    else              { atomicAnd(normalized_out[wi], 0x0000FFFFu); atomicOr(normalized_out[wi], h << 16); }
}

void main() {
    uint f = gl_GlobalInvocationID.x;
    int C = push_constant_1_0;
    if (int(f) >= C) return;

    int S = push_constant_1_2;
    int N = push_constant_1_3;
    int count = N * S;
    float eps = intBitsToFloat(push_constant_1_4);

    // 1. mean：half 读入即转 float，sum 全程 float 累积（C4：存储可 half、累加器必 float）
    float sum = 0.0;
    for (int b = 0; b < N; b++) {
        for (int s = 0; s < S; s++) {
            int idx = b * C * S + int(f) * S + s;
            sum += load_x(idx);
        }
    }
    float m = sum / float(count);
    mean_out[f] = m;                      // plain fp32 写端

    // 2. variance / std_dev：sum_sq 与 var+eps、sqrt 全程 float（C3：eps=1e-5 half denormal）
    float sum_sq = 0.0;
    for (int b = 0; b < N; b++) {
        for (int s = 0; s < S; s++) {
            int idx = b * C * S + int(f) * S + s;
            float diff = load_x(idx) - m;
            sum_sq += diff * diff;
        }
    }
    float v = sum_sq / float(count);
    var_out[f] = v;                       // plain fp32 写端
    std_dev_out[f] = sqrt(v + eps);       // fp32 域

    // 3. normalized：float 计算，写端落 half
    float inv_std = 1.0 / std_dev_out[f];
    for (int b = 0; b < N; b++) {
        for (int s = 0; s < S; s++) {
            int idx = b * C * S + int(f) * S + s;
            store_norm(idx, (load_x(idx) - m) * inv_std);
        }
    }
}
)";

// ── BN Output fp16 变体：y = gamma * normalized + beta ──
// binding: [0]=normalized packed half, [1]=gamma(C) fp32, [2]=beta(C) fp32, [3]=output packed half
// push_constants: [0]=C, [1]=element_count, [2]=spatial_size(H*W)
inline const char* k_bn_output_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Normalized { uint data_norm[]; };
layout(std430, binding = 1) buffer Gamma      { float gamma[]; };
layout(std430, binding = 2) buffer Beta       { float beta[]; };
layout(std430, binding = 3) buffer Output     { uint data_out[]; };

uniform int push_constant_1_0;  // C (num_features)
uniform int push_constant_1_1;  // element_count (B*C*H*W)
uniform int push_constant_1_2;  // spatial_size (H*W)

float load_norm(int i) {
    uint w = data_norm[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
void store_out(int i, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { atomicAnd(data_out[wi], 0xFFFF0000u); atomicOr(data_out[wi], h); }
    else              { atomicAnd(data_out[wi], 0x0000FFFFu); atomicOr(data_out[wi], h << 16); }
}

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (int(idx) >= push_constant_1_1) return;

    int i = int(idx);
    int f = (i / push_constant_1_2) % push_constant_1_0;
    // gamma/beta plain fp32 读端；乘加 float；写端落 half
    store_out(i, gamma[f] * load_norm(i) + beta[f]);
}
)";

// ── BN Backward fp16 变体：grad_input / grad_gamma / grad_beta ──
// binding: [0]=x_hat packed half, [1]=grad_out packed half, [2]=gamma fp32,
//          [3]=mean fp32, [4]=var fp32,
//          [5]=grad_in packed half, [6]=grad_gamma fp32, [7]=grad_beta fp32
// push_constants: [0]=C, [1]=element_count, [2]=epsilon_bits, [3]=spatial_size
inline const char* k_bn_backward_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input     { uint X[]; };
layout(std430, binding = 1) buffer GradOut   { uint dY[]; };
layout(std430, binding = 2) buffer Gamma     { float gamma[]; };
layout(std430, binding = 3) buffer Mean      { float mean[]; };
layout(std430, binding = 4) buffer Var       { float variance[]; };
layout(std430, binding = 5) buffer GradIn    { uint dX[]; };
layout(std430, binding = 6) buffer GradGamma { float dgamma[]; };
layout(std430, binding = 7) buffer GradBeta  { float dbeta[]; };

uniform int push_constant_1_0;  // C
uniform int push_constant_1_1;  // element_count
uniform int push_constant_1_2;  // epsilon_bits
uniform int push_constant_1_3;  // spatial_size (H*W)

float load_x(int i) {
    uint w = X[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
float load_dy(int i) {
    uint w = dY[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
void store_dx(int i, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { atomicAnd(dX[wi], 0xFFFF0000u); atomicOr(dX[wi], h); }
    else              { atomicAnd(dX[wi], 0x0000FFFFu); atomicOr(dX[wi], h << 16); }
}

void main() {
    uint f = gl_GlobalInvocationID.x;
    int C = push_constant_1_0;
    if (int(f) >= C) return;

    int S = push_constant_1_3;
    int EC = push_constant_1_1;
    int N = EC / (C * S);
    float eps = intBitsToFloat(push_constant_1_2);

    // binding[0] 为前向驻留的归一化 x̂（half 存储，读入转 float）；
    // mean/var/gamma plain fp32；inv_std = 1/sqrt(var+eps) 全程 fp32（C3）
    float v = variance[f];
    float g = gamma[f];
    float inv_std = 1.0 / sqrt(v + eps);

    // grad_gamma = Σ dY * x̂；grad_beta = Σ dY —— float 累积（C4），plain fp32 写端
    float dg = 0.0;
    float db = 0.0;
    for (int b = 0; b < N; b++) {
        for (int s = 0; s < S; s++) {
            int idx = b * C * S + int(f) * S + s;
            float dy = load_dy(idx);
            dg += dy * load_x(idx);
            db += dy;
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
            float x_hat = load_x(idx);
            float dy = load_dy(idx);
            sum_dy += dy;
            sum_dy_xhat += dy * x_hat;
        }
    }
    float scale = g * inv_std / float(N * S);
    for (int b = 0; b < N; b++) {
        for (int s = 0; s < S; s++) {
            int idx = b * C * S + int(f) * S + s;
            float x_hat = load_x(idx);
            store_dx(idx, scale * (float(N * S) * load_dy(idx) - sum_dy - x_hat * sum_dy_xhat));
        }
    }
}
)";

// ── BN Inference Forward fp16 变体（训练 autocast 不进推理，ON 轨验证段备链）──
// binding: [0]=input packed half, [1]=gamma(C) fp32, [2]=beta(C) fp32,
//          [3]=running_mean(C) fp32, [4]=running_var(C) fp32, [5]=output packed half
// push_constants: [0]=C, [1]=element_count, [2]=spatial_size(H*W), [3]=epsilon_bits
inline const char* k_bn_inference_forward_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input       { uint X[]; };
layout(std430, binding = 1) buffer Gamma        { float gamma[]; };
layout(std430, binding = 2) buffer Beta         { float beta[]; };
layout(std430, binding = 3) buffer RunningMean  { float running_mean[]; };
layout(std430, binding = 4) buffer RunningVar   { float running_var[]; };
layout(std430, binding = 5) buffer Output       { uint Y[]; };

uniform int push_constant_1_0;  // C (num_features / channels)
uniform int push_constant_1_1;  // element_count (B*C*H*W)
uniform int push_constant_1_2;  // spatial_size (H*W)
uniform int push_constant_1_3;  // epsilon (float的uint32位表示)

float load_x(int i) {
    uint w = X[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
void store_y(int i, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { atomicAnd(Y[wi], 0xFFFF0000u); atomicOr(Y[wi], h); }
    else              { atomicAnd(Y[wi], 0x0000FFFFu); atomicOr(Y[wi], h << 16); }
}

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (int(idx) >= push_constant_1_1) return;

    int C = push_constant_1_0;
    int S = push_constant_1_2;
    float eps = intBitsToFloat(push_constant_1_3);

    // 从线性偏移计算通道索引：idx = b*C*S + c*S + s  =>  c = (idx / S) % C
    int c = (int(idx) / S) % C;

    // running_* / gamma / beta plain fp32；var+eps 与 sqrt 全程 fp32（C3）
    float norm = (load_x(int(idx)) - running_mean[c]) / sqrt(running_var[c] + eps);
    store_y(int(idx), gamma[c] * norm + beta[c]);
}
)";

// ── BN Stats Forward HLSL fp16 变体（DX12 原生；f16tof32/f32tof16 SM4+ 内建）──
// binding: u0=input packed half, u1=mean(C) fp32, u2=var(C) fp32,
//          u3=std_dev(C) fp32, u4=normalized packed half
// push_constants: [0]=C,[1]=element_count,[2]=spatial_size(H*W),[3]=batch_size,[4]=epsilon_bits
inline const char* k_bn_stats_forward_fp16_hlsl = R"(
RWStructuredBuffer<uint> Xbuf            : register(u0);
RWStructuredBuffer<float> mean_out_buf   : register(u1);
RWStructuredBuffer<float> var_out_buf    : register(u2);
RWStructuredBuffer<float> std_dev_out_buf: register(u3);
RWStructuredBuffer<uint> normalized_buf  : register(u4);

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

float load_x(int i) {
    uint w = Xbuf[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_norm(int i, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = (uint)i >> 1;
    if ((i & 1) == 0) { InterlockedAnd(normalized_buf[wi], 0xFFFF0000u); InterlockedOr(normalized_buf[wi], h); }
    else              { InterlockedAnd(normalized_buf[wi], 0x0000FFFFu); InterlockedOr(normalized_buf[wi], h << 16); }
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

    // 1. mean：half 读入即转 float，sum 全程 float 累积（C4）
    float sum = 0.0;
    for (int b = 0; b < N; b++) {
        for (int s = 0; s < S; s++) {
            int idx = b * C * S + int(f) * S + s;
            sum += load_x(idx);
        }
    }
    float m = sum / float(count);
    mean_out_buf[f] = m;

    // 2. variance / std_dev：var+eps 与 sqrt 全程 float（C3）
    float sum_sq = 0.0;
    for (int b = 0; b < N; b++) {
        for (int s = 0; s < S; s++) {
            int idx = b * C * S + int(f) * S + s;
            float diff = load_x(idx) - m;
            sum_sq += diff * diff;
        }
    }
    float v = sum_sq / float(count);
    var_out_buf[f] = v;
    std_dev_out_buf[f] = sqrt(v + eps);

    // 3. normalized：float 计算，写端落 half
    float inv_std = 1.0 / std_dev_out_buf[f];
    for (int b = 0; b < N; b++) {
        for (int s = 0; s < S; s++) {
            int idx = b * C * S + int(f) * S + s;
            store_norm(idx, (load_x(idx) - m) * inv_std);
        }
    }
}
)";

// ── BN Output HLSL fp16 变体 ──
// binding: u0=normalized packed half, u1=gamma(C) fp32, u2=beta(C) fp32, u3=output packed half
// push_constants: [0]=C,[1]=element_count,[2]=spatial_size(H*W)
inline const char* k_bn_output_fp16_hlsl = R"(
RWStructuredBuffer<uint> norm_buf  : register(u0);
RWStructuredBuffer<float> gamma_buf: register(u1);
RWStructuredBuffer<float> beta_buf : register(u2);
RWStructuredBuffer<uint> out_buf   : register(u3);

cbuffer BNOutputParams : register(b0) {
    int push_constant_1_0;  // C (num_features)
    int push_constant_1_1;  // element_count (B*C*H*W)
    int push_constant_1_2;  // spatial_size (H*W)
    int push_constant_1_3;  // placeholder (alignment)
}

float load_norm(int i) {
    uint w = norm_buf[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_out(int i, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = (uint)i >> 1;
    if ((i & 1) == 0) { InterlockedAnd(out_buf[wi], 0xFFFF0000u); InterlockedOr(out_buf[wi], h); }
    else              { InterlockedAnd(out_buf[wi], 0x0000FFFFu); InterlockedOr(out_buf[wi], h << 16); }
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (int(idx) >= push_constant_1_1) return;

    int i = int(idx);
    int f = (i / push_constant_1_2) % push_constant_1_0;
    store_out(i, gamma_buf[f] * load_norm(i) + beta_buf[f]);
}
)";

// ── BN Backward HLSL fp16 变体 ──
// binding: u0=x_hat packed half, u1=grad_out packed half, u2=gamma fp32,
//          u3=mean fp32, u4=var fp32,
//          u5=grad_in packed half, u6=grad_gamma fp32, u7=grad_beta fp32
// push_constants: [0]=C,[1]=element_count,[2]=epsilon_bits,[3]=spatial_size
inline const char* k_bn_backward_fp16_hlsl = R"(
RWStructuredBuffer<uint> Xbuf     : register(u0);
RWStructuredBuffer<uint> dYbuf    : register(u1);
RWStructuredBuffer<float> gamma_buf: register(u2);
RWStructuredBuffer<float> mean_buf : register(u3);
RWStructuredBuffer<float> var_buf  : register(u4);
RWStructuredBuffer<uint> dXbuf    : register(u5);
RWStructuredBuffer<float> dg_buf   : register(u6);
RWStructuredBuffer<float> db_buf   : register(u7);

cbuffer BNBackwardParams : register(b0) {
    int push_constant_1_0;  // C
    int push_constant_1_1;  // element_count
    int push_constant_1_2;  // epsilon_bits
    int push_constant_1_3;  // spatial_size (H*W)
}

float load_x(int i) {
    uint w = Xbuf[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
float load_dy(int i) {
    uint w = dYbuf[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_dx(int i, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = (uint)i >> 1;
    if ((i & 1) == 0) { InterlockedAnd(dXbuf[wi], 0xFFFF0000u); InterlockedOr(dXbuf[wi], h); }
    else              { InterlockedAnd(dXbuf[wi], 0x0000FFFFu); InterlockedOr(dXbuf[wi], h << 16); }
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
    float inv_std = 1.0 / sqrt(v + eps);   // fp32 域（C3）

    // grad_gamma = Σ dY * x̂；grad_beta = Σ dY —— float 累积（C4），plain fp32 写端
    float dg = 0.0;
    float db = 0.0;
    for (int b = 0; b < N; b++) {
        for (int s = 0; s < S; s++) {
            int idx = b * C * S + int(f) * S + s;
            float dy = load_dy(idx);
            dg += dy * load_x(idx);
            db += dy;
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
            float x_hat = load_x(idx);
            float dy = load_dy(idx);
            sum_dy += dy;
            sum_dy_xhat += dy * x_hat;
        }
    }
    float scale = g * inv_std / float(N * S);
    for (int b = 0; b < N; b++) {
        for (int s = 0; s < S; s++) {
            int idx = b * C * S + int(f) * S + s;
            float x_hat = load_x(idx);
            store_dx(idx, scale * (float(N * S) * load_dy(idx) - sum_dy - x_hat * sum_dy_xhat));
        }
    }
}
)";

// ── BN Inference Forward HLSL fp16 变体 ──
// binding: u0=input packed half, u1=gamma(C) fp32, u2=beta(C) fp32,
//          u3=running_mean(C) fp32, u4=running_var(C) fp32, u5=output packed half
// push_constants: [0]=C,[1]=element_count,[2]=spatial_size(H*W),[3]=epsilon_bits
inline const char* k_bn_inference_forward_fp16_hlsl = R"(
RWStructuredBuffer<uint> Xbuf       : register(u0);
RWStructuredBuffer<float> gamma_buf  : register(u1);
RWStructuredBuffer<float> beta_buf   : register(u2);
RWStructuredBuffer<float> rm_buf     : register(u3);
RWStructuredBuffer<float> rv_buf     : register(u4);
RWStructuredBuffer<uint> Ybuf        : register(u5);

cbuffer BNInferenceForwardParams : register(b0) {
    int push_constant_1_0;  // C (num_features / channels)
    int push_constant_1_1;  // element_count (B*C*H*W)
    int push_constant_1_2;  // spatial_size (H*W)
    int push_constant_1_3;  // epsilon (float的uint32位表示)
}

float load_x(int i) {
    uint w = Xbuf[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_y(int i, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = (uint)i >> 1;
    if ((i & 1) == 0) { InterlockedAnd(Ybuf[wi], 0xFFFF0000u); InterlockedOr(Ybuf[wi], h); }
    else              { InterlockedAnd(Ybuf[wi], 0x0000FFFFu); InterlockedOr(Ybuf[wi], h << 16); }
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (int(idx) >= push_constant_1_1) return;

    int C = push_constant_1_0;
    int S = push_constant_1_2;
    float eps = asfloat(push_constant_1_3);

    int c = (int(idx) / S) % C;

    // running_* / gamma / beta plain fp32；var+eps 与 sqrt 全程 fp32（C3）
    float norm = (load_x(int(idx)) - rm_buf[c]) / sqrt(rv_buf[c] + eps);
    store_y(int(idx), gamma_buf[c] * norm + beta_buf[c]);
}
)";

} // namespace AI::neural_network::gpu::shaders
