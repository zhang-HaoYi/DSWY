#pragma once

namespace AI::network::gpu::shaders {

inline const char* SPLIT_TENSOR_BY_CHANNELS_GL = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int total_elements;
uniform int channels;
uniform int elements_per_channel;
uniform int start_channel;
uniform int num_channels;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx >= uint(num_channels * elements_per_channel)) return;

    int local_c = int(idx) / elements_per_channel;
    int spatial = int(idx) % elements_per_channel;
    int src_c = start_channel + local_c;
    int src_idx = src_c * elements_per_channel + spatial;

    if (src_idx < total_elements) {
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

uniform int tile0_size;
uniform int tile1_size;
uniform int total_output;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx >= uint(total_output)) return;

    if (idx < uint(tile0_size)) {
        data_out[idx] = tile0[idx];
    } else if (idx < uint(tile0_size + tile1_size)) {
        data_out[idx] = tile1[idx - tile0_size];
    }
}
)";

inline const char* COPY_TENSOR_GL = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Src { float src[]; };
layout(std430, binding = 1) buffer Dst { float dst[]; };

uniform int element_count;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(element_count)) {
        dst[idx] = src[idx];
    }
}
)";

inline const char* FILL_ZERO_GL = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Data { float data[]; };

uniform int element_count;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(element_count)) {
        data[idx] = 0.0;
    }
}
)";

} // namespace AI::network::gpu::shaders
