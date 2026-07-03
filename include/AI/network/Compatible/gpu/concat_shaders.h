// concat_shaders.h - 张量拼接计算着色器
// 提供多张量沿通道维度拼接的GPU加速实现
//
// 支持：
// - 沿通道维度拼接（C2f/SPPF核心操作）
// - 2-8个输入张量
// - 批量处理

#pragma once

#include <string>

namespace AI {
namespace network {
namespace compatible {
namespace gpu {
namespace shaders {

// ========== Concat 2 Tensors Along Channels (GLSL 430) ==========
// 输入: tensor_a [N, C1, H, W], tensor_b [N, C2, H, W]
// 输出: output [N, C1+C2, H, W]
inline const char* concat_2_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer TensorA { float data_a[]; };
layout(std430, binding = 1) buffer TensorB { float data_b[]; };
layout(std430, binding = 2) buffer Output { float data_out[]; };

uniform int batch_size;
uniform int channels_a;
uniform int channels_b;
uniform int height;
uniform int width;

void main() {
    int idx = int(gl_GlobalInvocationID.x);
    int total = batch_size * (channels_a + channels_b) * height * width;
    if (idx >= total) return;
    
    int w_idx = idx % width;
    int h_idx = (idx / width) % height;
    int c_idx = (idx / (width * height)) % (channels_a + channels_b);
    int b_idx = idx / (width * height * (channels_a + channels_b));
    
    int spatial_size = height * width;
    
    if (c_idx < channels_a) {
        int src_idx = b_idx * channels_a * spatial_size +
                     c_idx * spatial_size +
                     h_idx * width + w_idx;
        data_out[idx] = data_a[src_idx];
    } else {
        int src_idx = b_idx * channels_b * spatial_size +
                     (c_idx - channels_a) * spatial_size +
                     h_idx * width + w_idx;
        data_out[idx] = data_b[src_idx];
    }
}
)";

// ========== Concat 2 Tensors Along Channels (HLSL) ==========
inline const char* concat_2_shader_hlsl = R"(
RWByteAddressBuffer data_a : register(u0);
RWByteAddressBuffer data_b : register(u1);
RWByteAddressBuffer data_out : register(u2);

cbuffer ConcatParams : register(b0) {
    int batch_size;
    int channels_a;
    int channels_b;
    int height;
    int width;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int idx = DTid.x;
    int total = batch_size * (channels_a + channels_b) * height * width;
    if (idx >= total) return;
    
    int w_idx = idx % width;
    int h_idx = (idx / width) % height;
    int c_idx = (idx / (width * height)) % (channels_a + channels_b);
    int b_idx = idx / (width * height * (channels_a + channels_b));
    
    int spatial_size = height * width;
    float value;
    
    if (c_idx < channels_a) {
        int src_idx = b_idx * channels_a * spatial_size +
                     c_idx * spatial_size +
                     h_idx * width + w_idx;
        value = asfloat(data_a.Load(src_idx * 4));
    } else {
        int src_idx = b_idx * channels_b * spatial_size +
                     (c_idx - channels_a) * spatial_size +
                     h_idx * width + w_idx;
        value = asfloat(data_b.Load(src_idx * 4));
    }
    
    data_out.Store(idx * 4, asuint(value));
}
)";

// ========== Concat 4 Tensors Along Channels (GLSL 430) ==========
// 用于SPPF: [cv1_output, pool1, pool2, pool1]
inline const char* concat_4_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Tensor0 { float data_0[]; };
layout(std430, binding = 1) buffer Tensor1 { float data_1[]; };
layout(std430, binding = 2) buffer Tensor2 { float data_2[]; };
layout(std430, binding = 3) buffer Tensor3 { float data_3[]; };
layout(std430, binding = 4) buffer Output { float data_out[]; };

uniform int batch_size;
uniform int channels_per_tensor;
uniform int height;
uniform int width;

void main() {
    int idx = int(gl_GlobalInvocationID.x);
    int total_channels = channels_per_tensor * 4;
    int total = batch_size * total_channels * height * width;
    if (idx >= total) return;
    
    int w_idx = idx % width;
    int h_idx = (idx / width) % height;
    int c_idx = (idx / (width * height)) % total_channels;
    int b_idx = idx / (width * height * total_channels);
    
    int spatial_size = height * width;
    int src_idx = b_idx * channels_per_tensor * spatial_size +
                 (c_idx % channels_per_tensor) * spatial_size +
                 h_idx * width + w_idx;
    
    int tensor_id = c_idx / channels_per_tensor;
    
    if (tensor_id == 0) {
        data_out[idx] = data_0[src_idx];
    } else if (tensor_id == 1) {
        data_out[idx] = data_1[src_idx];
    } else if (tensor_id == 2) {
        data_out[idx] = data_2[src_idx];
    } else {
        data_out[idx] = data_3[src_idx];
    }
}
)";

// ========== Concat 4 Tensors Along Channels (HLSL) ==========
inline const char* concat_4_shader_hlsl = R"(
RWByteAddressBuffer data_0 : register(u0);
RWByteAddressBuffer data_1 : register(u1);
RWByteAddressBuffer data_2 : register(u2);
RWByteAddressBuffer data_3 : register(u3);
RWByteAddressBuffer data_out : register(u4);

cbuffer ConcatParams : register(b0) {
    int batch_size;
    int channels_per_tensor;
    int height;
    int width;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int idx = DTid.x;
    int total_channels = channels_per_tensor * 4;
    int total = batch_size * total_channels * height * width;
    if (idx >= total) return;
    
    int w_idx = idx % width;
    int h_idx = (idx / width) % height;
    int c_idx = (idx / (width * height)) % total_channels;
    int b_idx = idx / (width * height * total_channels);
    
    int spatial_size = height * width;
    int src_idx = b_idx * channels_per_tensor * spatial_size +
                 (c_idx % channels_per_tensor) * spatial_size +
                 h_idx * width + w_idx;
    
    int tensor_id = c_idx / channels_per_tensor;
    float value;
    
    if (tensor_id == 0) {
        value = asfloat(data_0.Load(src_idx * 4));
    } else if (tensor_id == 1) {
        value = asfloat(data_1.Load(src_idx * 4));
    } else if (tensor_id == 2) {
        value = asfloat(data_2.Load(src_idx * 4));
    } else {
        value = asfloat(data_3.Load(src_idx * 4));
    }
    
    data_out.Store(idx * 4, asuint(value));
}
)";

// ========== Concat N Tensors (Generic, GLSL 430) ==========
// 使用动态偏移量，支持任意数量张量拼接
inline const char* concat_n_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer InputData { float all_data[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

// offsets[i] = 第i个张量在all_data中的起始偏移
layout(std430, binding = 2) buffer Offsets { int tensor_offsets[]; };
layout(std430, binding = 3) buffer Channels { int tensor_channels[]; };

uniform int num_tensors;
uniform int batch_size;
uniform int height;
uniform int width;

void main() {
    int idx = int(gl_GlobalInvocationID.x);
    int spatial_size = height * width;
    int total_channels = 0;
    for (int i = 0; i < num_tensors; i++) {
        total_channels += tensor_channels[i];
    }
    int total = batch_size * total_channels * spatial_size;
    if (idx >= total) return;
    
    int w_idx = idx % width;
    int h_idx = (idx / width) % height;
    int c_global = (idx / spatial_size) % total_channels;
    int b_idx = idx / (total_channels * spatial_size);
    
    // 查找c_global属于哪个张量
    int c_remaining = c_global;
    int src_offset = 0;
    for (int i = 0; i < num_tensors; i++) {
        if (c_remaining < tensor_channels[i]) {
            src_offset = tensor_offsets[i];
            break;
        }
        c_remaining -= tensor_channels[i];
    }
    
    int src_idx = b_idx * tensor_channels[0] * spatial_size +
                 c_remaining * spatial_size +
                 h_idx * width + w_idx;
    
    data_out[idx] = all_data[src_offset + src_idx];
}
)";

// ========== Concat N Tensors (Generic, HLSL) ==========
// 使用动态偏移量，支持任意数量张量拼接
inline const char* concat_n_shader_hlsl = R"(
RWByteAddressBuffer all_data : register(u0);
RWByteAddressBuffer data_out : register(u1);
RWByteAddressBuffer tensor_offsets : register(u2);
RWByteAddressBuffer tensor_channels : register(u3);

cbuffer ConcatParams : register(b0) {
    int num_tensors;
    int batch_size;
    int height;
    int width;
    int padding0;
    int padding1;
    int padding2;
    int padding3;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int idx = DTid.x;
    int spatial_size = height * width;
    int total_channels = 0;
    for (int i = 0; i < num_tensors; i++) {
        total_channels += asint(tensor_channels.Load(i * 4));
    }
    int total = batch_size * total_channels * spatial_size;
    if (idx >= total) return;
    
    int w_idx = idx % width;
    int h_idx = (idx / width) % height;
    int c_global = (idx / spatial_size) % total_channels;
    int b_idx = idx / (total_channels * spatial_size);
    
    // 查找c_global属于哪个张量
    int c_remaining = c_global;
    int src_offset = 0;
    for (int i = 0; i < num_tensors; i++) {
        if (c_remaining < asint(tensor_channels.Load(i * 4))) {
            src_offset = asint(tensor_offsets.Load(i * 4));
            break;
        }
        c_remaining -= asint(tensor_channels.Load(i * 4));
    }
    
    int src_idx = b_idx * asint(tensor_channels.Load(0 * 4)) * spatial_size +
                 c_remaining * spatial_size +
                 h_idx * width + w_idx;
    
    data_out.Store(idx * 4, all_data.Load((src_offset + src_idx) * 4));
}
)";

// ========== Split Channel (GLSL 430) ==========
// C2f中的分割操作：将张量沿通道维度分割为两半
inline const char* split_channels_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer OutputA { float data_a[]; };
layout(std430, binding = 2) buffer OutputB { float data_b[]; };

uniform int batch_size;
uniform int channels;
uniform int height;
uniform int width;

void main() {
    int idx = int(gl_GlobalInvocationID.x);
    int half_channels = channels / 2;
    int spatial_size = height * width;
    int total = batch_size * half_channels * spatial_size;
    if (idx >= total) return;
    
    int w_idx = idx % width;
    int h_idx = (idx / width) % height;
    int c_idx = (idx / spatial_size) % half_channels;
    int b_idx = idx / (half_channels * spatial_size);
    
    // 前半部分
    int src_idx_a = b_idx * channels * spatial_size +
                   c_idx * spatial_size +
                   h_idx * width + w_idx;
    data_a[idx] = data_in[src_idx_a];
    
    // 后半部分
    int src_idx_b = src_idx_a + half_channels * spatial_size;
    data_b[idx] = data_in[src_idx_b];
}
)";

// ========== Split Channel (HLSL) ==========
inline const char* split_channels_shader_hlsl = R"(
RWByteAddressBuffer data_in : register(u0);
RWByteAddressBuffer data_a : register(u1);
RWByteAddressBuffer data_b : register(u2);

cbuffer SplitParams : register(b0) {
    int batch_size;
    int channels;
    int height;
    int width;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int idx = DTid.x;
    int half_channels = channels / 2;
    int spatial_size = height * width;
    int total = batch_size * half_channels * spatial_size;
    if (idx >= total) return;
    
    int w_idx = idx % width;
    int h_idx = (idx / width) % height;
    int c_idx = (idx / spatial_size) % half_channels;
    int b_idx = idx / (half_channels * spatial_size);
    
    int src_idx_a = b_idx * channels * spatial_size +
                   c_idx * spatial_size +
                   h_idx * width + w_idx;
    data_a.Store(idx * 4, data_in.Load(src_idx_a * 4));
    
    int src_idx_b = src_idx_a + half_channels * spatial_size;
    data_b.Store(idx * 4, data_in.Load(src_idx_b * 4));
}
)";

// ========== Concat Backward (GLSL 430) ==========
// 将梯度沿通道维度切分回各输入张量
inline const char* concat_backward_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer GradOutput { float grad_out[]; };
layout(std430, binding = 1) buffer GradSplit0 { float grad_s0[]; };
layout(std430, binding = 2) buffer GradSplit1 { float grad_s1[]; };
layout(std430, binding = 3) buffer GradSplit2 { float grad_s2[]; };
layout(std430, binding = 4) buffer GradSplit3 { float grad_s3[]; };

uniform int total_elements;
uniform int split0_size;
uniform int split1_size;
uniform int split2_size;
uniform int split3_size;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx >= total_elements) return;

    float val = grad_out[idx];

    if (idx < uint(split0_size)) {
        grad_s0[idx] = val;
    } else if (idx < uint(split0_size + split1_size)) {
        grad_s1[idx - split0_size] = val;
    } else if (idx < uint(split0_size + split1_size + split2_size)) {
        grad_s2[idx - split0_size - split1_size] = val;
    } else {
        grad_s3[idx - split0_size - split1_size - split2_size] = val;
    }
}
)";

} // namespace shaders
} // namespace gpu
} // namespace compatible
} // namespace network
} // namespace AI
