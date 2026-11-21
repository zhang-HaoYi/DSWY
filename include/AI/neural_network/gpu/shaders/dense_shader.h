// dense_shader.h - 全连接算子 GPU 计算着色器（GLSL + DX12 原生 HLSL）
//
// 职责：
// - Dense forward: Y = X * W^T + bias
// - Dense backward grad_input: dX = dY * W
// - Dense backward grad_weights: dW = dY^T * X
// - Dense backward grad_bias: db = sum_over_batch(dY)
//
// push_constants 布局（int[3]）：
//   [0] = batch   批大小
//   [1] = out_f   输出特征数
//   [2] = in_f    输入特征数
//
// 【约束】uniform必须命名为push_constant_1_N，全部为int类型
//
// 【DX12】T10.0b 起 dense 与 conv2d / batch_norm 同构：每个变体都有并列的
// 原生 HLSL 源（见文件末尾「DX12 原生 HLSL」段），调用点 pick_shader 传
// dx12=true 走真实 HLSL，不再依赖 rhi 的 GLSL→HLSL 翻译。

#pragma once

#include <string>

namespace AI::neural_network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Dense Forward: Y = X * W^T + bias
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=input(batch, in_f), [1]=weight(out_f, in_f), [2]=bias(out_f), [3]=output(batch, out_f)
inline const char* k_dense_forward_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input  { float X[]; };
layout(std430, binding = 1) buffer Weight { float W[]; };
layout(std430, binding = 2) buffer Bias   { float b[]; };
layout(std430, binding = 3) buffer Output { float Y[]; };

uniform int push_constant_1_0;  // batch
uniform int push_constant_1_1;  // out_features
uniform int push_constant_1_2;  // in_features

void main() {
    uint idx = gl_GlobalInvocationID.x;
    int B = push_constant_1_0;
    int OF = push_constant_1_1;
    int IF = push_constant_1_2;
    if (int(idx) >= B * OF) return;

    int row = int(idx) / OF;  // batch index
    int col = int(idx) % OF;  // output feature index

    float sum = b[col];
    for (int k = 0; k < IF; k++) {
        sum += X[row * IF + k] * W[col * IF + k];
    }
    Y[idx] = sum;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Dense Backward grad_input: dX = dY * W
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=grad_out(batch, out_f), [1]=weight(out_f, in_f), [2]=grad_in(batch, in_f)
inline const char* k_dense_backward_input_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer GradOut { float dY[]; };
layout(std430, binding = 1) buffer Weight  { float W[]; };
layout(std430, binding = 2) buffer GradIn  { float dX[]; };

uniform int push_constant_1_0;  // batch
uniform int push_constant_1_1;  // out_features
uniform int push_constant_1_2;  // in_features

void main() {
    uint idx = gl_GlobalInvocationID.x;
    int B = push_constant_1_0;
    int OF = push_constant_1_1;
    int IF = push_constant_1_2;
    if (int(idx) >= B * IF) return;

    int row = int(idx) / IF;
    int col = int(idx) % IF;

    float sum = 0.0;
    for (int j = 0; j < OF; j++) {
        sum += dY[row * OF + j] * W[j * IF + col];
    }
    dX[idx] = sum;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Dense Backward grad_weights: dW = dY^T * X
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=grad_out(batch, out_f), [1]=input(batch, in_f), [2]=dW(out_f, in_f)
inline const char* k_dense_backward_weight_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer GradOut { float dY[]; };
layout(std430, binding = 1) buffer Input  { float X[]; };
layout(std430, binding = 2) buffer GradW  { float dW[]; };

uniform int push_constant_1_0;  // batch
uniform int push_constant_1_1;  // out_features
uniform int push_constant_1_2;  // in_features

void main() {
    uint idx = gl_GlobalInvocationID.x;
    int B = push_constant_1_0;
    int OF = push_constant_1_1;
    int IF = push_constant_1_2;
    if (int(idx) >= OF * IF) return;

    int oc = int(idx) / IF;
    int ic = int(idx) % IF;

    float sum = 0.0;
    for (int b = 0; b < B; b++) {
        sum += dY[b * OF + oc] * X[b * IF + ic];
    }
    dW[idx] = sum;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Dense Backward grad_bias: db = sum_over_batch(dY)
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=grad_out(batch, out_f), [1]=db(out_f)
inline const char* k_dense_backward_bias_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer GradOut { float dY[]; };
layout(std430, binding = 1) buffer GradB  { float db[]; };

uniform int push_constant_1_0;  // batch
uniform int push_constant_1_1;  // out_features

void main() {
    uint oc = gl_GlobalInvocationID.x;
    int B = push_constant_1_0;
    int OF = push_constant_1_1;
    if (int(oc) >= OF) return;

    float sum = 0.0;
    for (int b = 0; b < B; b++) {
        sum += dY[b * OF + int(oc)];
    }
    db[oc] = sum;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// P2 路线 A · fp16 packed 存储变体（约定同 conv2d_gemm_shader.h P2 块；
// GLSL 与 DX12 HLSL 并列：GL 走本段 GLSL，DX12 走文件末尾同名 _hlsl 变体
// （f16tof32/f32tof16 等价 unpackHalf2x16/packHalf2x16），不再经翻译路径）。
// 归约规则（§6）：内积累加 sum 恒 float；**dW/db 输出保持 fp32 plain**
// （参数梯度 scratch 铁律，方案 §3.1）—— bwd_weight/bwd_bias 变体只在读端 packed。
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_dense_forward_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input  { uint X[]; };
layout(std430, binding = 1) buffer Weight { uint W[]; };
layout(std430, binding = 2) buffer Bias   { uint b[]; };
layout(std430, binding = 3) buffer Output { uint Y[]; };

uniform int push_constant_1_0;  // batch
uniform int push_constant_1_1;  // out_features
uniform int push_constant_1_2;  // in_features

float load_x(int i) {
    uint w = X[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
float load_w(int i) {
    uint w = W[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
float load_b(int i) {
    uint w = b[i >> 1];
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
    int B = push_constant_1_0;
    int OF = push_constant_1_1;
    int IF = push_constant_1_2;
    if (int(idx) >= B * OF) return;

    int row = int(idx) / OF;
    int col = int(idx) % OF;

    float sum = load_b(col);
    for (int k = 0; k < IF; k++) {
        sum += load_x(row * IF + k) * load_w(col * IF + k);
    }
    store_y(int(idx), sum);
}
)";

inline const char* k_dense_backward_input_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer GradOut { uint dY[]; };
layout(std430, binding = 1) buffer Weight  { uint W[]; };
layout(std430, binding = 2) buffer GradIn  { uint dX[]; };

uniform int push_constant_1_0;  // batch
uniform int push_constant_1_1;  // out_features
uniform int push_constant_1_2;  // in_features

float load_dy(int i) {
    uint w = dY[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
float load_w(int i) {
    uint w = W[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
void store_dx(int i, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { atomicAnd(dX[wi], 0xFFFF0000u); atomicOr(dX[wi], h); }
    else              { atomicAnd(dX[wi], 0x0000FFFFu); atomicOr(dX[wi], h << 16); }
}

void main() {
    uint idx = gl_GlobalInvocationID.x;
    int B = push_constant_1_0;
    int OF = push_constant_1_1;
    int IF = push_constant_1_2;
    if (int(idx) >= B * IF) return;

    int row = int(idx) / IF;
    int col = int(idx) % IF;

    float sum = 0.0;
    for (int j = 0; j < OF; j++) {
        sum += load_dy(row * OF + j) * load_w(j * IF + col);
    }
    store_dx(int(idx), sum);
}
)";

// dW 输出 fp32 plain（参数梯度 scratch 铁律）
inline const char* k_dense_backward_weight_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer GradOut { uint dY[]; };
layout(std430, binding = 1) buffer Input  { uint X[]; };
layout(std430, binding = 2) buffer GradW  { float dW[]; };

uniform int push_constant_1_0;  // batch
uniform int push_constant_1_1;  // out_features
uniform int push_constant_1_2;  // in_features

float load_dy(int i) {
    uint w = dY[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
float load_x(int i) {
    uint w = X[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}

void main() {
    uint idx = gl_GlobalInvocationID.x;
    int B = push_constant_1_0;
    int OF = push_constant_1_1;
    int IF = push_constant_1_2;
    if (int(idx) >= OF * IF) return;

    int oc = int(idx) / IF;
    int ic = int(idx) % IF;

    float sum = 0.0;
    for (int b = 0; b < B; b++) {
        sum += load_dy(b * OF + oc) * load_x(b * IF + ic);
    }
    dW[idx] = sum;   // fp32 plain（非 packed）
}
)";

// db 输出 fp32 plain（参数梯度 scratch 铁律）
inline const char* k_dense_backward_bias_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer GradOut { uint dY[]; };
layout(std430, binding = 1) buffer GradB  { float db[]; };

uniform int push_constant_1_0;  // batch
uniform int push_constant_1_1;  // out_features

float load_dy(int i) {
    uint w = dY[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}

void main() {
    uint oc = gl_GlobalInvocationID.x;
    int B = push_constant_1_0;
    int OF = push_constant_1_1;
    if (int(oc) >= OF) return;

    float sum = 0.0;
    for (int b = 0; b < B; b++) {
        sum += load_dy(b * OF + int(oc));
    }
    db[oc] = sum;   // fp32 plain（非 packed）
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// P6 阶段 B R2 · 路线 B 原生 half 计算变体（约定同 conv2d_gemm_shader.h R2 块）。
// GL 走本段 GLSL（NV float16_t）；DX12 走文件末尾 k_dense_forward_fp16_native_hlsl
// （DXC cs_6_2 -enable-16bit-types 原生 float16_t，由调用点 native_hlsl 槽位接入）。
// 本轮仅 forward。
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_dense_forward_fp16_native_glsl = R"(
#version 430
#extension GL_NV_gpu_shader5 : enable
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input  { uint X[]; };
layout(std430, binding = 1) buffer Weight { uint W[]; };
layout(std430, binding = 2) buffer Bias   { uint b[]; };
layout(std430, binding = 3) buffer Output { uint Y[]; };

uniform int push_constant_1_0;  // batch
uniform int push_constant_1_1;  // out_features
uniform int push_constant_1_2;  // in_features

float16_t load_x(int i) {
    uint w = X[i >> 1];
    return float16_t(unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x);
}
float16_t load_w(int i) {
    uint w = W[i >> 1];
    return float16_t(unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x);
}
float load_b(int i) {
    uint w = b[i >> 1];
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
    int B = push_constant_1_0;
    int OF = push_constant_1_1;
    int IF = push_constant_1_2;
    if (int(idx) >= B * OF) return;

    int row = int(idx) / OF;
    int col = int(idx) % OF;

    float sum = load_b(col);   // C4：内积累加器恒 float
    for (int k = 0; k < IF; k++) {
        // half 乘 → widen float → float 累加
        sum += float(load_x(row * IF + k) * load_w(col * IF + k));
    }
    store_y(int(idx), sum);
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// DX12 原生 HLSL 变体（T10.0b）
//
// 来由：dense 的调用点曾把 GLSL 塞进 hlsl 槽位、dx12=false，指望 rhi 的
// GLSL→HLSL 翻译兜底；该翻译把 `layout(local_size_x = 256) in;` **就地**
// 改写成 `[numthreads(256, 1, 1)]`，而 dense 的 GLSL 把这条 layout 放在所有
// buffer 声明之前 ⇒ 属性挂到第一个 `RWStructuredBuffer` 声明上，fxc 报
// `(3,33): error X3000: syntax error: unexpected token ':'`（属性修饰的资源
// 声明不接受 `: register(...)`）⇒ 整进程 fail-fast。故此处按 conv2d /
// batch_norm 既有 HLSL 约定手写：`[numthreads]` 紧贴 main、资源用
// `: register(uN)`、push constant 用 b0 cbuffer（占位补齐到 4 int）。
//
// 数值语义与同名 GLSL **逐 token 对应**：同样的线性索引映射、同样的
// `sum = bias; for k: sum += X*W` 累加顺序、累加器恒 float；fp16 路线 A 用
// f16tof32/f32tof16 等价 GLSL unpackHalf2x16/packHalf2x16（同一 RN 舍入），
// packed 原子读改写位置（低 16 = 偶数下标 / 高 16 = 奇数下标）完全一致。
// 不重排乘加、不引入 FMA 之外的顺序变化（GL 与 DX12 驱动各自收缩为 fma，
// 与各自改前行为同）。
// ═══════════════════════════════════════════════════════════════════════════

// ── Dense Forward HLSL：Y = X * W^T + bias ─────────────────────────────────
// binding: u0=input(batch,in_f), u1=weight(out_f,in_f), u2=bias(out_f), u3=output
inline const char* k_dense_forward_hlsl = R"(
RWStructuredBuffer<float> Xbuf : register(u0);
RWStructuredBuffer<float> Wbuf : register(u1);
RWStructuredBuffer<float> Bbuf : register(u2);
RWStructuredBuffer<float> Ybuf : register(u3);

cbuffer DenseForwardParams : register(b0) {
    int push_constant_1_0;  // batch
    int push_constant_1_1;  // out_features
    int push_constant_1_2;  // in_features
    int push_constant_1_3;  // placeholder (alignment)
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    int B = push_constant_1_0;
    int OF = push_constant_1_1;
    int IF = push_constant_1_2;
    if (int(idx) >= B * OF) return;

    int row = int(idx) / OF;  // batch index
    int col = int(idx) % OF;  // output feature index

    float sum = Bbuf[col];
    for (int k = 0; k < IF; k++) {
        sum += Xbuf[row * IF + k] * Wbuf[col * IF + k];
    }
    Ybuf[idx] = sum;
}
)";

// ── Dense Backward grad_input HLSL：dX = dY * W ────────────────────────────
// binding: u0=grad_out(batch,out_f), u1=weight(out_f,in_f), u2=grad_in(batch,in_f)
inline const char* k_dense_backward_input_hlsl = R"(
RWStructuredBuffer<float> dYbuf : register(u0);
RWStructuredBuffer<float> Wbuf  : register(u1);
RWStructuredBuffer<float> dXbuf : register(u2);

cbuffer DenseBackwardInputParams : register(b0) {
    int push_constant_1_0;  // batch
    int push_constant_1_1;  // out_features
    int push_constant_1_2;  // in_features
    int push_constant_1_3;  // placeholder (alignment)
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    int B = push_constant_1_0;
    int OF = push_constant_1_1;
    int IF = push_constant_1_2;
    if (int(idx) >= B * IF) return;

    int row = int(idx) / IF;
    int col = int(idx) % IF;

    float sum = 0.0;
    for (int j = 0; j < OF; j++) {
        sum += dYbuf[row * OF + j] * Wbuf[j * IF + col];
    }
    dXbuf[idx] = sum;
}
)";

// ── Dense Backward grad_weights HLSL：dW = dY^T * X ────────────────────────
// binding: u0=grad_out(batch,out_f), u1=input(batch,in_f), u2=dW(out_f,in_f)
inline const char* k_dense_backward_weight_hlsl = R"(
RWStructuredBuffer<float> dYbuf : register(u0);
RWStructuredBuffer<float> Xbuf  : register(u1);
RWStructuredBuffer<float> dWbuf : register(u2);

cbuffer DenseBackwardWeightParams : register(b0) {
    int push_constant_1_0;  // batch
    int push_constant_1_1;  // out_features
    int push_constant_1_2;  // in_features
    int push_constant_1_3;  // placeholder (alignment)
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    int B = push_constant_1_0;
    int OF = push_constant_1_1;
    int IF = push_constant_1_2;
    if (int(idx) >= OF * IF) return;

    int oc = int(idx) / IF;
    int ic = int(idx) % IF;

    float sum = 0.0;
    for (int b = 0; b < B; b++) {
        sum += dYbuf[b * OF + oc] * Xbuf[b * IF + ic];
    }
    dWbuf[idx] = sum;
}
)";

// ── Dense Backward grad_bias HLSL：db = sum_over_batch(dY) ─────────────────
// binding: u0=grad_out(batch,out_f), u1=db(out_f)
inline const char* k_dense_backward_bias_hlsl = R"(
RWStructuredBuffer<float> dYbuf : register(u0);
RWStructuredBuffer<float> dbbuf : register(u1);

cbuffer DenseBackwardBiasParams : register(b0) {
    int push_constant_1_0;  // batch
    int push_constant_1_1;  // out_features
    int push_constant_1_2;  // placeholder (alignment)
    int push_constant_1_3;  // placeholder (alignment)
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint oc = DTid.x;
    int B = push_constant_1_0;
    int OF = push_constant_1_1;
    if (int(oc) >= OF) return;

    float sum = 0.0;
    for (int b = 0; b < B; b++) {
        sum += dYbuf[b * OF + int(oc)];
    }
    dbbuf[oc] = sum;
}
)";

// ── Dense Forward HLSL（fp16 路线 A：packed 存储 + fp32 累加）───────────────
// binding 同 fp32 版；packed 2×half/uint32，低 16 = 偶数下标、高 16 = 奇数下标
inline const char* k_dense_forward_fp16_hlsl = R"(
RWStructuredBuffer<uint> Xbuf : register(u0);
RWStructuredBuffer<uint> Wbuf : register(u1);
RWStructuredBuffer<uint> Bbuf : register(u2);
RWStructuredBuffer<uint> Ybuf : register(u3);

cbuffer DenseForwardFp16Params : register(b0) {
    int push_constant_1_0;  // batch
    int push_constant_1_1;  // out_features
    int push_constant_1_2;  // in_features
    int push_constant_1_3;  // placeholder (alignment)
}

float load_x(int i) {
    uint w = Xbuf[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
float load_w(int i) {
    uint w = Wbuf[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
float load_b(int i) {
    uint w = Bbuf[i >> 1];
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
    int B = push_constant_1_0;
    int OF = push_constant_1_1;
    int IF = push_constant_1_2;
    if (int(idx) >= B * OF) return;

    int row = int(idx) / OF;
    int col = int(idx) % OF;

    float sum = load_b(col);
    for (int k = 0; k < IF; k++) {
        sum += load_x(row * IF + k) * load_w(col * IF + k);
    }
    store_y(int(idx), sum);
}
)";

// ── Dense Backward grad_input HLSL（fp16 路线 A）──────────────────────────
inline const char* k_dense_backward_input_fp16_hlsl = R"(
RWStructuredBuffer<uint> dYbuf : register(u0);
RWStructuredBuffer<uint> Wbuf  : register(u1);
RWStructuredBuffer<uint> dXbuf : register(u2);

cbuffer DenseBackwardInputFp16Params : register(b0) {
    int push_constant_1_0;  // batch
    int push_constant_1_1;  // out_features
    int push_constant_1_2;  // in_features
    int push_constant_1_3;  // placeholder (alignment)
}

float load_dy(int i) {
    uint w = dYbuf[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
float load_w(int i) {
    uint w = Wbuf[i >> 1];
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
    uint idx = DTid.x;
    int B = push_constant_1_0;
    int OF = push_constant_1_1;
    int IF = push_constant_1_2;
    if (int(idx) >= B * IF) return;

    int row = int(idx) / IF;
    int col = int(idx) % IF;

    float sum = 0.0;
    for (int j = 0; j < OF; j++) {
        sum += load_dy(row * OF + j) * load_w(j * IF + col);
    }
    store_dx(int(idx), sum);
}
)";

// ── Dense Backward grad_weights HLSL（fp16 路线 A；dW 输出 fp32 plain）─────
inline const char* k_dense_backward_weight_fp16_hlsl = R"(
RWStructuredBuffer<uint> dYbuf  : register(u0);
RWStructuredBuffer<uint> Xbuf   : register(u1);
RWStructuredBuffer<float> dWbuf : register(u2);

cbuffer DenseBackwardWeightFp16Params : register(b0) {
    int push_constant_1_0;  // batch
    int push_constant_1_1;  // out_features
    int push_constant_1_2;  // in_features
    int push_constant_1_3;  // placeholder (alignment)
}

float load_dy(int i) {
    uint w = dYbuf[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
float load_x(int i) {
    uint w = Xbuf[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    int B = push_constant_1_0;
    int OF = push_constant_1_1;
    int IF = push_constant_1_2;
    if (int(idx) >= OF * IF) return;

    int oc = int(idx) / IF;
    int ic = int(idx) % IF;

    float sum = 0.0;
    for (int b = 0; b < B; b++) {
        sum += load_dy(b * OF + oc) * load_x(b * IF + ic);
    }
    dWbuf[idx] = sum;   // fp32 plain（非 packed）
}
)";

// ── Dense Backward grad_bias HLSL（fp16 路线 A；db 输出 fp32 plain）────────
inline const char* k_dense_backward_bias_fp16_hlsl = R"(
RWStructuredBuffer<uint> dYbuf  : register(u0);
RWStructuredBuffer<float> dbbuf : register(u1);

cbuffer DenseBackwardBiasFp16Params : register(b0) {
    int push_constant_1_0;  // batch
    int push_constant_1_1;  // out_features
    int push_constant_1_2;  // placeholder (alignment)
    int push_constant_1_3;  // placeholder (alignment)
}

float load_dy(int i) {
    uint w = dYbuf[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint oc = DTid.x;
    int B = push_constant_1_0;
    int OF = push_constant_1_1;
    if (int(oc) >= OF) return;

    float sum = 0.0;
    for (int b = 0; b < B; b++) {
        sum += load_dy(b * OF + int(oc));
    }
    dbbuf[oc] = sum;   // fp32 plain（非 packed）
}
)";

// ── Dense Forward HLSL（fp16 路线 B native：DXC cs_6_2 -enable-16bit-types）──
// 与 k_dense_forward_fp16_hlsl 的区别仅在乘法域：half×half 乘积先舍入到 half，
// 再 widen 到 float 累加（C4 铁律：内积累加器恒 float）；存储格式/打包位置不变。
inline const char* k_dense_forward_fp16_native_hlsl = R"(
RWStructuredBuffer<uint> Xbuf : register(u0);
RWStructuredBuffer<uint> Wbuf : register(u1);
RWStructuredBuffer<uint> Bbuf : register(u2);
RWStructuredBuffer<uint> Ybuf : register(u3);

cbuffer DenseForwardFp16NativeParams : register(b0) {
    int push_constant_1_0;  // batch
    int push_constant_1_1;  // out_features
    int push_constant_1_2;  // in_features
    int push_constant_1_3;  // placeholder (alignment)
}

float16_t load_x_h(int i) {
    uint w = Xbuf[i >> 1];
    // packed half 位型 → float（精确）→ float16_t（精确，原值即 half）
    return (float16_t)f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
float16_t load_w_h(int i) {
    uint w = Wbuf[i >> 1];
    return (float16_t)f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
float load_b(int i) {
    uint w = Bbuf[i >> 1];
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
    int B = push_constant_1_0;
    int OF = push_constant_1_1;
    int IF = push_constant_1_2;
    if (int(idx) >= B * OF) return;

    int row = int(idx) / OF;
    int col = int(idx) % OF;

    float sum = load_b(col);   // C4：内积累加器恒 float
    for (int k = 0; k < IF; k++) {
        // half 乘 → widen float → float 累加
        sum += (float)(load_x_h(row * IF + k) * load_w_h(col * IF + k));
    }
    store_y(int(idx), sum);
}
)";

} // namespace AI::neural_network::gpu::shaders
