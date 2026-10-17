// dense_shader.h - 全连接算子 GPU 计算着色器（GLSL）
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
// 与 fp32 版同样只有 GLSL —— dense 的调用点不分支后端，DX12 经既有
// GLSL→HLSL 翻译路径，翻译不支持半精度内建时响亮失败回退 CPU，不静默错值）。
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
// dense 调用点不分后端（GLSL 恒选，DX12 经既有 GLSL→HLSL 翻译）⇒ 本轮 native
// 仅 GLSL（NV float16_t）；DX12 侧 native_hlsl 槽位由调用点传 nullptr（翻译
// 不识 NV 扩展 ⇒ 保持路线 A，安全方向）。本轮仅 forward。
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

} // namespace AI::neural_network::gpu::shaders
