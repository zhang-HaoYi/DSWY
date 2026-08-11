#pragma once

#include "conv2d_backward_gl.h"
#include "pool_backward_gl.h"
#include "activation_backward_gl.h"
#include "norm_backward_gl.h"
#include "elementwise_gl.h"
#include "tiling_helpers_gl.h"

#include <string>

namespace AI::network::gpu::shaders {

// 反向传播着色器获取函数

inline std::string get_conv2d_backward_shader() {
    return CONV2D_BACKWARD_GL;
}

inline std::string get_pool_backward_shader(bool is_max) {
    return is_max ? MAXPOOL_BACKWARD_GL : AVGPOOL_BACKWARD_GL;
}

inline std::string get_activation_backward_shader() {
    return ACTIVATION_BACKWARD_GL;
}

inline std::string get_norm_backward_shader(bool is_batch_norm) {
    return is_batch_norm ? BATCHNORM_BACKWARD_GL : LAYERNORM_BACKWARD_GL;
}

inline std::string get_elementwise_add_shader() {
    return ELEMENTWISE_ADD_GL;
}

inline std::string get_elementwise_mul_shader() {
    return ELEMENTWISE_MUL_GL;
}

// Tiling 辅助着色器获取函数

inline std::string get_split_tensor_shader() {
    return SPLIT_TENSOR_BY_CHANNELS_GL;
}

inline std::string get_concat_tiles_shader() {
    return CONCAT_TILES_GL;
}

inline std::string get_copy_tensor_shader() {
    return COPY_TENSOR_GL;
}

inline std::string get_fill_zero_shader() {
    return FILL_ZERO_GL;
}

} // namespace AI::network::gpu::shaders
