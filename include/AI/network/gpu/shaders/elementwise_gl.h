#pragma once

namespace AI::network::gpu::shaders {

// 【约束】uniform 必须命名为 push_constant_1_N，且全部为 int 类型
// 详见 shader_registry.h 头部注释

inline const char* ELEMENTWISE_ADD_GL = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer InputA { float data_a[]; };
layout(std430, binding = 1) buffer InputB { float data_b[]; };
layout(std430, binding = 2) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // element_count

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(push_constant_1_0)) {
        data_out[idx] = data_a[idx] + data_b[idx];
    }
}
)";

inline const char* ELEMENTWISE_MUL_GL = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer InputA { float data_a[]; };
layout(std430, binding = 1) buffer InputB { float data_b[]; };
layout(std430, binding = 2) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // element_count

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(push_constant_1_0)) {
        data_out[idx] = data_a[idx] * data_b[idx];
    }
}
)";

} // namespace AI::network::gpu::shaders
