// fp16_select.h - fp16/fp32 着色器变体三轴选择（backend × 存储精度）
//
// 职责（方案 §3.3 #8 / R6）：
// - 每个 fp16 变体的 cfg.name 必须独立（后缀 `_fp16`）—— set_shader 缓存键
//   name 优先（rhi/compute_shader.h:256-258），fp32/fp16 共名会错命中缓存。
// - 选择逻辑收口为纯函数 pick_shader：调用点只传四份源 + 基名 + 两个布尔轴，
//   与「fp32 源 / fp16 源 × GLSL / HLSL」四象限机械对应，杜绝手写三元嵌套漏项。
// - 纯字符串选择、零 GPU 依赖 ⇒ 可被 CPU 单测直接断言（P2-E 层②「独立 name
//   断言」落点：name 含 `_fp16`、双变体 name/source 必不相同）。
//
// 分支隔离（C1 铁律）：autocast=0 时调用点的 fp16 轴恒 false ⇒ name/source 与
// 改前逐字相同，缺省路径零变化。

#pragma once

#include <string>

#include "AI/neural_network/gpu/gpu_tensor.h"
#include "AI/neural_network/gpu/shaders/batch_norm_shader.h"
#include "AI/neural_network/gpu/shaders/conv2d_shader.h"
#include "AI/neural_network/gpu/shaders/conv2d_gemm_shader.h"
#include "AI/neural_network/gpu/shaders/elementwise_shader.h"
#include "AI/neural_network/gpu/shaders/elementwise_add_shader.h"
#include "AI/neural_network/gpu/shaders/pooling_shader.h"
#include "AI/neural_network/gpu/shaders/concat_shader.h"
#include "AI/neural_network/gpu/shaders/channel_slice_shader.h"
#include "AI/neural_network/gpu/shaders/upsample_shader.h"
#include "AI/neural_network/gpu/shaders/detect_assemble_shader.h"
#include "AI/neural_network/gpu/shaders/dense_shader.h"

namespace AI::neural_network::gpu::shaders {

// 选择结果：源码指针 + 完整 name（直接赋给 rhi::compute_shader_config）
struct ShaderPick {
    const char* source = nullptr;
    std::string name;
};

// 三轴选择核心：
//   fp16=false ⇒ name ≡ base_name、source ≡ GLSL/HLSL 原版（与改前调用点逐字一致）
//   fp16=true  ⇒ name ≡ base_name + "_fp16"、source ≡ 对应 fp16 变体
inline ShaderPick pick_shader(const char* glsl, const char* fp16_glsl,
                              const char* hlsl, const char* fp16_hlsl,
                              const std::string& base_name,
                              bool dx12, bool fp16) {
    ShaderPick p;
    p.source = fp16 ? (dx12 ? fp16_hlsl : fp16_glsl)
                    : (dx12 ? hlsl : glsl);
    p.name = fp16 ? (base_name + "_fp16") : base_name;
    return p;
}

// dtype 轴便捷封装：张量存储为 fp16 时选 fp16 变体
inline ShaderPick pick_shader(const char* glsl, const char* fp16_glsl,
                              const char* hlsl, const char* fp16_hlsl,
                              const std::string& base_name,
                              bool dx12, gpu::GpuDType dtype) {
    return pick_shader(glsl, fp16_glsl, hlsl, fp16_hlsl, base_name, dx12,
                       dtype == gpu::GpuDType::fp16);
}

} // namespace AI::neural_network::gpu::shaders
