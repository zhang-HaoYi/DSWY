// elementwise_shader.h - 逐元素运算计算着色器（GLSL）
//
// 职责：
// - 提供激活函数等逐元素 GPU 核的 GLSL 源码（首批 GLSL 先行，DX12 后补 HLSL）
// - 独立成文件，不写入弃用文件 rhi/compute_shader.h（见 GPU spec 1.5）
//
// 激活类型常量（push_constant[1]）：
//   0 = ReLU, 1 = Sigmoid, 2 = Tanh, 3 = LeakyReLU

#pragma once

#include <string>

namespace AI::neural_network::gpu::shaders {

// 激活函数逐元素计算着色器（GLSL 430）
inline const char* k_elementwise_activation_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input  { float x[]; };
layout(std430, binding = 1) buffer Output { float y[]; };

// 【约束】uniform必须命名为push_constant_1_N，全部为int类型（旧框架约束）
uniform int push_constant_1_0;  // n：元素总数
uniform int push_constant_1_1;  // act：激活类型 0=ReLU 1=Sigmoid 2=Tanh 3=LeakyReLU

void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i >= uint(push_constant_1_0)) return;
    float v = x[i];
    if (push_constant_1_1 == 0) {
        y[i] = v > 0.0 ? v : 0.0;
    } else if (push_constant_1_1 == 1) {
        y[i] = 1.0 / (1.0 + exp(-v));
    } else if (push_constant_1_1 == 2) {
        y[i] = tanh(v);
    } else {
        y[i] = v > 0.0 ? v : 0.01 * v;
    }
}
)";

} // namespace AI::neural_network::gpu::shaders