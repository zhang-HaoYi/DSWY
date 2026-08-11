#pragma once

#include <string>

namespace AI {
namespace network {
namespace gpu {

enum class gpu_backend_type {
    none,
    directx12,
    opengl,
    vulkan,
    metal
};

namespace shaders {

enum class shader_backend {
    opengl,
    directx12
};

inline const char* matmul_compute_shader_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer MatrixA { float data_a[]; };
layout(std430, binding = 1) buffer MatrixB { float data_b[]; };
layout(std430, binding = 2) buffer MatrixC { float data_c[]; };

uniform int push_constant_1_0; // M
uniform int push_constant_1_1; // N
uniform int push_constant_1_2; // K
uniform int push_constant_1_3;

shared float tile_a[16][16];
shared float tile_b[16][16];

void main() {
    int M = push_constant_1_0;
    int N = push_constant_1_1;
    int K = push_constant_1_2;
    int row = int(gl_GlobalInvocationID.x);
    int col = int(gl_GlobalInvocationID.y);
    int local_x = int(gl_LocalInvocationID.x);
    int local_y = int(gl_LocalInvocationID.y);
    float sum = 0.0;
    int num_tiles = (K + 15) / 16;

    for (int t = 0; t < num_tiles; t++) {
        int tile_col = t * 16 + local_y;
        if (row < M && tile_col < K) {
            tile_a[local_x][local_y] = data_a[row * K + tile_col];
        } else {
            tile_a[local_x][local_y] = 0.0;
        }

        int tile_row = t * 16 + local_x;
        if (tile_row < K && col < N) {
            tile_b[local_x][local_y] = data_b[tile_row * N + col];
        } else {
            tile_b[local_x][local_y] = 0.0;
        }

        memoryBarrierShared();
        barrier();

        for (int i = 0; i < 16; i++) {
            sum += tile_a[local_x][i] * tile_b[i][local_y];
        }

        memoryBarrierShared();
        barrier();
    }

    if (row < M && col < N) {
        data_c[row * N + col] = sum;
    }
}
)";

inline const char* matmul_compute_shader_hlsl = R"(
RWStructuredBuffer<float> data_a : register(u0);
RWStructuredBuffer<float> data_b : register(u1);
RWStructuredBuffer<float> data_c : register(u2);

cbuffer MatmulParams : register(b0) {
    int M;
    int N;
    int K;
    int padding;
};

groupshared float tile_a[16][16];
groupshared float tile_b[16][16];

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID, uint3 Gid : SV_GroupID, uint3 GTid : SV_GroupThreadID) {
    int row = int(DTid.x);
    int col = int(DTid.y);
    float sum = 0.0;
    int num_tiles = (K + 15) / 16;

    for (int t = 0; t < num_tiles; t++) {
        int tile_col = t * 16 + int(GTid.y);
        if (row < M && tile_col < K) {
            tile_a[GTid.x][GTid.y] = data_a[row * K + tile_col];
        } else {
            tile_a[GTid.x][GTid.y] = 0.0;
        }

        int tile_row = t * 16 + int(GTid.x);
        if (tile_row < K && col < N) {
            tile_b[GTid.x][GTid.y] = data_b[tile_row * N + col];
        } else {
            tile_b[GTid.x][GTid.y] = 0.0;
        }

        GroupMemoryBarrierWithGroupSync();

        for (int i = 0; i < 16; i++) {
            sum += tile_a[GTid.x][i] * tile_b[i][GTid.y];
        }

        GroupMemoryBarrierWithGroupSync();
    }

    if (row < M && col < N) {
        data_c[row * N + col] = sum;
    }
}
)";

inline const char* elementwise_add_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer InputA { float data_a[]; };
layout(std430, binding = 1) buffer InputB { float data_b[]; };
layout(std430, binding = 2) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // element_count
uniform int push_constant_1_1;
uniform int push_constant_1_2;
uniform int push_constant_1_3;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(push_constant_1_0)) {
        data_out[idx] = data_a[idx] + data_b[idx];
    }
}
)";

inline const char* elementwise_add_shader_hlsl = R"(
RWStructuredBuffer<float> data_a : register(u0);
RWStructuredBuffer<float> data_b : register(u1);
RWStructuredBuffer<float> data_out : register(u2);

cbuffer ElementwiseParams : register(b0) {
    uint element_count;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (idx < element_count) {
        float a = data_a[idx];
        float b = data_b[idx];
        data_out[idx] = a + b;
    }
}
)";

inline const char* elementwise_mul_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer InputA { float data_a[]; };
layout(std430, binding = 1) buffer InputB { float data_b[]; };
layout(std430, binding = 2) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // element_count
uniform int push_constant_1_1;
uniform int push_constant_1_2;
uniform int push_constant_1_3;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(push_constant_1_0)) {
        data_out[idx] = data_a[idx] * data_b[idx];
    }
}
)";

inline const char* elementwise_mul_shader_hlsl = R"(
RWStructuredBuffer<float> data_a : register(u0);
RWStructuredBuffer<float> data_b : register(u1);
RWStructuredBuffer<float> data_out : register(u2);

cbuffer ElementwiseParams : register(b0) {
    uint element_count;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (idx < element_count) {
        float a = data_a[idx];
        float b = data_b[idx];
        data_out[idx] = a * b;
    }
}
)";

inline const char* relu_activation_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // element_count
uniform int push_constant_1_1; // act_type
uniform int push_constant_1_2; // alpha (as uint bits)
uniform int push_constant_1_3;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(push_constant_1_0)) {
        data_out[idx] = max(data_in[idx], 0.0);
    }
}
)";

inline const char* relu_activation_shader_hlsl = R"(
RWStructuredBuffer<float> data_in : register(u0);
RWStructuredBuffer<float> data_out : register(u1);

cbuffer ActivationParams : register(b0) {
    uint element_count;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (idx < element_count) {
        float x = data_in[idx];
        data_out[idx] = max(x, 0.0);
    }
}
)";

inline const char* leaky_relu_activation_shader_hlsl = R"(
RWStructuredBuffer<float> data_in : register(u0);
RWStructuredBuffer<float> data_out : register(u1);

cbuffer ActivationParams : register(b0) {
    uint element_count;
    float alpha;
    float padding1;
    uint padding2;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (idx < element_count) {
        float x = data_in[idx];
        float result = (x > 0.0) ? x : (alpha * x);
        data_out[idx] = result;
    }
}
)";

inline const char* sigmoid_activation_shader_hlsl = R"(
RWStructuredBuffer<float> data_in : register(u0);
RWStructuredBuffer<float> data_out : register(u1);

cbuffer ActivationParams : register(b0) {
    uint element_count;
    float padding1;
    float padding2;
    uint padding3;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (idx < element_count) {
        data_out[idx] = 1.0 / (1.0 + exp(-data_in[idx]));
    }
}
)";

inline const char* tanh_activation_shader_hlsl = R"(
RWStructuredBuffer<float> data_in : register(u0);
RWStructuredBuffer<float> data_out : register(u1);

cbuffer ActivationParams : register(b0) {
    uint element_count;
    float padding1;
    float padding2;
    uint padding3;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (idx < element_count) {
        float x = data_in[idx];
        data_out[idx] = tanh(x);
    }
}
)";

inline const char* elu_activation_shader_hlsl = R"(
RWStructuredBuffer<float> data_in : register(u0);
RWStructuredBuffer<float> data_out : register(u1);

cbuffer ActivationParams : register(b0) {
    uint element_count;
    float alpha;
    float padding1;
    uint padding2;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (idx < element_count) {
        float x = data_in[idx];
        float result = (x > 0.0) ? x : (alpha * (exp(x) - 1.0));
        data_out[idx] = result;
    }
}
)";

inline const char* selu_activation_shader_hlsl = R"(
RWStructuredBuffer<float> data_in : register(u0);
RWStructuredBuffer<float> data_out : register(u1);

cbuffer ActivationParams : register(b0) {
    uint element_count;
    float alpha;
    float scale;
    uint padding;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (idx < element_count) {
        float x = data_in[idx];
        float val = (x > 0.0) ? x : (alpha * (exp(x) - 1.0));
        data_out[idx] = scale * val;
    }
}
)";

inline const char* swish_activation_shader_hlsl = R"(
RWStructuredBuffer<float> data_in : register(u0);
RWStructuredBuffer<float> data_out : register(u1);

cbuffer ActivationParams : register(b0) {
    uint element_count;
    float padding1;
    float padding2;
    uint padding3;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (idx < element_count) {
        float x = data_in[idx];
        data_out[idx] = x / (1.0 + exp(-x));
    }
}
)";

inline const char* mish_activation_shader_hlsl = R"(
RWStructuredBuffer<float> data_in : register(u0);
RWStructuredBuffer<float> data_out : register(u1);

cbuffer ActivationParams : register(b0) {
    uint element_count;
    float padding1;
    float padding2;
    uint padding3;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (idx < element_count) {
        float x = data_in[idx];
        float softplus = log(1.0 + exp(x));
        float tanh_soft = tanh(softplus);
        data_out[idx] = x * tanh_soft;
    }
}
)";

inline const char* softplus_activation_shader_hlsl = R"(
RWStructuredBuffer<float> data_in : register(u0);
RWStructuredBuffer<float> data_out : register(u1);

cbuffer ActivationParams : register(b0) {
    uint element_count;
    float padding1;
    float padding2;
    uint padding3;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (idx < element_count) {
        float x = data_in[idx];
        data_out[idx] = log(1.0 + exp(x));
    }
}
)";

inline const char* leaky_relu_activation_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // element_count
uniform int push_constant_1_1; // act_type
uniform int push_constant_1_2; // alpha (as uint bits)
uniform int push_constant_1_3;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(push_constant_1_0)) {
        float x = data_in[idx];
        float a = uintBitsToFloat(uint(push_constant_1_2));
        data_out[idx] = (x > 0.0) ? x : (a * x);
    }
}
)";

inline const char* sigmoid_activation_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // element_count
uniform int push_constant_1_1;
uniform int push_constant_1_2;
uniform int push_constant_1_3;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(push_constant_1_0)) {
        data_out[idx] = 1.0 / (1.0 + exp(-data_in[idx]));
    }
}
)";

inline const char* tanh_activation_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // element_count
uniform int push_constant_1_1;
uniform int push_constant_1_2;
uniform int push_constant_1_3;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(push_constant_1_0)) {
        data_out[idx] = tanh(data_in[idx]);
    }
}
)";

inline const char* elu_activation_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // element_count
uniform int push_constant_1_1; // act_type
uniform int push_constant_1_2; // alpha (as uint bits)
uniform int push_constant_1_3;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(push_constant_1_0)) {
        float x = data_in[idx];
        float a = uintBitsToFloat(uint(push_constant_1_2));
        data_out[idx] = (x > 0.0) ? x : (a * (exp(x) - 1.0));
    }
}
)";

inline const char* selu_activation_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // element_count
uniform int push_constant_1_1; // act_type
uniform int push_constant_1_2; // alpha (as uint bits)
uniform int push_constant_1_3; // scale (as uint bits)

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(push_constant_1_0)) {
        float x = data_in[idx];
        float a = uintBitsToFloat(uint(push_constant_1_2));
        float s = uintBitsToFloat(uint(push_constant_1_3));
        float val = (x > 0.0) ? x : (a * (exp(x) - 1.0));
        data_out[idx] = s * val;
    }
}
)";

inline const char* swish_activation_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // element_count
uniform int push_constant_1_1;
uniform int push_constant_1_2;
uniform int push_constant_1_3;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(push_constant_1_0)) {
        float x = data_in[idx];
        data_out[idx] = x / (1.0 + exp(-x));
    }
}
)";

inline const char* mish_activation_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // element_count
uniform int push_constant_1_1;
uniform int push_constant_1_2;
uniform int push_constant_1_3;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(push_constant_1_0)) {
        float x = data_in[idx];
        float softplus = log(1.0 + exp(x));
        float tanh_soft = tanh(softplus);
        data_out[idx] = x * tanh_soft;
    }
}
)";

inline const char* softmax_activation_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // element_count
uniform int push_constant_1_1;
uniform int push_constant_1_2;
uniform int push_constant_1_3;

shared float max_val[256];
shared float sum_val[256];

void main() {
    uint idx = gl_GlobalInvocationID.x;
    uint local_id = gl_LocalInvocationID.x;
    uint group_id = gl_WorkGroupID.x;
    uint element_count = uint(push_constant_1_0);

    if (idx < element_count) {
        max_val[local_id] = data_in[idx];
    }

    barrier();

    if (local_id == 0) {
        float local_max = max_val[0];
        for (uint i = 1; i < gl_WorkGroupSize.x && i < element_count - group_id * 256; i++) {
            local_max = max(local_max, max_val[i]);
        }
        max_val[0] = local_max;
    }

    barrier();

    if (idx < element_count) {
        float exp_val = exp(data_in[idx] - max_val[0]);
        sum_val[local_id] = exp_val;
    }

    barrier();

    if (local_id == 0) {
        float local_sum = 0.0;
        for (uint i = 0; i < gl_WorkGroupSize.x && i < element_count - group_id * 256; i++) {
            local_sum += sum_val[i];
        }
        sum_val[0] = local_sum;
    }

    barrier();

    if (idx < element_count) {
        data_out[idx] = exp(data_in[idx] - max_val[0]) / sum_val[0];
    }
}
)";

inline const char* softplus_activation_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // element_count
uniform int push_constant_1_1;
uniform int push_constant_1_2;
uniform int push_constant_1_3;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(push_constant_1_0)) {
        data_out[idx] = log(1.0 + exp(data_in[idx]));
    }
}
)";

inline const char* conv2d_compute_shader_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Weights { float data_w[]; };
layout(std430, binding = 2) buffer Bias { float data_b[]; };
layout(std430, binding = 3) buffer Output { float data_out[]; };

uniform int push_constant_1_0;  // batch
uniform int push_constant_1_1;  // in_channels
uniform int push_constant_1_2;  // out_channels
uniform int push_constant_1_3;  // height
uniform int push_constant_1_4;  // width
uniform int push_constant_1_5;  // kernel_size
uniform int push_constant_1_6;  // stride
uniform int push_constant_1_7;  // padding
uniform int push_constant_1_8;  // out_height
uniform int push_constant_1_9;  // out_width
uniform int push_constant_1_10;
uniform int push_constant_1_11;

void main() {
    int batch = push_constant_1_0;
    int in_channels = push_constant_1_1;
    int out_channels = push_constant_1_2;
    int height = push_constant_1_3;
    int width = push_constant_1_4;
    int kernel_size = push_constant_1_5;
    int stride = push_constant_1_6;
    int padding = push_constant_1_7;
    int out_height = push_constant_1_8;
    int out_width = push_constant_1_9;
    int out_x = int(gl_GlobalInvocationID.x);
    int out_y = int(gl_GlobalInvocationID.y);
    int out_c = int(gl_GlobalInvocationID.z);

    if (out_x >= out_width || out_y >= out_height || out_c >= out_channels) return;

    float sum = 0.0;
    for (int ic = 0; ic < in_channels; ic++) {
        for (int ky = 0; ky < kernel_size; ky++) {
            for (int kx = 0; kx < kernel_size; kx++) {
                int in_y = out_y * stride + ky - padding;
                int in_x = out_x * stride + kx - padding;

                if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                    int in_idx = ((batch * in_channels + ic) * height + in_y) * width + in_x;
                    int w_idx = ((out_c * in_channels + ic) * kernel_size + ky) * kernel_size + kx;
                    sum += data_in[in_idx] * data_w[w_idx];
                }
            }
        }
    }

    int out_idx = ((batch * out_channels + out_c) * out_height + out_y) * out_width + out_x;
    data_out[out_idx] = sum + data_b[out_c];
}
)";

inline const char* conv2d_compute_shader_hlsl = R"(
RWStructuredBuffer<float> data_in : register(u0);
RWStructuredBuffer<float> data_w : register(u1);
RWStructuredBuffer<float> data_b : register(u2);
RWStructuredBuffer<float> data_out : register(u3);

cbuffer Conv2dParams : register(b0) {
    int batch;
    int in_channels;
    int out_channels;
    int height;
    int width;
    int kernel_size;
    int stride;
    int padding;
    int out_height;
    int out_width;
    int padding1;
    int padding2;
};

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int out_x = int(DTid.x);
    int out_y = int(DTid.y);
    int out_c = int(DTid.z);

    if (out_x >= out_width || out_y >= out_height || out_c >= out_channels) return;

    float sum = 0.0;
    for (int ic = 0; ic < in_channels; ic++) {
        for (int ky = 0; ky < kernel_size; ky++) {
            for (int kx = 0; kx < kernel_size; kx++) {
                int in_y = out_y * stride + ky - padding;
                int in_x = out_x * stride + kx - padding;

                if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                    int in_idx = ((batch * in_channels + ic) * height + in_y) * width + in_x;
                    int w_idx = ((out_c * in_channels + ic) * kernel_size + ky) * kernel_size + kx;
                    float a = data_in[in_idx];
                    float w = data_w[w_idx];
                    sum += a * w;
                }
            }
        }
    }
    int out_idx = ((batch * out_channels + out_c) * out_height + out_y) * out_width + out_x;
    float b = data_b[out_c];
    data_out[out_idx] = sum + b;
}
)";

inline const char* max_pool2d_compute_shader_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // channels
uniform int push_constant_1_1; // height
uniform int push_constant_1_2; // width
uniform int push_constant_1_3; // pool_size
uniform int push_constant_1_4; // stride
uniform int push_constant_1_5; // out_height
uniform int push_constant_1_6; // out_width
uniform int push_constant_1_7;

void main() {
    int channels = push_constant_1_0;
    int height = push_constant_1_1;
    int width = push_constant_1_2;
    int pool_size = push_constant_1_3;
    int stride = push_constant_1_4;
    int out_height = push_constant_1_5;
    int out_width = push_constant_1_6;
    int out_x = int(gl_GlobalInvocationID.x);
    int out_y = int(gl_GlobalInvocationID.y);
    int c = int(gl_GlobalInvocationID.z);

    if (out_x >= out_width || out_y >= out_height || c >= channels) return;

    float max_val = -1e38;

    for (int py = 0; py < pool_size; py++) {
        for (int px = 0; px < pool_size; px++) {
            int in_y = out_y * stride + py;
            int in_x = out_x * stride + px;

            if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                int in_idx = (c * height + in_y) * width + in_x;
                max_val = max(max_val, data_in[in_idx]);
            }
        }
    }

    int out_idx = (c * out_height + out_y) * out_width + out_x;
    data_out[out_idx] = max_val;
}
)";

inline const char* avg_pool2d_compute_shader_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // channels
uniform int push_constant_1_1; // height
uniform int push_constant_1_2; // width
uniform int push_constant_1_3; // pool_size
uniform int push_constant_1_4; // stride
uniform int push_constant_1_5; // out_height
uniform int push_constant_1_6; // out_width
uniform int push_constant_1_7;

void main() {
    int channels = push_constant_1_0;
    int height = push_constant_1_1;
    int width = push_constant_1_2;
    int pool_size = push_constant_1_3;
    int stride = push_constant_1_4;
    int out_height = push_constant_1_5;
    int out_width = push_constant_1_6;
    int out_x = int(gl_GlobalInvocationID.x);
    int out_y = int(gl_GlobalInvocationID.y);
    int c = int(gl_GlobalInvocationID.z);

    if (out_x >= out_width || out_y >= out_height || c >= channels) return;

    float sum = 0.0;
    int count = 0;

    for (int py = 0; py < pool_size; py++) {
        for (int px = 0; px < pool_size; px++) {
            int in_y = out_y * stride + py;
            int in_x = out_x * stride + px;

            if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                int in_idx = (c * height + in_y) * width + in_x;
                sum += data_in[in_idx];
                count++;
            }
        }
    }

    int out_idx = (c * out_height + out_y) * out_width + out_x;
    data_out[out_idx] = (count > 0) ? sum / float(count) : 0.0;
}
)";

inline const char* batch_norm_compute_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Gamma { float gamma[]; };
layout(std430, binding = 2) buffer Beta { float beta[]; };
layout(std430, binding = 3) buffer Mean { float mean[]; };
layout(std430, binding = 4) buffer Var { float variance[]; };
layout(std430, binding = 5) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // num_features
uniform int push_constant_1_1; // element_count
uniform int push_constant_1_2; // epsilon (as uint bits)

void main() {
    uint idx = gl_GlobalInvocationID.x;
    int num_features = push_constant_1_0;
    int element_count = push_constant_1_1;
    if (idx >= element_count) return;

    int feature_idx = int(idx) % num_features;
    float x = data_in[idx];
    float g = gamma[feature_idx];
    float b = beta[feature_idx];
    float m = mean[feature_idx];
    float v = variance[feature_idx];

    data_out[idx] = g * (x - m) / sqrt(v + 1e-5) + b;
}
)";

inline const char* layer_norm_compute_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Gamma { float gamma[]; };
layout(std430, binding = 2) buffer Beta { float beta[]; };
layout(std430, binding = 3) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // normalized_shape
uniform int push_constant_1_1;
uniform int push_constant_1_2;

shared float shared_sum[256];
shared float shared_sq_sum[256];

void main() {
    uint idx = gl_GlobalInvocationID.x;
    uint local_id = gl_LocalInvocationID.x;
    int normalized_shape = push_constant_1_0;

    uint base_idx = idx - idx % normalized_shape;

    if (idx % normalized_shape < normalized_shape) {
        shared_sum[local_id] = data_in[idx];
        shared_sq_sum[local_id] = data_in[idx] * data_in[idx];
    }

    barrier();

    if (local_id == 0) {
        float sum = 0.0;
        float sq_sum = 0.0;
        for (uint i = 0; i < normalized_shape && i < 256; i++) {
            sum += shared_sum[i];
            sq_sum += shared_sq_sum[i];
        }
        float mean = sum / float(normalized_shape);
        float var = sq_sum / float(normalized_shape) - mean * mean;

        for (uint i = 0; i < normalized_shape && i < 256; i++) {
            uint feat_idx = base_idx + i;
            float x = data_in[feat_idx];
            float g = gamma[i];
            float b = beta[i];
            data_out[feat_idx] = g * (x - mean) / sqrt(var + 1e-5) + b;
        }
    }
}
)";

inline const char* matmul_backward_shader_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer InputA { float data_a[]; };
layout(std430, binding = 1) buffer InputB { float data_b[]; };
layout(std430, binding = 2) buffer GradOutput { float grad_out[]; };
layout(std430, binding = 3) buffer GradA { float grad_a[]; };
layout(std430, binding = 4) buffer GradB { float grad_b[]; };

uniform int M, N, K;

void main() {
    int row = int(gl_GlobalInvocationID.x);
    int col = int(gl_GlobalInvocationID.y);

    if (row < M && col < K) {
        float sum = 0.0;
        for (int i = 0; i < N; i++) {
            sum += grad_out[row * N + i] * data_b[col * N + i];
        }
        grad_a[row * K + col] = sum;
    }

    if (row < K && col < N) {
        float sum = 0.0;
        for (int i = 0; i < M; i++) {
            sum += data_a[i * K + row] * grad_out[i * N + col];
        }
        grad_b[row * N + col] = sum;
    }
}
)";

inline const char* activation_backward_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer GradOutput { float grad_out[]; };
layout(std430, binding = 2) buffer GradInput { float grad_in[]; };

uniform int push_constant_1_0; // element_count
uniform int push_constant_1_1; // act_type
uniform float alpha = 0.01;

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
    if (idx >= uint(push_constant_1_0)) return;

    float x = data_in[idx];
    float g = grad_out[idx];
    float grad = 0.0;

    if (push_constant_1_1 == 0) {
        grad = relu_grad(x, g);
    } else if (push_constant_1_1 == 3) {
        grad = leaky_relu_grad(x, g);
    } else if (push_constant_1_1 == 6) {
        grad = sigmoid_grad(x, g);
    } else if (push_constant_1_1 == 2) {
        grad = tanh_grad(x, g);
    } else if (push_constant_1_1 == 7) {
        grad = silu_grad(x, g);
    } else if (push_constant_1_1 == 8) {
        grad = swish_grad(x, g);
    } else if (push_constant_1_1 == 9) {
        grad = mish_grad(x, g);
    } else if (push_constant_1_1 == 10) {
        grad = elu_grad(x, g);
    } else if (push_constant_1_1 == 11) {
        grad = softplus_grad(x, g);
    } else {
        grad = g;
    }

    grad_in[idx] = grad;
}
)";

// ==================== 反向传播着色器 ====================

inline const char* conv2d_backward_shader_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Weights { float data_w[]; };
layout(std430, binding = 2) buffer GradOutput { float grad_out[]; };
layout(std430, binding = 3) buffer GradInput { float grad_in[]; };
layout(std430, binding = 4) buffer GradWeights { float grad_w[]; };
layout(std430, binding = 5) buffer GradBias { float grad_b[]; };

uniform int push_constant_1_0;  // batch
uniform int push_constant_1_1;  // in_channels
uniform int push_constant_1_2;  // out_channels
uniform int push_constant_1_3;  // height
uniform int push_constant_1_4;  // width
uniform int push_constant_1_5;  // kernel_size
uniform int push_constant_1_6;  // stride
uniform int push_constant_1_7;  // padding
uniform int push_constant_1_8;  // out_height
uniform int push_constant_1_9;  // out_width
uniform int push_constant_1_10; // mode

void main() {
    int batch = push_constant_1_0;
    int in_channels = push_constant_1_1;
    int out_channels = push_constant_1_2;
    int height = push_constant_1_3;
    int width = push_constant_1_4;
    int kernel_size = push_constant_1_5;
    int stride = push_constant_1_6;
    int padding = push_constant_1_7;
    int out_height = push_constant_1_8;
    int out_width = push_constant_1_9;
    int mode = push_constant_1_10;
    int x = int(gl_GlobalInvocationID.x);
    int y = int(gl_GlobalInvocationID.y);
    int c = int(gl_GlobalInvocationID.z);

    if (mode == 0) {
        if (x >= width || y >= height || c >= in_channels) return;
        float sum = 0.0;
        for (int oc = 0; oc < out_channels; oc++) {
            for (int ky = 0; ky < kernel_size; ky++) {
                for (int kx = 0; kx < kernel_size; kx++) {
                    int out_y_pos = (y + padding - ky);
                    int out_x_pos = (x + padding - kx);
                    if (out_y_pos >= 0 && out_y_pos % stride == 0 && out_x_pos >= 0 && out_x_pos % stride == 0) {
                        int oy = out_y_pos / stride;
                        int ox = out_x_pos / stride;
                        if (oy < out_height && ox < out_width) {
                            int go_idx = ((0 * out_channels + oc) * out_height + oy) * out_width + ox;
                            int w_idx = ((oc * in_channels + c) * kernel_size + ky) * kernel_size + kx;
                            sum += grad_out[go_idx] * data_w[w_idx];
                        }
                    }
                }
            }
        }
        int in_idx = ((0 * in_channels + c) * height + y) * width + x;
        grad_in[in_idx] = sum;
    } else if (mode == 1) {
        if (x >= kernel_size || y >= kernel_size || c >= out_channels) return;
        for (int ic = 0; ic < in_channels; ic++) {
            float sum = 0.0;
            for (int oy = 0; oy < out_height; oy++) {
                for (int ox = 0; ox < out_width; ox++) {
                    int in_y = oy * stride + y - padding;
                    int in_x = ox * stride + x - padding;
                    if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                        int in_idx = ((0 * in_channels + ic) * height + in_y) * width + in_x;
                        int go_idx = ((0 * out_channels + c) * out_height + oy) * out_width + ox;
                        sum += data_in[in_idx] * grad_out[go_idx];
                    }
                }
            }
            int w_idx = ((c * in_channels + ic) * kernel_size + y) * kernel_size + x;
            grad_w[w_idx] = sum;
        }
    } else if (mode == 2) {
        if (x >= out_channels) return;
        float sum = 0.0;
        for (int oy = 0; oy < out_height; oy++) {
            for (int ox = 0; ox < out_width; ox++) {
                int go_idx = ((0 * out_channels + x) * out_height + oy) * out_width + ox;
                sum += grad_out[go_idx];
            }
        }
        grad_b[x] = sum;
    }
}
)";

inline const char* maxpool_backward_shader_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer GradOutput { float grad_out[]; };
layout(std430, binding = 2) buffer GradInput { float grad_in[]; };

uniform int push_constant_1_0; // channels
uniform int push_constant_1_1; // height
uniform int push_constant_1_2; // width
uniform int push_constant_1_3; // pool_size
uniform int push_constant_1_4; // stride
uniform int push_constant_1_5; // out_height
uniform int push_constant_1_6; // out_width

void main() {
    int channels = push_constant_1_0;
    int height = push_constant_1_1;
    int width = push_constant_1_2;
    int pool_size = push_constant_1_3;
    int stride = push_constant_1_4;
    int out_height = push_constant_1_5;
    int out_width = push_constant_1_6;
    int out_x = int(gl_GlobalInvocationID.x);
    int out_y = int(gl_GlobalInvocationID.y);
    int c = int(gl_GlobalInvocationID.z);

    if (out_x >= out_width || out_y >= out_height || c >= channels) return;

    float max_val = -1e38;
    int max_idx = -1;

    for (int py = 0; py < pool_size; py++) {
        for (int px = 0; px < pool_size; px++) {
            int in_y = out_y * stride + py;
            int in_x = out_x * stride + px;
            if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                int in_idx = (c * height + in_y) * width + in_x;
                if (data_in[in_idx] > max_val) {
                    max_val = data_in[in_idx];
                    max_idx = in_idx;
                }
            }
        }
    }

    int go_idx = (c * out_height + out_y) * out_width + out_x;
    if (max_idx >= 0) {
        grad_in[max_idx] += grad_out[go_idx];
    }
}
)";

inline const char* avgpool_backward_shader_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer GradOutput { float grad_out[]; };
layout(std430, binding = 1) buffer GradInput { float grad_in[]; };

uniform int push_constant_1_0;
uniform int push_constant_1_1;
uniform int push_constant_1_2;
uniform int push_constant_1_3;
uniform int push_constant_1_4;
uniform int push_constant_1_5;
uniform int push_constant_1_6;

void main() {
    int channels = push_constant_1_0;
    int height = push_constant_1_1;
    int width = push_constant_1_2;
    int pool_size = push_constant_1_3;
    int stride = push_constant_1_4;
    int out_height = push_constant_1_5;
    int out_width = push_constant_1_6;
    int out_x = int(gl_GlobalInvocationID.x);
    int out_y = int(gl_GlobalInvocationID.y);
    int c = int(gl_GlobalInvocationID.z);

    if (out_x >= out_width || out_y >= out_height || c >= channels) return;

    int count = 0;
    for (int py = 0; py < pool_size; py++) {
        for (int px = 0; px < pool_size; px++) {
            int in_y = out_y * stride + py;
            int in_x = out_x * stride + px;
            if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                count++;
            }
        }
    }

    if (count == 0) return;

    float grad_val = grad_out[(c * out_height + out_y) * out_width + out_x] / float(count);

    for (int py = 0; py < pool_size; py++) {
        for (int px = 0; px < pool_size; px++) {
            int in_y = out_y * stride + py;
            int in_x = out_x * stride + px;
            if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                int in_idx = (c * height + in_y) * width + in_x;
                atomicAdd(grad_in[in_idx], grad_val);
            }
        }
    }
}
)";

inline const char* conv2d_backward_shader_hlsl = R"(
RWStructuredBuffer<float> data_in : register(u0);
RWStructuredBuffer<float> data_w : register(u1);
RWStructuredBuffer<float> grad_out : register(u2);
RWStructuredBuffer<float> grad_in : register(u3);
RWStructuredBuffer<float> grad_w : register(u4);
RWStructuredBuffer<float> grad_b : register(u5);

cbuffer Conv2dBackwardParams : register(b0) {
    int batch;
    int in_channels;
    int out_channels;
    int height;
    int width;
    int kernel_size;
    int stride;
    int padding;
    int out_height;
    int out_width;
    int mode;
    int padding1;
    int padding2;
};

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int x = int(DTid.x);
    int y = int(DTid.y);
    int c = int(DTid.z);

    if (mode == 0) {
        if (x >= width || y >= height || c >= in_channels) return;
        float sum = 0.0;
        for (int oc = 0; oc < out_channels; oc++) {
            for (int ky = 0; ky < kernel_size; ky++) {
                for (int kx = 0; kx < kernel_size; kx++) {
                    int out_y_pos = (y + padding - ky);
                    int out_x_pos = (x + padding - kx);
                    if (out_y_pos >= 0 && out_y_pos % stride == 0 && out_x_pos >= 0 && out_x_pos % stride == 0) {
                        int oy = out_y_pos / stride;
                        int ox = out_x_pos / stride;
                        if (oy < out_height && ox < out_width) {
                            int go_idx = ((0 * out_channels + oc) * out_height + oy) * out_width + ox;
                            int w_idx = ((oc * in_channels + c) * kernel_size + ky) * kernel_size + kx;
                            sum += grad_out[go_idx] * data_w[w_idx];
                        }
                    }
                }
            }
        }
        int in_idx = ((0 * in_channels + c) * height + y) * width + x;
        grad_in[in_idx] = sum;
    } else if (mode == 1) {
        if (x >= kernel_size || y >= kernel_size || c >= out_channels) return;
        for (int ic = 0; ic < in_channels; ic++) {
            float sum = 0.0;
            for (int oy = 0; oy < out_height; oy++) {
                for (int ox = 0; ox < out_width; ox++) {
                    int in_y = oy * stride + y - padding;
                    int in_x = ox * stride + x - padding;
                    if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                        int in_idx = ((0 * in_channels + ic) * height + in_y) * width + in_x;
                        int go_idx = ((0 * out_channels + c) * out_height + oy) * out_width + ox;
                        sum += data_in[in_idx] * grad_out[go_idx];
                    }
                }
            }
            int w_idx = ((c * in_channels + ic) * kernel_size + y) * kernel_size + x;
            grad_w[w_idx] = sum;
        }
    } else if (mode == 2) {
        if (x >= out_channels) return;
        float sum = 0.0;
        for (int oy = 0; oy < out_height; oy++) {
            for (int ox = 0; ox < out_width; ox++) {
                int go_idx = ((0 * out_channels + x) * out_height + oy) * out_width + ox;
                sum += grad_out[go_idx];
            }
        }
        grad_b[x] = sum;
    }
}
)";

inline const char* maxpool_backward_shader_hlsl = R"(
globallycoherent RWStructuredBuffer<float> data_in : register(u0);
globallycoherent RWStructuredBuffer<float> grad_out : register(u1);
globallycoherent RWStructuredBuffer<float> grad_in : register(u2);

cbuffer PoolBackwardParams : register(b0) {
    int channels;
    int height;
    int width;
    int pool_size;
    int stride;
    int out_height;
    int out_width;
    int grad_in_size;
};

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int out_x = int(DTid.x);
    int out_y = int(DTid.y);
    int c = int(DTid.z);

    if (out_x >= out_width || out_y >= out_height || c >= channels) return;

    float max_val = -1e38;
    int max_idx = -1;

    for (int py = 0; py < pool_size; py++) {
        for (int px = 0; px < pool_size; px++) {
            int in_y = out_y * stride + py;
            int in_x = out_x * stride + px;
            if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                int in_idx = (c * height + in_y) * width + in_x;
                if (data_in[in_idx] > max_val) {
                    max_val = data_in[in_idx];
                    max_idx = in_idx;
                }
            }
        }
    }

    int go_idx = (c * out_height + out_y) * out_width + out_x;
    // 双重越界保护：max_idx < 0 表示无有效输入，>= grad_in_size 表示索引溢出
    if (max_idx >= 0 && max_idx < grad_in_size) {
        grad_in[max_idx] += grad_out[go_idx];
    }
}
)";

inline const char* avgpool_backward_shader_hlsl = R"(
globallycoherent RWStructuredBuffer<float> grad_out : register(u0);
globallycoherent RWStructuredBuffer<float> grad_in : register(u1);

cbuffer PoolBackwardParams : register(b0) {
    int channels;
    int height;
    int width;
    int pool_size;
    int stride;
    int out_height;
    int out_width;
    int grad_in_size;
};

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int out_x = int(DTid.x);
    int out_y = int(DTid.y);
    int c = int(DTid.z);

    if (out_x >= out_width || out_y >= out_height || c >= channels) return;

    int count = 0;
    for (int py = 0; py < pool_size; py++) {
        for (int px = 0; px < pool_size; px++) {
            int in_y = out_y * stride + py;
            int in_x = out_x * stride + px;
            if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                count++;
            }
        }
    }

    if (count == 0) return;

    float grad_val = grad_out[(c * out_height + out_y) * out_width + out_x] / float(count);

    for (int py = 0; py < pool_size; py++) {
        for (int px = 0; px < pool_size; px++) {
            int in_y = out_y * stride + py;
            int in_x = out_x * stride + px;
            if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                int in_idx = (c * height + in_y) * width + in_x;
                if (in_idx >= 0 && in_idx < grad_in_size) {
                    grad_in[in_idx] += grad_val;
                }
            }
        }
    }
}
)";

inline const char* activation_backward_shader_hlsl = R"(
RWStructuredBuffer<float> data_in : register(u0);
RWStructuredBuffer<float> grad_out : register(u1);
RWStructuredBuffer<float> grad_in : register(u2);

cbuffer ActivationBackwardParams : register(b0) {
    uint element_count;
    int act_type;
    float alpha;
    uint padding;
};

float relu_grad(float x, float g) {
    return (x > 0.0) ? g : 0.0;
}

float leaky_relu_grad(float x, float g, float alpha) {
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

float elu_grad(float x, float g, float alpha) {
    return (x > 0.0) ? g : (exp(x) * g);
}

float softplus_grad(float x, float g) {
    float s = 1.0 / (1.0 + exp(-x));
    return g * s;
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (idx >= element_count) return;

    float x = data_in[idx];
    float g = grad_out[idx];
    float grad = 0.0;

    if (act_type == 0) {
        grad = relu_grad(x, g);
    } else if (act_type == 3) {
        grad = leaky_relu_grad(x, g, alpha);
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
        grad = elu_grad(x, g, alpha);
    } else if (act_type == 11) {
        grad = softplus_grad(x, g);
    } else {
        grad = g;
    }

    grad_in[idx] = grad;
}
)";

inline const char* batch_norm_backward_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer GradOutput { float grad_out[]; };
layout(std430, binding = 2) buffer Gamma { float gamma[]; };
layout(std430, binding = 3) buffer Mean { float mean[]; };
layout(std430, binding = 4) buffer Variance { float variance[]; };
layout(std430, binding = 5) buffer GradInput { float grad_in[]; };
layout(std430, binding = 6) buffer GradGamma { float grad_gamma[]; };
layout(std430, binding = 7) buffer GradBeta { float grad_beta[]; };

uniform int num_features;
uniform int element_count;
uniform float epsilon = 1e-5;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx >= uint(num_features)) return;

    int f = int(idx);
    int batch_elem = element_count / num_features;

    float m = mean[f];
    float v = variance[f];
    float g = gamma[f];

    float dg = 0.0;
    float db = 0.0;
    for (int i = 0; i < batch_elem; i++) {
        int iidx = i * num_features + f;
        float x_norm = (data_in[iidx] - m) / sqrt(v + epsilon);
        dg += grad_out[iidx] * x_norm;
        db += grad_out[iidx];
    }
    grad_gamma[f] = dg;
    grad_beta[f] = db;

    float sum_grad = 0.0;
    float sum_grad_xhat = 0.0;
    for (int i = 0; i < batch_elem; i++) {
        int iidx = i * num_features + f;
        sum_grad += grad_out[iidx];
        sum_grad_xhat += grad_out[iidx] * (data_in[iidx] - m);
    }

    float inv_std = 1.0 / sqrt(v + epsilon);
    for (int i = 0; i < batch_elem; i++) {
        int iidx = i * num_features + f;
        float x_hat = (data_in[iidx] - m) * inv_std;
        grad_in[iidx] = g * inv_std * (grad_out[iidx] - sum_grad / float(batch_elem) - x_hat * sum_grad_xhat / (float(batch_elem) * (v + epsilon)));
    }
}
)";

inline const char* layer_norm_backward_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer GradOutput { float grad_out[]; };
layout(std430, binding = 2) buffer Gamma { float gamma[]; };
layout(std430, binding = 3) buffer Mean { float mean[]; };
layout(std430, binding = 4) buffer Variance { float variance[]; };
layout(std430, binding = 5) buffer GradInput { float grad_in[]; };
layout(std430, binding = 6) buffer GradGamma { float grad_gamma[]; };
layout(std430, binding = 7) buffer GradBeta { float grad_beta[]; };

uniform int num_features;
uniform int element_count;
uniform float epsilon = 1e-5;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx >= element_count) return;

    int sample_idx = int(idx) / num_features;
    int f = int(idx) % num_features;
    int base = sample_idx * num_features;

    float m = mean[sample_idx];
    float v = variance[sample_idx];
    float g = gamma[f];
    float inv_std = 1.0 / sqrt(v + epsilon);

    float x_hat = (data_in[idx] - m) * inv_std;

    atomicAdd(grad_gamma[f], grad_out[idx] * x_hat);
    atomicAdd(grad_beta[f], grad_out[idx]);

    float sum_grad = 0.0;
    float sum_grad_xhat = 0.0;
    for (int i = 0; i < num_features; i++) {
        int iidx = base + i;
        sum_grad += grad_out[iidx];
        sum_grad_xhat += grad_out[iidx] * (data_in[iidx] - m) * inv_std;
    }

    grad_in[idx] = g * inv_std * (grad_out[idx] - sum_grad / float(num_features) - x_hat * sum_grad_xhat / float(num_features));
}
)";

// ==================== Tiling 辅助着色器 ====================

inline const char* split_tensor_by_channels_shader_glsl = R"(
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

inline const char* concat_tiles_shader_glsl = R"(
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

// ==================== 着色器获取函数 ====================

inline std::string get_matmul_shader(gpu_backend_type backend) {
    switch (backend) {
        case gpu_backend_type::directx12:
            return matmul_compute_shader_hlsl;
        default:
            return matmul_compute_shader_glsl;
    }
}

inline std::string get_elementwise_add_shader(gpu_backend_type backend) {
    switch (backend) {
        case gpu_backend_type::directx12:
            return elementwise_add_shader_hlsl;
        default:
            return elementwise_add_shader_glsl;
    }
}

inline std::string get_elementwise_mul_shader(gpu_backend_type backend) {
    switch (backend) {
        case gpu_backend_type::directx12:
            return elementwise_mul_shader_hlsl;
        default:
            return elementwise_mul_shader_glsl;
    }
}

inline std::string get_conv2d_shader(gpu_backend_type backend) {
    return (backend == gpu_backend_type::directx12)
        ? conv2d_compute_shader_hlsl : conv2d_compute_shader_glsl;
}

inline std::string get_activation_shader_by_type(int act_type, gpu_backend_type backend) {
    bool hlsl = (backend == gpu_backend_type::directx12);
    switch (act_type) {
        case 0: return hlsl ? relu_activation_shader_hlsl : relu_activation_shader_glsl;
        case 1: return hlsl ? leaky_relu_activation_shader_hlsl : leaky_relu_activation_shader_glsl;
        case 2: return hlsl ? sigmoid_activation_shader_hlsl : sigmoid_activation_shader_glsl;
        case 3: return hlsl ? tanh_activation_shader_hlsl : tanh_activation_shader_glsl;
        case 4: return hlsl ? elu_activation_shader_hlsl : elu_activation_shader_glsl;
        case 5: return hlsl ? selu_activation_shader_hlsl : selu_activation_shader_glsl;
        case 6: return hlsl ? swish_activation_shader_hlsl : swish_activation_shader_glsl;
        case 7: return hlsl ? mish_activation_shader_hlsl : mish_activation_shader_glsl;
        case 8: return softmax_activation_shader_glsl; // softmax 暂用 GLSL 转换
        case 9: return hlsl ? softplus_activation_shader_hlsl : softplus_activation_shader_glsl;
        default: return hlsl ? relu_activation_shader_hlsl : relu_activation_shader_glsl;
    }
}

inline std::string get_pooling_shader(bool is_max, [[maybe_unused]] gpu_backend_type backend) {
    return is_max ? max_pool2d_compute_shader_glsl : avg_pool2d_compute_shader_glsl;
}

inline std::string get_norm_shader(bool is_batch_norm, [[maybe_unused]] gpu_backend_type backend) {
    return is_batch_norm ? batch_norm_compute_shader_glsl : layer_norm_compute_shader_glsl;
}

// 反向传播着色器获取函数
inline std::string get_matmul_backward_shader([[maybe_unused]] gpu_backend_type backend) {
    return matmul_backward_shader_glsl;
}

inline std::string get_conv2d_backward_shader(gpu_backend_type backend) {
    return (backend == gpu_backend_type::directx12)
        ? conv2d_backward_shader_hlsl : conv2d_backward_shader_glsl;
}

inline std::string get_pool_backward_shader(bool is_max, gpu_backend_type backend) {
    if (backend == gpu_backend_type::directx12) {
        return is_max ? maxpool_backward_shader_hlsl : avgpool_backward_shader_hlsl;
    }
    return is_max ? maxpool_backward_shader_glsl : avgpool_backward_shader_glsl;
}

inline std::string get_norm_backward_shader(bool is_batch, [[maybe_unused]] gpu_backend_type backend) {
    return is_batch ? batch_norm_backward_shader_glsl : layer_norm_backward_shader_glsl;
}

inline std::string get_activation_backward_shader(gpu_backend_type backend) {
    return (backend == gpu_backend_type::directx12)
        ? activation_backward_shader_hlsl : activation_backward_shader_glsl;
}

}
}
}
}
