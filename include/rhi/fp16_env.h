// fp16_env.h - fp16/fp32 混合精度 RHI 环境开关与原生 half 可用性基建（P6 阶段 B R1）
//
// 职责（方案 §8.2 / §10 P6 / 交接 §5 T6）：
// - RHI_FP16_LEGACY_FP32 回退开关：进程启动读 env=1 即开（模式同
//   统一 env 原语 dswy::debug::env_on）；开关开 ⇒ AI 着色器选择层绝不选
//   路线 B 原生 half 变体（强制回路线 A _fp16 变体 = fp32 计算 + fp16 存储）。
//   与 TrainConfig::autocast 正交（autocast=0 本就不进变体）。用于路线 B 上线后
//   真机故障的分钟级回退。
// - _fp16_native 着色器名标记识别（name 含标记 ⇒ DX12 compute 走 DXC cs_6_2）。
// - name 提示传递：set_shader 在 create_shader 前经 shader_name_hint_guard 写入
//   config.name，dx12_shader 构造时读取——不动 rhi::device 公有虚接口。
// - DX12 native fp16 可用性缓存位（-1=未探测 / 0=不可用 / 1=可用）：
//   本头零 windows 依赖（compute_shader.h 全体包含者——含 AI 算子 TU——不得被
//   拖入 windows.h/objbase/dxcapi 头链，实测与 winsock2/GLEW 混链冲突）。
//   真实探测 probe_dx12_native_fp16()（LoadLibrary dxcompiler + DxcCreateInstance
//   编译最小 cs_6_2 half 测试，一次性线程安全）实现在 directx12/dx12_shader.h，
//   由探针测试/R2 接线显式调用；未探测 ⇒ 不可用 ⇒ pick 恒回退路线 A（安全方向）。
// - GL native fp16 扩展可用性缓存位（真实扩展探测由探针测试按
//   glew_manager::is_extension_supported 结果写入；缺省 false ⇒ pick 恒回退路线 A）。
//
// 分支隔离（C1 铁律）：本头全部缺省值不改变既有路径——fp16_legacy_fp32 缺省读 env
// （未设 ⇒ false）、两后端可用性缺省不可用；OFF 轨（autocast=0）不触达任何新增分支。

#ifndef DSWY_RHI_FP16_ENV_H
#define DSWY_RHI_FP16_ENV_H

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================

#include <atomic>
#include <cstdlib>
#include "../debug/env.hpp"  // T3：统一 env 解析 dswy::debug::env_on
#include "../debug/debug_config.hpp"
#include <string>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// 本地兼容读取（别名区）：历史无前缀旧键 RHI_FP16_LEGACY_FP32
namespace rhi {
namespace compat {
inline bool fp16_legacy_fp32_env() {
    return dswy::debug::env_on_compat(DSWY_RHI_FP16_LEGACY_FP32, RHI_FP16_LEGACY_FP32);
}
} // namespace compat
} // namespace rhi

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {

// RHI_FP16_LEGACY_FP32：进程启动读 env；也可运行时直接赋值（诊断/A-B/单测，
// 模式同 gl_dispatch_debug_log 等 V1/V2/V3 开关）。
inline bool fp16_legacy_fp32 = ::rhi::compat::fp16_legacy_fp32_env();

// name 标记：name 含 "_fp16_native" ⇒ 该变体走路线 B
// （DX12=DXC cs_6_2 -enable-16bit-types；GL=原生 half 扩展变体，R2 接线）
inline bool name_is_fp16_native(const std::string& name) {
    return name.find("_fp16_native") != std::string::npos;
}

// ===== name 提示（shader 创建链路小改：仅传 name 标记，不动公有虚接口）=====
// set_shader 在 create_shader 前写入 config.name，dx12_shader 构造时读取；
// 由 shader_name_hint_guard 保证异常路径也清空（不留跨着色器污染）。
// thread_local：多线程各自独立、无共享竞争。GL 路径忽略该提示。
inline std::string& pending_shader_name_hint() {
    static thread_local std::string hint;
    return hint;
}

struct shader_name_hint_guard {
    explicit shader_name_hint_guard(const std::string& name) {
        pending_shader_name_hint() = name;
    }
    ~shader_name_hint_guard() { pending_shader_name_hint().clear(); }
    shader_name_hint_guard(const shader_name_hint_guard&) = delete;
    shader_name_hint_guard& operator=(const shader_name_hint_guard&) = delete;
};

// ===== GL native fp16 扩展可用性（缓存位；真实探测见探针测试 / R2 惰性钩子）=====
// 缺省 false = 未探测/不可用 ⇒ pick_shader GL native 轴恒回退路线 A（安全方向）。
inline std::atomic<bool> g_gl_native_fp16_avail{false};
// 【P6-B R2】已探测标志：区分「未探测」与「探测后确认不可用」——惰性探测
// 只在未探测时触发一次钩子；探针测试/钩子处置位。
inline std::atomic<bool> g_gl_native_fp16_probed{false};
inline bool gl_native_fp16_available() {
    return g_gl_native_fp16_avail.load(std::memory_order_relaxed);
}

// ===== 【P6-B R2】原生 half 可用性惰性探测钩子 =====
// 由后端 register_backend() 安装（显式、幂等、零静态初始化——对齐 2026-10-10
// 注册显式化 ADR）；钩子本体只置缓存，重活（GL 扩展查询需 current context、
// DX12 DXC LoadLibrary）延迟到 pick_shader ON 轨首次需要时才执行。
// 缺省 null = 未安装 = 不探测 = 不可用（安全方向，回退路线 A）。
// GL 钩子：glew_manager 扩展查询（GL_NV_gpu_shader5；EXT/AMD 后补）；
// DX12 钩子：probe_dx12_native_fp16()（DXC cs_6_2 预检，一次性）。
using fp16_native_probe_fn = bool (*)(void);
inline std::atomic<fp16_native_probe_fn>& gl_native_fp16_probe_hook() {
    static std::atomic<fp16_native_probe_fn> fn{nullptr};
    return fn;
}
inline std::atomic<fp16_native_probe_fn>& dx12_native_fp16_probe_hook() {
    static std::atomic<fp16_native_probe_fn> fn{nullptr};
    return fn;
}

// ON 轨惰性查询（pick_shader 消费）：已探测即读缓存；未探测且钩子在场则探一次。
// 钩子缺省（未安装）：不置 probed ⇒ 下次重试（null 载入便宜），保持安全方向。
// OFF 轨（fp16=false）与 native 源为空的 pick 调用不触达本函数（分支短路在前）。
inline bool gl_native_fp16_available_lazily() {
    if (g_gl_native_fp16_probed.load(std::memory_order_relaxed)) {
        return g_gl_native_fp16_avail.load(std::memory_order_relaxed);
    }
    if (auto fn = gl_native_fp16_probe_hook().load(std::memory_order_relaxed)) {
        fn();
    }
    return g_gl_native_fp16_avail.load(std::memory_order_relaxed);
}

// ===== DX12 native fp16（DXC）可用性缓存 =====
// 覆写（测试/反证）：-1=自动（缺省），0=强制不可用，1=强制可用。
inline std::atomic<int> g_dx12_native_fp16_avail_override{-1};
// 真实探测结果缓存：-1=未探测，0=不可用，1=可用。
// 由 directx12/dx12_shader.h 的 probe_dx12_native_fp16() 写入（一次性）。
inline std::atomic<int> g_dx12_native_fp16_avail_cache{-1};

// 查询（AI pick 层消费）：覆写优先；未探测 ⇒ false（绝不误选 native）。
// OFF 轨与 native 源为空的 pick 调用不触达本函数（分支短路在前）。
inline bool dx12_native_fp16_available() {
    const int ov = g_dx12_native_fp16_avail_override.load(std::memory_order_relaxed);
    if (ov >= 0) return ov == 1;
    return g_dx12_native_fp16_avail_cache.load(std::memory_order_relaxed) == 1;
}

// 【P6-B R2】ON 轨惰性查询：覆写优先（同上）；缓存未探测（-1）且钩子在场则
// 探一次（钩子本体 = probe_dx12_native_fp16，一次性 call_once + 写缓存）。
inline bool dx12_native_fp16_available_lazily() {
    const int ov = g_dx12_native_fp16_avail_override.load(std::memory_order_relaxed);
    if (ov >= 0) return ov == 1;
    if (g_dx12_native_fp16_avail_cache.load(std::memory_order_relaxed) < 0) {
        if (auto fn = dx12_native_fp16_probe_hook().load(std::memory_order_relaxed)) {
            fn();
        }
    }
    return g_dx12_native_fp16_avail_cache.load(std::memory_order_relaxed) == 1;
}

// dxcapi.h 仅 Windows SDK 提供；探测实现（dx12_shader.h）按此宏守卫编译
#if defined(_WIN32) && defined(__has_include)
#if __has_include(<dxcapi.h>)
#define DSWY_RHI_FP16_HAS_DXC 1
#endif
#endif

} // namespace rhi

#endif // DSWY_RHI_FP16_ENV_H
