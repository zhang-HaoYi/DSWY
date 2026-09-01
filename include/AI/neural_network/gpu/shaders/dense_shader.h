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

} // namespace AI::neural_network::gpu::shaders
