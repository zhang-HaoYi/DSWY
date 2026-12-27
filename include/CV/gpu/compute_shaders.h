// compute_shaders.h - CV GPU 计算着色器门面头文件
//
// 本文件仅为门面（facade）：着色器源码本体已按"每着色器一文件"拆分至
// include/CV/gpu/shaders/ 目录（AI 模块风格，k_ 前缀常量，各文件头部注明
// 职责 / binding 布局 / uniform 约束 / 线程映射），此处统一聚合 include，
// 并保留后端类型枚举与 5 个 get_xxx_shader(backend) 选择器。
//
// 兼容性约定：
// - gpu_backend_type 枚举继续定义于本文件（gpu_backend_decl.h 等依赖）
// - 选择器签名与返回值语义不变：directx12 → HLSL，其余 → GLSL，
//   调用方（src/CV/gpu/gpu_backend.cpp）零改动
//
// 拆分后的着色器文件：
// - shaders/lanczos_upscale_shader.h   Lanczos 图像放大
// - shaders/cas_sharpen_shader.h       CAS 锐化
// - shaders/optical_flow_shader.h      块匹配光流
// - shaders/motion_compensate_shader.h 光流运动补偿（前向扭曲）
// - shaders/frame_blend_shader.h       帧加权混合
// - shaders/flow_upsample_shader.h     光流初值上采样（R5）
// - shaders/flow_median_shader.h       光流场中值滤波（R8）
// - shaders/flow_consistency_shader.h  光流前后向一致性可见性图（R10）
// - shaders/frame_blend_occlusion_shader.h 遮挡感知帧混合（R10）

#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名与 dswy:: 命名空间）
// ==============================================================================


#include <cstdint>

#include "shaders/lanczos_upscale_shader.h"
#include "shaders/cas_sharpen_shader.h"
#include "shaders/optical_flow_shader.h"
#include "shaders/motion_compensate_shader.h"
#include "shaders/frame_blend_shader.h"
#include "shaders/flow_upsample_shader.h"
#include "shaders/flow_median_shader.h"
#include "shaders/flow_consistency_shader.h"
#include "shaders/frame_blend_occlusion_shader.h"

namespace CV {
namespace gpu {

enum class gpu_backend_type {
    none,
    directx12,
    opengl,
    vulkan,
    cpu
};

namespace shaders {

// Lanczos 放大：directx12 走 HLSL，其余后端走 GLSL
inline const char* get_lanczos_shader(gpu_backend_type backend) {
    return (backend == gpu_backend_type::directx12) ?
           k_lanczos_upscale_hlsl : k_lanczos_upscale_glsl;
}

// CAS 锐化：directx12 走 HLSL，其余后端走 GLSL
inline const char* get_cas_shader(gpu_backend_type backend) {
    return (backend == gpu_backend_type::directx12) ?
           k_cas_sharpen_hlsl : k_cas_sharpen_glsl;
}

// 光流计算：directx12 走 HLSL，其余后端走 GLSL
inline const char* get_optical_flow_shader(gpu_backend_type backend) {
    return (backend == gpu_backend_type::directx12) ?
           k_optical_flow_hlsl : k_optical_flow_glsl;
}

// 光流金字塔细化（R4）：directx12 走 HLSL，其余后端走 GLSL
inline const char* get_optical_flow_refine_shader(gpu_backend_type backend) {
    return (backend == gpu_backend_type::directx12) ?
           k_optical_flow_refine_hlsl : k_optical_flow_refine_glsl;
}

// 光流初值上采样（R5）：directx12 走 HLSL，其余后端走 GLSL
inline const char* get_flow_upsample_shader(gpu_backend_type backend) {
    return (backend == gpu_backend_type::directx12) ?
           k_flow_upsample_hlsl : k_flow_upsample_glsl;
}

// 光流初值上采样·倍率自适应变体（R1）：任意整数倍率（dst = src × k），
// 供 DX12 合并插帧 low_res_backward 反向整图 upsample 批使用；
// directx12 走 HLSL，其余后端走 GLSL
inline const char* get_flow_upsample_scale_shader(gpu_backend_type backend) {
    return (backend == gpu_backend_type::directx12) ?
           k_flow_upsample_scale_hlsl : k_flow_upsample_scale_glsl;
}

// 光流场中值滤波（R8）：directx12 走 HLSL，其余后端走 GLSL
inline const char* get_flow_median_shader(gpu_backend_type backend) {
    return (backend == gpu_backend_type::directx12) ?
           k_flow_median_hlsl : k_flow_median_glsl;
}

// 运动补偿：directx12 走 HLSL，其余后端走 GLSL
inline const char* get_motion_compensate_shader(gpu_backend_type backend) {
    return (backend == gpu_backend_type::directx12) ?
           k_motion_compensate_hlsl : k_motion_compensate_glsl;
}

// 光流前后向一致性可见性图（R10）：directx12 走 HLSL，其余后端走 GLSL
inline const char* get_flow_consistency_shader(gpu_backend_type backend) {
    return (backend == gpu_backend_type::directx12) ?
           k_flow_consistency_hlsl : k_flow_consistency_glsl;
}

// 遮挡感知帧混合（R10）：directx12 走 HLSL，其余后端走 GLSL
inline const char* get_frame_blend_occlusion_shader(gpu_backend_type backend) {
    return (backend == gpu_backend_type::directx12) ?
           k_frame_blend_occlusion_hlsl : k_frame_blend_occlusion_glsl;
}

// 帧混合：directx12 走 HLSL，其余后端走 GLSL
inline const char* get_frame_blend_shader(gpu_backend_type backend) {
    return (backend == gpu_backend_type::directx12) ?
           k_frame_blend_hlsl : k_frame_blend_glsl;
}

}

}
}
