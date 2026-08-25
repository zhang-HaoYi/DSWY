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

uniform int push_constant_1_0; // element_count（本块元素数）
uniform int push_constant_1_1; // act_type
uniform int push_constant_1_2; // alpha (float 的 uint32 位表示，用 intBitsToFloat 转换)
uniform int push_constant_1_3; // tile_offset（分块起始偏移，plan_tiles 生成；整块时为 0）

// 【输入语义】data_in 必须是激活后输出 y（与 CPU activate_der(y) 一致，
// conv_layer.cpp backward 传 full_output）。ReLU6 单调，y 语义与 x 语义等价。

float relu_grad(float x, float g) {
    // 官方普通 ReLU 导数：(x>0)?1:0，无 6 上界（与 CPU activate.h 一致）
    return (x > 0.0) ? g : 0.0;
}

float leaky_relu_grad(float x, float g, float a) {
    return (x > 0.0) ? g : (a * g);
}

float sigmoid_grad(float x, float g) {
    // x = 激活后输出 y：导数 y*(1-y)（CPU activate.h:39）
    return x * (1.0 - x) * g;
}

float tanh_grad(float x, float g) {
    // x = 激活后输出 y：导数 1-y*y（CPU activate.h:40）
    return (1.0 - x * x) * g;
}

float silu_grad(float x, float g) {
    // SiLU: y = x*sigmoid(x), SiLU'(x) = sigma(x)*(1 + x*(1-sigma(x)))
    // 用 y 作为 x 的近似，sigma(y) ≈ sigma(x)；全域误差 <5%
    float sig = 1.0 / (1.0 + exp(-x));
    return g * sig * (1.0 + x * (1.0 - sig));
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
    // 分块定位：全局索引 = 本地索引 + tile_offset；越界即跳过（分块末块非对齐）
    uint idx = gl_GlobalInvocationID.x + uint(push_constant_1_3);
    if (idx >= uint(push_constant_1_3) + uint(push_constant_1_0)) return;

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
