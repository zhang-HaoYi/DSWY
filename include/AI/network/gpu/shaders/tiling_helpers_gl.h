#pragma once

namespace AI::network::gpu::shaders {

// 【约束】uniform 必须命名为 push_constant_1_N，且全部为 int 类型
// 详见 shader_registry.h 头部注释

inline const char* SPLIT_TENSOR_BY_CHANNELS_GL = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // total_elements
uniform int push_constant_1_1; // channels
uniform int push_constant_1_2; // elements_per_channel
uniform int push_constant_1_3; // start_channel
uniform int push_constant_1_4; // num_channels

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx >= uint(push_constant_1_4 * push_constant_1_2)) return;

    int local_c = int(idx) / push_constant_1_2;
    int spatial = int(idx) % push_constant_1_2;
    int src_c = push_constant_1_3 + local_c;
    int src_idx = src_c * push_constant_1_2 + spatial;

    if (src_idx < push_constant_1_0) {
        data_out[idx] = data_in[src_idx];
    }
}
)";

inline const char* CONCAT_TILES_GL = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Tile0 { float tile0[]; };
layout(std430, binding = 1) buffer Tile1 { float tile1[]; };
layout(std430, binding = 2) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // tile0_size
uniform int push_constant_1_1; // tile1_size
uniform int push_constant_1_2; // total_output

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx >= uint(push_constant_1_2)) return;

    if (idx < uint(push_constant_1_0)) {
        data_out[idx] = tile0[idx];
    } else if (idx < uint(push_constant_1_0 + push_constant_1_1)) {
        data_out[idx] = tile1[idx - push_constant_1_0];
    }
}
)";

inline const char* COPY_TENSOR_GL = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Src { float src[]; };
layout(std430, binding = 1) buffer Dst { float dst[]; };

uniform int push_constant_1_0; // element_count

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(push_constant_1_0)) {
        dst[idx] = src[idx];
    }
}
)";

inline const char* FILL_ZERO_GL = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Data { float data[]; };

uniform int push_constant_1_0; // element_count

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(push_constant_1_0)) {
        data[idx] = 0.0;
    }
}
)";

} // namespace AI::network::gpu::shaders
