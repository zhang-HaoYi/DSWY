// compatible_shaders.h - 兼容模块计算着色器统一入口
// 整合所有YOLOv8专用GPU计算着色器
//
// 提供：
// - 统一的着色器获取接口
// - 按功能模块分类的着色器
// - GLSL/HLSL双后端支持

#pragma once

#include "pooling_shaders.h"
#include "concat_shaders.h"
#include "dfl_decode_shaders.h"
#include "activation_shaders.h"
#include "sort_shaders.h"
#include "elementwise_shaders.h"
#include "../../gpu/gpu_backend.h"
#include <string>
#include <map>
#include <vector>

namespace AI {
namespace network {
namespace compatible {
namespace gpu {

// 使用gpu命名空间中的类型
using ::AI::network::gpu::gpu_backend_type;

// 着色器类型枚举
enum class shader_type {
    // 池化
    MAX_POOL2D_SAME,
    AVG_POOL2D_SAME,
    // 拼接
    CONCAT_2,
    CONCAT_4,
    CONCAT_N,
    SPLIT_CHANNELS,
    // DFL解码
    DFL_SOFTMAX,
    DFL_DECODE,
    DFL_COMPLETE_DECODE,
    // 激活函数
    SIGMOID,
    SILU,
    SOFTMAX,
    HARD_SWISH,
    // 排序
    BITONIC_COMPARE_SWAP,
    SELECTION_SORT,
    // 逐元素运算
    ELEMENTWISE_ADD,
    ELEMENTWISE_MUL,
    ELEMENTWISE_ADD_SCALE,
    SCALAR_MUL
};

// 着色器名称转字符串
inline std::string shader_type_to_string(shader_type type) {
    switch (type) {
        case shader_type::MAX_POOL2D_SAME: return "max_pool2d_same";
        case shader_type::AVG_POOL2D_SAME: return "avg_pool2d_same";
        case shader_type::CONCAT_2: return "concat_2";
        case shader_type::CONCAT_4: return "concat_4";
        case shader_type::CONCAT_N: return "concat_n";
        case shader_type::SPLIT_CHANNELS: return "split_channels";
        case shader_type::DFL_SOFTMAX: return "dfl_softmax";
        case shader_type::DFL_DECODE: return "dfl_decode";
        case shader_type::DFL_COMPLETE_DECODE: return "dfl_complete_decode";
        case shader_type::SIGMOID: return "sigmoid";
        case shader_type::SILU: return "silu";
        case shader_type::SOFTMAX: return "softmax";
        case shader_type::HARD_SWISH: return "hardswish";
        case shader_type::BITONIC_COMPARE_SWAP: return "bitonic_compare_swap";
        case shader_type::SELECTION_SORT: return "selection_sort";
        case shader_type::ELEMENTWISE_ADD: return "elementwise_add";
        case shader_type::ELEMENTWISE_MUL: return "elementwise_mul";
        case shader_type::ELEMENTWISE_ADD_SCALE: return "elementwise_add_scale";
        case shader_type::SCALAR_MUL: return "scalar_mul";
        default: return "unknown";
    }
}

// 获取着色器代码
inline const char* get_shader(shader_type type, gpu_backend_type backend_type) {
    bool is_glsl = (backend_type == gpu_backend_type::opengl);
    
    switch (type) {
        // 池化
        case shader_type::MAX_POOL2D_SAME:
            return is_glsl ? shaders::max_pool2d_same_shader_glsl 
                           : shaders::max_pool2d_same_shader_hlsl;
        case shader_type::AVG_POOL2D_SAME:
            return is_glsl ? shaders::avg_pool2d_same_shader_glsl 
                           : shaders::avg_pool2d_same_shader_hlsl;
        
        // 拼接
        case shader_type::CONCAT_2:
            return is_glsl ? shaders::concat_2_shader_glsl 
                           : shaders::concat_2_shader_hlsl;
        case shader_type::CONCAT_4:
            return is_glsl ? shaders::concat_4_shader_glsl 
                           : shaders::concat_4_shader_hlsl;
        case shader_type::CONCAT_N:
            return is_glsl ? shaders::concat_n_shader_glsl 
                           : shaders::concat_n_shader_hlsl;
        case shader_type::SPLIT_CHANNELS:
            return is_glsl ? shaders::split_channels_shader_glsl 
                           : shaders::split_channels_shader_hlsl;
        
        // DFL解码
        case shader_type::DFL_SOFTMAX:
            return is_glsl ? shaders::dfl_softmax_shader_glsl 
                           : shaders::dfl_softmax_shader_hlsl;
        case shader_type::DFL_DECODE:
            return is_glsl ? shaders::dfl_decode_shader_glsl 
                           : shaders::dfl_decode_shader_hlsl;
        case shader_type::DFL_COMPLETE_DECODE:
            return is_glsl ? shaders::dfl_complete_decode_shader_glsl 
                           : shaders::dfl_complete_decode_shader_hlsl;
        
        // 激活函数
        case shader_type::SIGMOID:
            return is_glsl ? shaders::sigmoid_shader_glsl 
                           : shaders::sigmoid_shader_hlsl;
        case shader_type::SILU:
            return is_glsl ? shaders::silu_shader_glsl 
                           : shaders::silu_shader_hlsl;
        case shader_type::SOFTMAX:
            return is_glsl ? shaders::softmax_shader_glsl 
                           : shaders::softmax_shader_hlsl;
        case shader_type::HARD_SWISH:
            return is_glsl ? shaders::hardswish_shader_glsl 
                           : shaders::hardswish_shader_hlsl;
        
        // 排序
        case shader_type::BITONIC_COMPARE_SWAP:
            return is_glsl ? shaders::bitonic_compare_swap_glsl 
                           : shaders::bitonic_compare_swap_hlsl;
        case shader_type::SELECTION_SORT:
            return is_glsl ? shaders::selection_sort_shader_glsl 
                           : shaders::selection_sort_shader_hlsl;
        
        // 逐元素运算
        case shader_type::ELEMENTWISE_ADD:
            return is_glsl ? shaders::elementwise_add_shader_glsl 
                           : shaders::elementwise_add_shader_hlsl;
        case shader_type::ELEMENTWISE_MUL:
            return is_glsl ? shaders::elementwise_mul_shader_glsl 
                           : shaders::elementwise_mul_shader_hlsl;
        case shader_type::ELEMENTWISE_ADD_SCALE:
            return is_glsl ? shaders::elementwise_add_scale_shader_glsl 
                           : shaders::elementwise_add_scale_shader_hlsl;
        case shader_type::SCALAR_MUL:
            return is_glsl ? shaders::scalar_mul_shader_glsl 
                           : shaders::scalar_mul_shader_hlsl;
        
        default:
            return nullptr;
    }
}

// 检查着色器是否可用
inline bool is_shader_available(shader_type type, gpu_backend_type backend_type) {
    return get_shader(type, backend_type) != nullptr;
}

// 获取所有可用着色器类型
inline std::vector<shader_type> get_available_shaders(gpu_backend_type backend_type) {
    std::vector<shader_type> available;
    
    std::vector<shader_type> all_types = {
        shader_type::MAX_POOL2D_SAME,
        shader_type::AVG_POOL2D_SAME,
        shader_type::CONCAT_2,
        shader_type::CONCAT_4,
        shader_type::CONCAT_N,
        shader_type::SPLIT_CHANNELS,
        shader_type::DFL_SOFTMAX,
        shader_type::DFL_DECODE,
        shader_type::DFL_COMPLETE_DECODE,
        shader_type::SIGMOID,
        shader_type::SILU,
        shader_type::SOFTMAX,
        shader_type::HARD_SWISH,
        shader_type::BITONIC_COMPARE_SWAP,
        shader_type::SELECTION_SORT,
        shader_type::ELEMENTWISE_ADD,
        shader_type::ELEMENTWISE_MUL,
        shader_type::ELEMENTWISE_ADD_SCALE,
        shader_type::SCALAR_MUL
    };
    
    for (auto type : all_types) {
        if (is_shader_available(type, backend_type)) {
            available.push_back(type);
        }
    }
    
    return available;
}

} // namespace gpu
} // namespace compatible
} // namespace network
} // namespace AI
