#pragma once

/**
 * @file force_register_all.h
 * @brief 统一直渲染后端显式注册入口（唯一公开入口）
 *
 * 提供平台无关的 force_register_all() 接口：显式调用各后端的
 * register_backend() 纯函数完成注册，返回已注册的后端数量。
 * 调用方无需了解具体后端类型。
 *
 * ## 实现拓扑（防循环依赖，合库前保持）
 *
 * - 「声明在头、实现随库、最终 exe 解析」：
 *   本头仅前向声明 opengl::register_backend() / directx12::register_backend() /
 *   vulkan::register_backend()，实现分别位于 mylib_rhi_opengl / mylib_rhi_dx12 /
 *   mylib_rhi_vulkan 的 gl_backend_register.cpp / dx12_backend_register.cpp /
 *   vk_backend_register.cpp。
 *   mylib_rhi 不引入对后端库的 CMake 链接依赖，也不依赖任何静态对象
 *   构造时机——注册由本函数与 backend_registry::instance() 的防御路径
 *   显式触发，符号引用本身即把注册 TU 拉进最终链接（不依赖 WHOLE_ARCHIVE）。
 *
 * - 存在性宏 MYLIB_RHI_HAS_OPENGL / MYLIB_RHI_HAS_DX12 / MYLIB_RHI_HAS_VULKAN
 *   由顶层 CMake 在 add_subdirectory(src) 前按「后端是否构建」全局定义，保证
 *   所有 TU 中本函数定义一致（避免按目标传播宏导致同一 inline 函数 ODR 分裂）。
 *
 * ## 幂等
 *
 * register_backend 内部 emplace 幂等：重复调用不重复插入、不告警刷屏。
 * 与 backend_registry::instance() 首用防御路径可任意次序混用。
 *
 * @see rhi::backend_registry::ensure_backends_registered
 */

#include "backend_registry.h"

namespace rhi {

// 各后端注册纯函数的前向声明由 backend_registry.h 提供：
//   namespace opengl    { void register_backend(); }   // mylib_rhi_opengl
//   namespace directx12 { void register_backend(); }   // mylib_rhi_dx12（WIN32）
//   namespace vulkan    { void register_backend(); }   // mylib_rhi_vulkan（开关+依赖门禁）

// ── 兼容声明：历史调用方（tests/rhi 等）直接引用的旧名称 ──
// 等价转发到 register_backend()，实现随各后端库；新代码请用 force_register_all()。
#if defined(MYLIB_RHI_HAS_OPENGL)
namespace opengl { void force_register(); }
#endif
#if defined(MYLIB_RHI_HAS_DX12)
namespace directx12 { void force_register(); }
#endif
#if defined(MYLIB_RHI_HAS_VULKAN)
namespace vulkan { void force_register(); }
#endif

// 注册所有可用（已构建进本工程）后端，返回已注册的后端数量。
// 显式调用是推荐用法；即使忘记调用，backend_registry::instance() 首用时
// 也会经 ensure_backends_registered() 防御性补齐（兜底口径）。
inline int force_register_all() {
    int count = 0;

#ifdef MYLIB_RHI_HAS_OPENGL
    // OpenGL 后端已构建进本工程
    opengl::register_backend();
    count++;
#endif

#if defined(MYLIB_RHI_HAS_DX12)
    // DX12 后端已构建进本工程（WIN32）
    directx12::register_backend();
    count++;
#endif

#if defined(MYLIB_RHI_HAS_VULKAN)
    // Vulkan 后端已构建进本工程（MYLIB_RHI_WITH_VULKAN 开关 + Vulkan 依赖找到）
    // 注册≠可用（C9）：骨架期工厂抛 backend_not_implemented，但注册计数照常计入
    vulkan::register_backend();
    count++;
#endif

    return count;
}

} // namespace rhi
