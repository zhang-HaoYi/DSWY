// shader_registry.h - 着色器注册表
// 【重要约束】GL 计算着色器 uniform 必须遵循以下命名规则：
//
// 1. uniform 名称必须为 push_constant_1_N（N=0,1,2,...）格式
//    原因：gl_command.h 的 set_compute_root_constants 通过
//    glGetUniformLocation(program, "push_constant_1_N") 查找 uniform
//    如果命名不匹配，uniform 值永远为 0，着色器无效
//
// 2. 所有 uniform 必须声明为 int 类型（即使语义上是 float）
//    原因：set_compute_root_constants 内部只调用 glProgramUniform1i
//    float 值应在 shader 内用 intBitsToFloat() 转换
//
// 3. push_constants 向量的传递顺序：
//    gpu_backward_dispatcher::execute_shader 的 push_constants[0] → push_constant_1_0
//    push_constants[1] → push_constant_1_1，依此类推
//
// 4. 示例（activation backward）：
//    shader 声明：uniform int push_constant_1_0; // element_count
//                uniform int push_constant_1_1; // act_type
//                uniform int push_constant_1_2; // alpha (float 的 uint32 位)
//    调用端传参：{element_count, act_type, alpha_bits}
//    shader 内转换：float alpha = intBitsToFloat(push_constant_1_2);

#pragma once

#include "conv2d_backward_gl.h"
#include "conv2d_forward_gl.h"
#include "conv2d_gemm_tiled_gl.h"
#include "activation_forward_gl.h"
#include "pool_forward_gl.h"
#include "concat_forward_gl.h"
#include "upsample_forward_gl.h"
#include "pool_backward_gl.h"
#include "activation_backward_gl.h"
#include "norm_backward_gl.h"
#include "elementwise_gl.h"
#include "tiling_helpers_gl.h"
#include "batch_stats_forward_gl.h"
#include "bn_output_gl.h"
#include "clip_gpu_gl.h"

#include <string>

namespace AI::network::gpu::shaders {

// 反向传播着色器获取函数

inline std::string get_conv2d_forward_shader() {
    return CONV2D_FORWARD_GL;
}

// 融合 BN + Activation 的 CONV forward shader
inline std::string get_conv2d_forward_fused_shader() {
    return CONV2D_FORWARD_FUSED_GL;
}

// Task 7 真 GEMM 两阶段 shader：im2col 展开 + 共享内存分块 GEMM
inline std::string get_conv2d_im2col_shader() {
    return CONV2D_IM2COL_GL;
}

inline std::string get_conv2d_gemm_tiled_shader() {
    return CONV2D_GEMM_TILED_GL;
}

// 融合 BN + Activation 的 CONV forward shader（双输出：final + pre-BN GEMM）
inline std::string get_conv2d_forward_fused_dual_output_shader() {
    return CONV2D_FORWARD_FUSED_DUAL_OUTPUT_GL;
}

// 2-pass 优化：GEMM only（训练模式第1步，跳过 BN+Act）
inline std::string get_conv2d_gemm_only_dual_output_shader() {
    return CONV2D_GEMM_ONLY_DUAL_OUTPUT_GL;
}

// 2-pass 优化：BN + Activation + BN Output 融合（训练模式第2步）
inline std::string get_conv2d_bn_act_fused_shader() {
    return CONV2D_BN_ACT_FUSED_GL;
}

// Batch Normalization Statistics Forward shader
inline std::string get_batch_stats_forward_shader() {
    return BATCH_STATS_FORWARD_GL;
}

// 重建 BN 输出（Activation 输入）：bn_out = gamma * normalized + beta
inline std::string get_bn_output_shader() {
    return BN_OUTPUT_GL;
}

inline std::string get_activation_forward_shader() {
    return ACTIVATION_FORWARD_GL;
}

inline std::string get_maxpool_forward_shader() {
    return MAXPOOL_FORWARD_GL;
}

inline std::string get_concat_forward_shader() {
    return CONCAT_FORWARD_GL;
}

inline std::string get_upsample_forward_shader() {
    return UPSAMPLE_FORWARD_GL;
}

inline std::string get_conv2d_backward_shader() {
    return CONV2D_BACKWARD_GL;
}

// GEMM tiled 着色器获取函数
inline std::string get_conv2d_backward_input_shader() {
    return CONV2D_BACKWARD_INPUT_GL;
}

inline std::string get_conv2d_backward_weights_shader() {
    return CONV2D_BACKWARD_WEIGHTS_GL;
}

inline std::string get_conv2d_backward_bias_shader() {
    return CONV2D_BACKWARD_BIAS_GL;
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

// GPU 层间梯度裁剪：reduce 求 max_abs + 就地 scale
inline std::string get_clip_gpu_reduce_shader() {
    return CLIP_GPU_REDUCE_GL;
}

inline std::string get_clip_gpu_scale_shader() {
    return CLIP_GPU_SCALE_GL;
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
