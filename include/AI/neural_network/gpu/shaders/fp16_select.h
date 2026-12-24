// fp16_select.h - fp16/fp32 着色器变体多轴选择（backend × 存储精度 × native 计算）
//
// 职责（方案 §3.3 #8 / R6 / §8.2 路线 B）：
// - 每个变体的 cfg.name 必须独立（后缀 `_fp16` / `_fp16_native`）—— set_shader 缓存键
//   name 优先（rhi/compute_shader.h V7 键规则），共名会错命中缓存。
// - 选择逻辑收口为纯函数 pick_shader：调用点只传源 + 基名 + 布尔轴，
//   与「fp32 / fp16 路线 A / native 路线 B × GLSL / HLSL」各象限机械对应。
// - 纯字符串选择 + 可用性查询、零 GPU 上下文依赖 ⇒ 可被 CPU 单测直接断言。
//
// 轴语义（P6 阶段 B R1）：
//   fp16=false ⇒ name ≡ base_name、source ≡ GLSL/HLSL 原版（与改前调用点逐字一致）
//   fp16=true 且 native 源非空 且 非 RHI_FP16_LEGACY_FP32 且后端 native 可用
//             ⇒ name ≡ base_name + "_fp16_native"、source ≡ native 变体（路线 B）
//   其余 fp16=true ⇒ name ≡ base_name + "_fp16"、source ≡ 路线 A 变体（回退）
//   native 形参缺省 nullptr ⇒ 调用点未接 native 时行为与 R1 改前逐位一致。
//
// 分支隔离（C1 铁律）：autocast=0 时调用点的 fp16 轴恒 false ⇒ name/source 与
// 改前逐字相同，缺省路径零变化（native 轴/可用性查询在 fp16=false 时不触达）。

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
#include "rhi/fp16_env.h"  // RHI_FP16_LEGACY_FP32 / native 可用性预检
#include "rhi/sm610_env.h"  // T16：SM 6.10 LinAlg 独立能力轴开关/可用性缓存

namespace AI::neural_network::gpu::shaders {

// 选择结果：源码指针 + 完整 name（直接赋给 rhi::compute_shader_config）
struct ShaderPick {
    const char* source = nullptr;
    std::string name;
};

// 多轴选择核心：
//   native 源缺省 nullptr ⇒ 恒走既有二轴逻辑（行为与 R1 改前逐位一致）
inline ShaderPick pick_shader(const char* glsl, const char* fp16_glsl,
                              const char* hlsl, const char* fp16_hlsl,
                              const std::string& base_name,
                              bool dx12, bool fp16,
                              const char* native_glsl = nullptr,
                              const char* native_hlsl = nullptr) {
    ShaderPick p;
    if (!fp16) {
        // OFF 轨（autocast=0 / dtype=fp32）：与改前逐字一致，不触达 native/可用性
        p.source = dx12 ? hlsl : glsl;
        p.name = base_name;
        return p;
    }
    // ON 轨：路线 B 门 = native 源非空 ∧ 非 LEGACY 回退 ∧ 后端 native 可用
    //（DX12=DXC cs_6_2 预检；GL=原生 half 扩展缓存位；
    //  R2：惰性查询——首次 ON 轨才触发后端钩子探测，OFF 轨零 glGetString/LoadLibrary）
    const char* native_src = dx12 ? native_hlsl : native_glsl;
    if (native_src && native_src[0] != '\0' && !rhi::fp16_legacy_fp32) {
        const bool backend_native_ok =
            dx12 ? rhi::dx12_native_fp16_available_lazily()
                 : rhi::gl_native_fp16_available_lazily();
        if (backend_native_ok) {
            p.source = native_src;
            p.name = base_name + "_fp16_native";
            return p;
        }
    }
    // 路线 A 回退（缺省路径）：fp32 计算 + fp16 存储变体
    p.source = dx12 ? fp16_hlsl : fp16_glsl;
    p.name = base_name + "_fp16";
    return p;
}

// 【T14】路线 B（native half 计算）可用性查询：
//   非 LEGACY 回退 ∧ 后端 native 可用（DX12 = DXC cs_6_2 预检，GL = 原生 half 扩展）。
//   T14 新增的 native-only 快路（无路线 A 等价变体）在调用点用本函数门控：
//   仅当 pick_shader 会选中 `_fp16_native` 时才进入快路，否则走既有回退内核
//   （路线 A / LEGACY / native 不可用 ⇒ 保持 T13 及更早行为）。
inline bool fp16_native_route(bool dx12) {
    if (rhi::fp16_legacy_fp32) return false;
    return dx12 ? rhi::dx12_native_fp16_available_lazily()
                : rhi::gl_native_fp16_available_lazily();
}

// 【T16】SM 6.10 LinAlg 独立能力轴（与 fp16/native 轴正交，缺省关闭）：
//   命中条件 = dx12 ∧ RHI_SM610_LINALG 开 ∧ sm610 源非空 ∧ 后端能力可用
//   命中结果：source = sm610_hlsl；name = 既有 pick 结果 name + "_sm610"
//   （cfg.name 唯一：fp32/_fp16/_fp16_native 任一组合追加 _sm610 都不与既有共名）
//   未命中：逐位返回既有 pick_shader 结果（旧语义零变化）。
//   sm610_hlsl 缺省 nullptr ⇒ 行为与既有二/三轴完全一致。
inline ShaderPick pick_shader_sm610(const char* glsl, const char* fp16_glsl,
                                    const char* hlsl, const char* fp16_hlsl,
                                    const char* sm610_hlsl,
                                    const std::string& base_name,
                                    bool dx12, bool fp16,
                                    const char* native_glsl = nullptr,
                                    const char* native_hlsl = nullptr) {
    ShaderPick legacy = pick_shader(glsl, fp16_glsl, hlsl, fp16_hlsl, base_name,
                                    dx12, fp16, native_glsl, native_hlsl);
    if (!dx12 || !rhi::sm610_linalg_enabled) {
        return legacy;
    }
    if (!sm610_hlsl || sm610_hlsl[0] == '\0') {
        return legacy;
    }
    if (!rhi::dx12_sm610_linalg_available_lazily()) {
        return legacy;
    }
    ShaderPick p;
    p.source = sm610_hlsl;
    p.name = legacy.name + "_sm610";
    return p;
}

// dtype 轴便捷封装：张量存储为 fp16 时选 fp16 变体（native 源缺省不接 ⇒ 行为不变）
inline ShaderPick pick_shader(const char* glsl, const char* fp16_glsl,
                              const char* hlsl, const char* fp16_hlsl,
                              const std::string& base_name,
                              bool dx12, gpu::GpuDType dtype,
                              const char* native_glsl = nullptr,
                              const char* native_hlsl = nullptr) {
    return pick_shader(glsl, fp16_glsl, hlsl, fp16_hlsl, base_name, dx12,
                       dtype == gpu::GpuDType::fp16, native_glsl, native_hlsl);
}

} // namespace AI::neural_network::gpu::shaders
