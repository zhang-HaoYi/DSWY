// sm610_env.h - SM 6.10 LinAlg 能力轴环境开关与可用性缓存（T16）
//
// 独立于 fp16/native 轴（fp16_env.h）：
// - RHI_SM610_LINALG 环境开关缺省关闭（未设 / 0 / 其他非真值）；开关关闭时
//   选择层与 dx12_shader 编译链都不进入 SM 6.10 路径，既有 cs_5_1 / cs_6_2
//   行为逐字不变。
// - 可用性缓存（-1=未探测 / 0=不可用 / 1=可用）由 rhi::probe_dx12_sm610_linalg()
//   （dx12_shader.h，DXC 1.10 静态编译 cs_6_10 + dx/linalg 最小着色器）写入；
//   也可由测试/诊断覆写强制取 0/1。未探测按不可用处理（安全回退）。
// - 本头零 Windows 依赖：include/AI 的着色器选择层可直接包含，避免反复拖入
//   windows.h / dxcapi.h 头链。
// - 动态设备能力（D3D12_FEATURE_LINEAR_ALGEBRA_SUPPORT 等）需驱动 635.05 才
//   实际可用；本头只缓存 DXC 静态编译能力，设备侧查询见 dx12_device.h 的
//   query_shader_capabilities() 与 supports_capability 扩展键。

#pragma once

#include <atomic>
#include <string>

#include "fp16_env.h"  // 复用 mylib::debug::env_on 与 fp16 轴口径

namespace rhi {

// 进程级开关：静态初始化期读取一次（同 RHI_FP16_LEGACY_FP32 口径）。
inline bool sm610_linalg_enabled = mylib::debug::env_on("RHI_SM610_LINALG");

// 测试/反证覆写：-1=自动（缺省），0=强制不可用，1=强制可用。
inline std::atomic<int> g_dx12_sm610_linalg_avail_override{-1};
// 真实探测结果缓存：-1=未探测，0=不可用，1=可用。
inline std::atomic<int> g_dx12_sm610_linalg_avail_cache{-1};

// 探测钩子：由后端/测试安装（函数体调用 probe_dx12_sm610_linalg 并写缓存）。
using sm610_linalg_probe_fn = bool (*)(void);
inline std::atomic<sm610_linalg_probe_fn>& dx12_sm610_linalg_probe_hook() {
    static std::atomic<sm610_linalg_probe_fn> fn{nullptr};
    return fn;
}

// 可用性查询：覆写优先；未探测按 false（安全方向）。
inline bool dx12_sm610_linalg_available() {
    const int ov = g_dx12_sm610_linalg_avail_override.load(std::memory_order_relaxed);
    if (ov >= 0) return ov == 1;
    return g_dx12_sm610_linalg_avail_cache.load(std::memory_order_relaxed) == 1;
}

// 惰性查询：未探测且钩子在场时探一次（对齐 fp16 轴的 R2 惰性口径）。
inline bool dx12_sm610_linalg_available_lazily() {
    const int ov = g_dx12_sm610_linalg_avail_override.load(std::memory_order_relaxed);
    if (ov >= 0) return ov == 1;
    if (g_dx12_sm610_linalg_avail_cache.load(std::memory_order_relaxed) < 0) {
        if (auto fn = dx12_sm610_linalg_probe_hook().load(std::memory_order_relaxed)) {
            fn();
        }
    }
    return g_dx12_sm610_linalg_avail_cache.load(std::memory_order_relaxed) == 1;
}

// name 标记：cfg.name 含 "_sm610" 后缀 ⇒ 该变体走 SM 6.10 编译/选择路径。
inline bool name_is_sm610(const std::string& name) {
    return name.find("_sm610") != std::string::npos;
}

} // namespace rhi
