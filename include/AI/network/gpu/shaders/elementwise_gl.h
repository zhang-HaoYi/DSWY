#pragma once

namespace AI::network::gpu::shaders {

inline const char* ELEMENTWISE_ADD_GL = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer InputA { float data_a[]; };
layout(std430, binding = 1) buffer InputB { float data_b[]; };
layout(std430, binding = 2) buffer Output { float data_out[]; };

uniform int element_count;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(element_count)) {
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

uniform int element_count;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(element_count)) {
        data_out[idx] = data_a[idx] * data_b[idx];
    }
}
)";

} // namespace AI::network::gpu::shaders
