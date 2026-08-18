#pragma once

namespace AI::network::gpu::shaders {

// 【约束】uniform 必须命名为 push_constant_1_N，且全部为 int 类型
// 详见 shader_registry.h 头部注释
// float 值（如 alpha）通过 intBitsToFloat() 从 uint32 位转换

inline const char* ACTIVATION_BACKWARD_GL = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer GradOutput { float grad_out[]; };
layout(std430, binding = 2) buffer GradInput { float grad_in[]; };

uniform int push_constant_1_0; // element_count
uniform int push_constant_1_1; // act_type
uniform int push_constant_1_2; // alpha (float 的 uint32 位表示，用 intBitsToFloat 转换)
uniform int push_constant_1_3; // 保留

float relu_grad(float x, float g) {
    return (x > 0.0) ? g : 0.0;
}

float leaky_relu_grad(float x, float g, float a) {
    return (x > 0.0) ? g : (a * g);
}

float sigmoid_grad(float x, float g) {
    float s = 1.0 / (1.0 + exp(-x));
    return s * (1.0 - s) * g;
}

float tanh_grad(float x, float g) {
    float t = tanh(x);
    return (1.0 - t * t) * g;
}

float silu_grad(float x, float g) {
    float s = 1.0 / (1.0 + exp(-x));
    return g * (s + x * s * (1.0 - s));
}

float mish_grad(float x, float g) {
    float sp = log(1.0 + exp(x));
    float t = tanh(sp);
    float s = 1.0 - t * t;
    float cs = 1.0 / cosh(sp);
    return g * t + x * s * cs * (1.0 + exp(x)) / (1.0 + exp(x));
}

float elu_grad(float x, float g) {
    return (x > 0.0) ? g : (exp(x) * g);
}

float softplus_grad(float x, float g) {
    float s = 1.0 / (1.0 + exp(-x));
    return g * s;
}

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx >= uint(push_constant_1_0)) return;

    float x = data_in[idx];
    float g = grad_out[idx];
    float alpha = intBitsToFloat(push_constant_1_2);
    float grad = 0.0;

    // 激活类型编码与 CPU activate_type 枚举一致：
    // 0=RELU, 1=SIGMOID, 2=TANH, 3=LEAKY_RELU, 4=LINEAR, 5=SWISH(SiLU)
    int act_type = push_constant_1_1;
    if (act_type == 0) {
        grad = relu_grad(x, g);
    } else if (act_type == 1) {
        grad = sigmoid_grad(x, g);
    } else if (act_type == 2) {
        grad = tanh_grad(x, g);
    } else if (act_type == 3) {
        grad = leaky_relu_grad(x, g, alpha);
    } else if (act_type == 5) {
        grad = silu_grad(x, g);
    } else {
        // LINEAR(4) 或未知类型：梯度直通
        grad = g;
    }

    grad_in[idx] = grad;
}
)";

} // namespace AI::network::gpu::shaders
