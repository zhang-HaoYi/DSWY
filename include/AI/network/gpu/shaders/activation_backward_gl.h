#pragma once

namespace AI::network::gpu::shaders {

inline const char* ACTIVATION_BACKWARD_GL = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer GradOutput { float grad_out[]; };
layout(std430, binding = 2) buffer GradInput { float grad_in[]; };

uniform int element_count;
uniform int act_type;
uniform float alpha;

float relu_grad(float x, float g) {
    return (x > 0.0) ? g : 0.0;
}

float leaky_relu_grad(float x, float g) {
    return (x > 0.0) ? g : (alpha * g);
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

float swish_grad(float x, float g) {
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
    if (idx >= uint(element_count)) return;

    float x = data_in[idx];
    float g = grad_out[idx];
    float grad = 0.0;

    if (act_type == 0) {
        grad = relu_grad(x, g);
    } else if (act_type == 3) {
        grad = leaky_relu_grad(x, g);
    } else if (act_type == 6) {
        grad = sigmoid_grad(x, g);
    } else if (act_type == 2) {
        grad = tanh_grad(x, g);
    } else if (act_type == 7) {
        grad = silu_grad(x, g);
    } else if (act_type == 8) {
        grad = swish_grad(x, g);
    } else if (act_type == 9) {
        grad = mish_grad(x, g);
    } else if (act_type == 10) {
        grad = elu_grad(x, g);
    } else if (act_type == 11) {
        grad = softplus_grad(x, g);
    } else {
        grad = g;
    }

    grad_in[idx] = grad;
}
)";

} // namespace AI::network::gpu::shaders
