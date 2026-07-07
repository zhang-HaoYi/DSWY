// pooling_shaders.h - 池化相关计算着色器
// 提供最大池化和平均池化的GPU加速实现
//
// 支持：
// - Same padding模式（SPPF专用）
// - 自定义kernel_size/stride/padding
// - 返回最大值索引（用于反向传播）

#pragma once

#include <string>

namespace AI {
namespace network {
namespace compatible {
namespace gpu {
namespace shaders {

// ========== MaxPool2D Same Padding (GLSL 430) ==========
inline const char* max_pool2d_same_shader_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };
layout(std430, binding = 2) buffer MaxIndices { int max_indices[]; };

uniform int push_constant_1_0; // batch_size
uniform int push_constant_1_1; // channels
uniform int push_constant_1_2; // height
uniform int push_constant_1_3; // width
uniform int push_constant_1_4; // pool_size

void main() {
    int batch_size = push_constant_1_0;
    int channels = push_constant_1_1;
    int height = push_constant_1_2;
    int width = push_constant_1_3;
    int pool_size = push_constant_1_4;
    int col = int(gl_GlobalInvocationID.x);
    int row = int(gl_GlobalInvocationID.y);
    
    int total_spatial = height * width;
    if (col >= total_spatial || row >= batch_size * channels) return;
    
    int b = row / channels;
    int c = row % channels;
    int h = col / width;
    int w = col % width;
    
    float max_val = -1e30;
    int max_pos = -1;
    int pad = pool_size / 2;
    
    for (int kh = 0; kh < pool_size; kh++) {
        for (int kw = 0; kw < pool_size; kw++) {
            int ih = h + kh - pad;
            int iw = w + kw - pad;
            
            ih = clamp(ih, 0, height - 1);
            iw = clamp(iw, 0, width - 1);
            
            int in_idx = b * channels * height * width +
                        c * height * width +
                        ih * width + iw;
            
            if (data_in[in_idx] > max_val) {
                max_val = data_in[in_idx];
                max_pos = in_idx;
            }
        }
    }
    
    int out_idx = b * channels * height * width +
                 c * height * width +
                 h * width + w;
    
    data_out[out_idx] = max_val;
    max_indices[out_idx] = max_pos;
}
)";

// ========== MaxPool2D Same Padding (HLSL) ==========
inline const char* max_pool2d_same_shader_hlsl = R"(
RWByteAddressBuffer data_in : register(u0);
RWByteAddressBuffer data_out : register(u1);
RWByteAddressBuffer max_indices : register(u2);

cbuffer PoolParams : register(b0) {
    int batch_size;
    int channels;
    int height;
    int width;
    int pool_size;
    int padding0;
    int padding1;
    int padding2;
};

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int col = DTid.x;
    int row = DTid.y;
    
    int total_spatial = height * width;
    if (col >= total_spatial || row >= batch_size * channels) return;
    
    int b = row / channels;
    int c = row % channels;
    int h = col / width;
    int w = col % width;
    
    float max_val = -1e30;
    int max_pos = -1;
    int pad = pool_size / 2;
    
    for (int kh = 0; kh < pool_size; kh++) {
        for (int kw = 0; kw < pool_size; kw++) {
            int ih = h + kh - pad;
            int iw = w + kw - pad;
            
            ih = clamp(ih, 0, height - 1);
            iw = clamp(iw, 0, width - 1);
            
            int in_idx = b * channels * height * width +
                        c * height * width +
                        ih * width + iw;
            
            float val = asfloat(data_in.Load(in_idx * 4));
            if (val > max_val) {
                max_val = val;
                max_pos = in_idx;
            }
        }
    }
    
    int out_idx = b * channels * height * width +
                 c * height * width +
                 h * width + w;
    
    data_out.Store(out_idx * 4, asuint(max_val));
    max_indices.Store(out_idx * 4, asuint(max_pos));
}
)";

// ========== AvgPool2D Same Padding (GLSL 430) ==========
inline const char* avg_pool2d_same_shader_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // batch_size
uniform int push_constant_1_1; // channels
uniform int push_constant_1_2; // height
uniform int push_constant_1_3; // width
uniform int push_constant_1_4; // pool_size

void main() {
    int batch_size = push_constant_1_0;
    int channels = push_constant_1_1;
    int height = push_constant_1_2;
    int width = push_constant_1_3;
    int pool_size = push_constant_1_4;
    int col = int(gl_GlobalInvocationID.x);
    int row = int(gl_GlobalInvocationID.y);
    
    int total_spatial = height * width;
    if (col >= total_spatial || row >= batch_size * channels) return;
    
    int b = row / channels;
    int c = row % channels;
    int h = col / width;
    int w = col % width;
    
    float sum = 0.0;
    int count = 0;
    int pad = pool_size / 2;
    
    for (int kh = 0; kh < pool_size; kh++) {
        for (int kw = 0; kw < pool_size; kw++) {
            int ih = h + kh - pad;
            int iw = w + kw - pad;
            
            ih = clamp(ih, 0, height - 1);
            iw = clamp(iw, 0, width - 1);
            
            int in_idx = b * channels * height * width +
                        c * height * width +
                        ih * width + iw;
            
            sum += data_in[in_idx];
            count++;
        }
    }
    
    int out_idx = b * channels * height * width +
                 c * height * width +
                 h * width + w;
    
    data_out[out_idx] = sum / float(count);
}
)";

// ========== AvgPool2D Same Padding (HLSL) ==========
inline const char* avg_pool2d_same_shader_hlsl = R"(
RWByteAddressBuffer data_in : register(u0);
RWByteAddressBuffer data_out : register(u1);

cbuffer PoolParams : register(b0) {
    int batch_size;
    int channels;
    int height;
    int width;
    int pool_size;
    int padding0;
    int padding1;
    int padding2;
};

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int col = DTid.x;
    int row = DTid.y;
    
    int total_spatial = height * width;
    if (col >= total_spatial || row >= batch_size * channels) return;
    
    int b = row / channels;
    int c = row % channels;
    int h = col / width;
    int w = col % width;
    
    float sum = 0.0;
    int count = 0;
    int pad = pool_size / 2;
    
    for (int kh = 0; kh < pool_size; kh++) {
        for (int kw = 0; kw < pool_size; kw++) {
            int ih = h + kh - pad;
            int iw = w + kw - pad;
            
            ih = clamp(ih, 0, height - 1);
            iw = clamp(iw, 0, width - 1);
            
            int in_idx = b * channels * height * width +
                        c * height * width +
                        ih * width + iw;
            
            sum += asfloat(data_in.Load(in_idx * 4));
            count++;
        }
    }
    
    int out_idx = b * channels * height * width +
                 c * height * width +
                 h * width + w;
    
    data_out.Store(out_idx * 4, asuint(sum / float(count)));
}
)";

} // namespace shaders
} // namespace gpu
} // namespace compatible
} // namespace network
} // namespace AI
