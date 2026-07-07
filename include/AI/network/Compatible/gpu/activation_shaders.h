// activation_shaders.h - 检测头专用激活函数计算着色器
// 提供YOLOv8检测头所需的激活函数GPU加速实现
//
// 支持：
// - Sigmoid：分类得分归一化
// - SiLU/YOLOv8默认激活函数
// - Softmax：多分类概率归一化

#pragma once

#include <string>

namespace AI {
namespace network {
namespace compatible {
namespace gpu {
namespace shaders {

// ========== Sigmoid (GLSL 430) ==========
inline const char* sigmoid_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // element_count

void main() {
    uint element_count = uint(push_constant_1_0);
    uint idx = gl_GlobalInvocationID.x;
    if (idx < element_count) {
        float x = data_in[idx];
        data_out[idx] = 1.0 / (1.0 + exp(-x));
    }
}
)";

// ========== Sigmoid (HLSL) ==========
inline const char* sigmoid_shader_hlsl = R"(
RWByteAddressBuffer data_in : register(u0);
RWByteAddressBuffer data_out : register(u1);

cbuffer ActivationParams : register(b0) {
    uint element_count;
    uint padding0;
    uint padding1;
    uint padding2;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (idx < element_count) {
        float x = asfloat(data_in.Load(idx * 4));
        data_out.Store(idx * 4, asuint(1.0 / (1.0 + exp(-x))));
    }
}
)";

// ========== SiLU / Swish (GLSL 430) ==========
// SiLU(x) = x * sigmoid(x) = x / (1 + exp(-x))
inline const char* silu_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // element_count

void main() {
    uint element_count = uint(push_constant_1_0);
    uint idx = gl_GlobalInvocationID.x;
    if (idx < element_count) {
        float x = data_in[idx];
        data_out[idx] = x / (1.0 + exp(-x));
    }
}
)";

// ========== SiLU / Swish (HLSL) ==========
inline const char* silu_shader_hlsl = R"(
RWByteAddressBuffer data_in : register(u0);
RWByteAddressBuffer data_out : register(u1);

cbuffer ActivationParams : register(b0) {
    uint element_count;
    uint padding0;
    uint padding1;
    uint padding2;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (idx < element_count) {
        float x = asfloat(data_in.Load(idx * 4));
        data_out.Store(idx * 4, asuint(x / (1.0 + exp(-x))));
    }
}
)";

// ========== Softmax (GLSL 430) ==========
// 通用Softmax，支持指定轴
inline const char* softmax_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // batch_size
uniform int push_constant_1_1; // num_classes
uniform int push_constant_1_2; // spatial_size

void main() {
    int batch_size = push_constant_1_0;
    int num_classes = push_constant_1_1;
    int spatial_size = push_constant_1_2;
    int idx = int(gl_GlobalInvocationID.x);
    int total = batch_size * spatial_size;
    if (idx >= total) return;
    
    int b = idx / spatial_size;
    int s = idx % spatial_size;
    
    int base_idx = b * num_classes * spatial_size + s;
    
    // 数值稳定性：找最大值
    float max_val = -1e30;
    for (int c = 0; c < num_classes; c++) {
        max_val = max(max_val, data_in[base_idx + c * spatial_size]);
    }
    
    // 计算exp和sum
    float sum_exp = 0.0;
    for (int c = 0; c < num_classes; c++) {
        float exp_val = exp(data_in[base_idx + c * spatial_size] - max_val);
        sum_exp += exp_val;
    }
    
    // 归一化
    for (int c = 0; c < num_classes; c++) {
        float exp_val = exp(data_in[base_idx + c * spatial_size] - max_val);
        data_out[base_idx + c * spatial_size] = exp_val / sum_exp;
    }
}
)";

// ========== Softmax (HLSL) ==========
inline const char* softmax_shader_hlsl = R"(
RWByteAddressBuffer data_in : register(u0);
RWByteAddressBuffer data_out : register(u1);

cbuffer SoftmaxParams : register(b0) {
    int batch_size;
    int num_classes;
    int spatial_size;
    int padding0;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int idx = DTid.x;
    int total = batch_size * spatial_size;
    if (idx >= total) return;
    
    int b = idx / spatial_size;
    int s = idx % spatial_size;
    
    int base_idx = b * num_classes * spatial_size + s;
    
    float max_val = -1e30;
    for (int c = 0; c < num_classes; c++) {
        max_val = max(max_val, asfloat(data_in.Load((base_idx + c * spatial_size) * 4)));
    }
    
    float sum_exp = 0.0;
    for (int c = 0; c < num_classes; c++) {
        float exp_val = exp(asfloat(data_in.Load((base_idx + c * spatial_size) * 4)) - max_val);
        sum_exp += exp_val;
    }
    
    for (int c = 0; c < num_classes; c++) {
        float exp_val = exp(asfloat(data_in.Load((base_idx + c * spatial_size) * 4)) - max_val);
        data_out.Store((base_idx + c * spatial_size) * 4, asuint(exp_val / sum_exp));
    }
}
)";

// ========== Hard-Swish (GLSL 430) ==========
// HardSwish(x) = x * ReLU6(x+3) / 6
inline const char* hardswish_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // element_count

void main() {
    uint element_count = uint(push_constant_1_0);
    uint idx = gl_GlobalInvocationID.x;
    if (idx < element_count) {
        float x = data_in[idx];
        float relu6 = clamp(x + 3.0, 0.0, 6.0);
        data_out[idx] = x * relu6 / 6.0;
    }
}
)";

// ========== Hard-Swish (HLSL) ==========
inline const char* hardswish_shader_hlsl = R"(
RWByteAddressBuffer data_in : register(u0);
RWByteAddressBuffer data_out : register(u1);

cbuffer ActivationParams : register(b0) {
    uint element_count;
    uint padding0;
    uint padding1;
    uint padding2;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (idx < element_count) {
        float x = asfloat(data_in.Load(idx * 4));
        float relu6 = clamp(x + 3.0, 0.0, 6.0);
        data_out.Store(idx * 4, asuint(x * relu6 / 6.0));
    }
}
)";

} // namespace shaders
} // namespace gpu
} // namespace compatible
} // namespace network
} // namespace AI
