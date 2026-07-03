// dfl_decode_shaders.h - DFL解码计算着色器
// 提供YOLOv8检测头DFL(Distribution Focal Loss)解码的GPU加速实现
//
// 支持：
// - DFL概率归一化（Softmax）
// - 分布式焦点回归解码
// - 批量多尺度特征图处理

#pragma once

#include <string>

namespace AI {
namespace network {
namespace compatible {
namespace gpu {
namespace shaders {

// ========== DFL Softmax (GLSL 430) ==========
// 对DFL分布进行Softmax归一化
inline const char* dfl_softmax_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int batch_size;
uniform int height;
uniform int width;
uniform int reg_max;
uniform int num_boxes;

void main() {
    int idx = int(gl_GlobalInvocationID.x);
    if (idx >= num_boxes * 4) return;
    
    int box_idx = idx % 4;
    int spatial_idx = idx / 4;
    
    int spatial_size = height * width;
    
    // 计算最大值（数值稳定性）
    float max_val = -1e30;
    for (int i = 0; i < reg_max; i++) {
        int in_idx = spatial_idx * (4 * reg_max) + box_idx * reg_max + i;
        max_val = max(max_val, data_in[in_idx]);
    }
    
    // 计算exp和sum
    float sum_exp = 0.0;
    for (int i = 0; i < reg_max; i++) {
        int in_idx = spatial_idx * (4 * reg_max) + box_idx * reg_max + i;
        float exp_val = exp(data_in[in_idx] - max_val);
        sum_exp += exp_val;
    }
    
    // 归一化
    for (int i = 0; i < reg_max; i++) {
        int in_idx = spatial_idx * (4 * reg_max) + box_idx * reg_max + i;
        int out_idx = in_idx;
        float exp_val = exp(data_in[in_idx] - max_val);
        data_out[out_idx] = exp_val / sum_exp;
    }
}
)";

// ========== DFL Softmax (HLSL) ==========
inline const char* dfl_softmax_shader_hlsl = R"(
RWByteAddressBuffer data_in : register(u0);
RWByteAddressBuffer data_out : register(u1);

cbuffer DFLParams : register(b0) {
    int batch_size;
    int height;
    int width;
    int reg_max;
    int num_boxes;
    int padding0;
    int padding1;
    int padding2;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int idx = DTid.x;
    if (idx >= num_boxes * 4) return;
    
    int box_idx = idx % 4;
    int spatial_idx = idx / 4;
    
    float max_val = -1e30;
    for (int i = 0; i < reg_max; i++) {
        int in_idx = spatial_idx * (4 * reg_max) + box_idx * reg_max + i;
        max_val = max(max_val, asfloat(data_in.Load(in_idx * 4)));
    }
    
    float sum_exp = 0.0;
    for (int i = 0; i < reg_max; i++) {
        int in_idx = spatial_idx * (4 * reg_max) + box_idx * reg_max + i;
        float exp_val = exp(asfloat(data_in.Load(in_idx * 4)) - max_val);
        sum_exp += exp_val;
    }
    
    for (int i = 0; i < reg_max; i++) {
        int in_idx = spatial_idx * (4 * reg_max) + box_idx * reg_max + i;
        float exp_val = exp(asfloat(data_in.Load(in_idx * 4)) - max_val);
        data_out.Store(in_idx * 4, asuint(exp_val / sum_exp));
    }
}
)";

// ========== DFL Decode (GLSL 430) ==========
// 将概率分布解码为期望值（分布式焦点回归）
inline const char* dfl_decode_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Probs { float probs[]; };
layout(std430, binding = 1) buffer Output { float decoded[]; };

uniform int num_boxes;
uniform int reg_max;
uniform int apply_exp;

void main() {
    int idx = int(gl_GlobalInvocationID.x);
    if (idx >= num_boxes * 4) return;
    
    int box_idx = idx % 4;
    int spatial_idx = idx / 4;
    
    // 计算期望值 E[X] = sum(p_i * i)
    float expected = 0.0;
    for (int i = 0; i < reg_max; i++) {
        int prob_idx = spatial_idx * (4 * reg_max) + box_idx * reg_max + i;
        expected += probs[prob_idx] * float(i);
    }
    
    // 对w和h应用exp变换
    if (apply_exp == 1 && box_idx >= 2) {
        expected = exp(expected);
    }
    
    decoded[idx] = expected;
}
)";

// ========== DFL Decode (HLSL) ==========
inline const char* dfl_decode_shader_hlsl = R"(
RWByteAddressBuffer probs : register(u0);
RWByteAddressBuffer decoded : register(u1);

cbuffer DFLParams : register(b0) {
    int num_boxes;
    int reg_max;
    int apply_exp;
    int padding0;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int idx = DTid.x;
    if (idx >= num_boxes * 4) return;
    
    int box_idx = idx % 4;
    int spatial_idx = idx / 4;
    
    float expected = 0.0;
    for (int i = 0; i < reg_max; i++) {
        int prob_idx = spatial_idx * (4 * reg_max) + box_idx * reg_max + i;
        expected += asfloat(probs.Load(prob_idx * 4)) * float(i);
    }
    
    if (apply_exp == 1 && box_idx >= 2) {
        expected = exp(expected);
    }
    
    decoded.Store(idx * 4, asuint(expected));
}
)";

// ========== DFL Complete Decode (GLSL 430) ==========
// 完整DFL解码：Softmax + 期望值计算 + 坐标转换
inline const char* dfl_complete_decode_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer FeatureMap { float fm[]; };
layout(std430, binding = 1) buffer Output { float decoded[]; };

uniform int batch_size;
uniform int height;
uniform int width;
uniform int channels;
uniform int reg_max;
uniform int stride;

void main() {
    int idx = int(gl_GlobalInvocationID.x);
    int num_boxes = batch_size * height * width;
    if (idx >= num_boxes * 4) return;
    
    int box_idx = idx % 4;
    int spatial_idx = idx / 4;
    
    int w_idx = spatial_idx % width;
    int h_idx = (spatial_idx / width) % height;
    int b_idx = spatial_idx / (width * height);
    
    int spatial_size = height * width;
    
    // 计算最大值（数值稳定性）
    float max_val = -1e30;
    for (int i = 0; i < reg_max; i++) {
        int fm_idx = b_idx * channels * spatial_size +
                    (box_idx * reg_max + i) * spatial_size +
                    h_idx * width + w_idx;
        max_val = max(max_val, fm[fm_idx]);
    }
    
    // Softmax + 期望值计算
    float sum_exp = 0.0;
    float weighted_sum = 0.0;
    for (int i = 0; i < reg_max; i++) {
        int fm_idx = b_idx * channels * spatial_size +
                    (box_idx * reg_max + i) * spatial_size +
                    h_idx * width + w_idx;
        float exp_val = exp(fm[fm_idx] - max_val);
        sum_exp += exp_val;
        weighted_sum += exp_val * float(i);
    }
    
    float value = weighted_sum / sum_exp;
    
    // 对w和h应用exp变换并乘以stride
    if (box_idx >= 2) {
        value = exp(value) * float(stride);
    } else {
        value = (value + float(box_idx == 0 ? w_idx : h_idx)) * float(stride);
    }
    
    decoded[idx] = value;
}
)";

// ========== DFL Complete Decode (HLSL) ==========
// 完整DFL解码：Softmax + 期望值计算 + 坐标转换
inline const char* dfl_complete_decode_shader_hlsl = R"(
RWByteAddressBuffer fm : register(u0);
RWByteAddressBuffer decoded : register(u1);

cbuffer DFLParams : register(b0) {
    int batch_size;
    int height;
    int width;
    int channels;
    int reg_max;
    int stride;
    int padding0;
    int padding1;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int idx = DTid.x;
    int num_boxes = batch_size * height * width;
    if (idx >= num_boxes * 4) return;
    
    int box_idx = idx % 4;
    int spatial_idx = idx / 4;
    
    int w_idx = spatial_idx % width;
    int h_idx = (spatial_idx / width) % height;
    int b_idx = spatial_idx / (width * height);
    
    int spatial_size = height * width;
    
    // 计算最大值（数值稳定性）
    float max_val = -1e30;
    for (int i = 0; i < reg_max; i++) {
        int fm_idx = b_idx * channels * spatial_size +
                    (box_idx * reg_max + i) * spatial_size +
                    h_idx * width + w_idx;
        max_val = max(max_val, asfloat(fm.Load(fm_idx * 4)));
    }
    
    // Softmax + 期望值计算
    float sum_exp = 0.0;
    float weighted_sum = 0.0;
    for (int i = 0; i < reg_max; i++) {
        int fm_idx = b_idx * channels * spatial_size +
                    (box_idx * reg_max + i) * spatial_size +
                    h_idx * width + w_idx;
        float exp_val = exp(asfloat(fm.Load(fm_idx * 4)) - max_val);
        sum_exp += exp_val;
        weighted_sum += exp_val * float(i);
    }
    
    float value = weighted_sum / sum_exp;
    
    // 对w和h应用exp变换并乘以stride
    if (box_idx >= 2) {
        value = exp(value) * float(stride);
    } else {
        value = (value + float(box_idx == 0 ? w_idx : h_idx)) * float(stride);
    }
    
    decoded.Store(idx * 4, asuint(value));
}
)";

// ========== DFL Decode Backward (GLSL 430) ==========
// Softmax梯度反向传播
inline const char* dfl_decode_backward_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer GradOutput { float grad_out[]; };
layout(std430, binding = 2) buffer GradInput { float grad_in[]; };

uniform int num_anchors;
uniform int reg_max;
uniform int element_count;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx >= element_count) return;

    int anchor = int(idx) / reg_max;

    float sum = 0.0;
    for (int j = 0; j < reg_max; j++) {
        sum += data_in[anchor * reg_max + j];
    }

    float s_i = data_in[idx];
    float weighted = 0.0;
    for (int j = 0; j < reg_max; j++) {
        weighted += grad_out[anchor * reg_max + j] * data_in[anchor * reg_max + j];
    }
    grad_in[idx] = s_i * (grad_out[idx] - weighted);
}
)";

} // namespace shaders
} // namespace gpu
} // namespace compatible
} // namespace network
} // namespace AI
