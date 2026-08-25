#pragma once

namespace AI::network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Activation Forward — ReLU / LeakyReLU / SiLU / Sigmoid compute shader
// ═══════════════════════════════════════════════════════════════════════════
//
// binding: [0]=input/output（原地操作）
// push_constants: [0]=element_count, [1]=act_type（与 CPU activate_type 枚举一致）

inline const char* ACTIVATION_FORWARD_GL = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Data { float data[]; };

uniform int push_constant_1_0;  // element_count
uniform int push_constant_1_1;  // act_type：0=ReLU,1=Sigmoid,2=Tanh,3=LeakyReLU,5=SiLU

void main() {
    int idx = int(gl_GlobalInvocationID.x);
    if (idx >= push_constant_1_0) return;

    float x = data[idx];
    int act = push_constant_1_1;

    if (act == 0) {
        // 官方普通 ReLU：正半轴直通，无 6 上界（与 CPU activate.h 一致）
        data[idx] = max(x, 0.0);
    } else if (act == 1) {
        // Sigmoid
        data[idx] = 1.0 / (1.0 + exp(-x));
    } else if (act == 2) {
        // Tanh
        data[idx] = tanh(x);
    } else if (act == 3) {
        // LeakyReLU (alpha=0.01)
        data[idx] = x > 0.0 ? x : 0.01 * x;
    } else if (act == 5) {
        // SiLU = x * sigmoid(x)
        float s = 1.0 / (1.0 + exp(-x));
        data[idx] = x * s;
    }
}
)";

} // namespace AI::network::gpu::shaders
