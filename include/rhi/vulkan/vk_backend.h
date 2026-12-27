#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


// ============================================================================
// include/rhi/vulkan/vk_backend.h — Vulkan 后端注册头（T3 骨架 → T4 真实工厂）
//
// 宏语义（与 directx12/dx12_backend.h 的 _WIN32 分支同构）：
//   DSWY_RHI_HAS_VULKAN 由顶层 CMakeLists 在 add_subdirectory(src) 前按
//   「DSWY_RHI_WITH_VULKAN 开关 ON 且 find_package(Vulkan) 成功（vulkan-loader +
//   vulkan-headers）」全局定义，与 src/rhi/vulkan 目标存在条件严格一致
//   （同源同值：DSWY_RHI_VULKAN_ENABLED）⇒ 全部 TU 中本头定义一致、
//   同一 inline 函数处处相同（无 ODR 分裂）。禁止按目标传播该宏。
//   开关 OFF / 依赖缺失 ⇒ 走 #else 空实现分支（模式同 dx12_backend.h:60-101）。
//
// 注册 ≠ 可用（C9）：
//   T3 骨架期工厂抛 backend_not_implemented；T4 起工厂返回真实 vk_context
//   （尚未经 initialize——初始化由调用方触发；创建/初始化失败按 C9 开发期口径
//   直接抛错、不回退）。vk_backend_not_implemented_message 常量保留（T3 语义
//   记录 + 跨构建可用），已不再由工厂抛出。
//
// 本头保持「不包含任何 Vulkan SDK 头」（T3 不变量）：真实工厂以
// detail::create_vk_context_instance() 声明 + src/rhi/vulkan 实现的转发方式落地，
// 既有包含方（backend_registry / force_register_all / 测试）零连带。
// ============================================================================

#if defined(DSWY_RHI_HAS_VULKAN)

#include "../backend_registry.h"
#include "../../config.hpp"
#include "../context.h"
#include <memory>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace vulkan {

    static constexpr int vulkan_backend_version_major = 0;
    static constexpr int vulkan_backend_version_minor = 1;
    static constexpr int vulkan_backend_version_patch = 0;

    /**
     * @brief Vulkan 后端特性表（运行时按真实设备能力填充）
     *
     * T4 起：vk_context::initialize() 用 vkQuery_features（vkGetPhysicalDeviceFeatures2
     * 链 Vulkan11/12/13 结构 + 设备扩展枚举）填充本表并经 set_vk_features_cache()
     * 写入进程级缓存；未初始化前（以及不带 vk 构建）恒为全 false——不虚报、
     * 不预设（C14：supports_feature 与本表逐项一致）。
     * 字段取 vk 原生能力词汇（不含 DX12 专属项如 root_signature/sampler_feedback）。
     */
    struct vk_features {
        bool compute_shader = false;
        bool tessellation = false;
        bool geometry_shader = false;
        bool multi_draw_indirect = false;
        bool shader_storage_buffer = false;
        bool uniform_buffer = false;
        bool texture_filter_anisotropic = false;
        bool texture_compression_bc = false;
        bool raytracing = false;
        bool mesh_shader = false;
        bool conservative_rasterization = false;
        bool timeline_semaphore = false;
        bool descriptor_indexing = false;
        bool dynamic_rendering = false;
    };

    /// 特性表进程级缓存（inline 函数局部静态：跨 TU 同址、无静态初始化顺序
    /// 问题、无 ODR 分裂）。vk_context::initialize() 成功后写入；查询方经
    /// get_vk_features() 读取。context shutdown 后保留最后一次查询结果
    /// （设备能力在进程内不随上下文开关变化）。
    inline vk_features& vk_features_cache_storage() {
        static vk_features f{};
        return f;
    }

    /// 写入特性表缓存（vk_context::initialize 调用；头文件侧单一事实源）
    inline void set_vk_features_cache(const vk_features& f) {
        vk_features_cache_storage() = f;
    }

    /// 读取特性表（未初始化 = 全 false，诚实口径）
    inline vk_features get_vk_features() {
        return vk_features_cache_storage();
    }

    /// T4：真实 vk_context 创建入口（实现位于 src/rhi/vulkan/vk_backend_register.cpp，
    /// 需要 Vulkan SDK 头 ⇒ 本头保持「不包含任何 Vulkan SDK 头」的 T3 不变量，
    /// 以声明+转发方式落地工厂，vk_backend.h 的既有包含方零连带）。
    /// 不带 vk 构建不声明本符号（宏裁剪，与注册符号同款）。
    namespace detail {
        DSWY_API std::unique_ptr<context> create_vk_context_instance();
    }

    /**
     * @brief 注册≠可用信号文案（C9；T3 骨架期语义记录）
     *
     * T4 起工厂不再抛出本文案（已改为返回真实 vk_context）；常量保留供
     * 跨构建比较与历史语义记录。文案不含 "未注册" 子串且带
     * backend_not_implemented 标记。常量在非 Vulkan 构建分支同样定义。
     */
    inline constexpr const char* vk_backend_not_implemented_message =
        "backend_not_implemented: Vulkan 后端已注册但尚未实现（T3 骨架期，功能自 T4 起落地）";

    // 显式注册入口（inline 版，供头文件场景直接调用；与 register_backend()
    // 纯函数同源——src/rhi/vulkan/vk_backend_register.cpp 直接转发到本函数）。
    // 不定义静态自动注册实例：静态对象可能被链接器剥离，且与
    // "先调用后可用"语义冲突。统一入口见 rhi::force_register_all()，
    // 未显式调用时由 backend_registry::instance() 首用防御补齐。
    // 幂等：backend_registry::register_backend 为 emplace，重复调用无副作用。
    inline void register_vulkan_backend() {
        backend_registry::instance().register_backend(
            backend_type::vulkan,
            []() -> std::unique_ptr<context> {
                // T4 起：工厂创建真实 vk_context（尚未经 initialize——与 context.h
                // 工厂语义一致，初始化由调用方/context_factory::create_with_fallback
                // 触发）。创建/初始化失败按 C9 开发期口径直接抛错、不回退。
                return detail::create_vk_context_instance();
            }
        );
    }

}

    /// 直接创建 Vulkan 上下文的便捷入口（T4 起返回真实 vk_context，未 initialize）
    inline std::unique_ptr<context> create_vulkan_context() {
        return vulkan::detail::create_vk_context_instance();
    }

}

#else // ── 非 Vulkan 构建：空实现分支（模式同 directx12/dx12_backend.h:60-101）──

#include "../backend_registry.h"
#include "../../config.hpp"
#include "../context.h"
#include <memory>

namespace rhi {
namespace vulkan {

    static constexpr int vulkan_backend_version_major = 0;
    static constexpr int vulkan_backend_version_minor = 0;
    static constexpr int vulkan_backend_version_patch = 0;

    struct vk_features {
        bool compute_shader = false;
        bool tessellation = false;
        bool geometry_shader = false;
        bool multi_draw_indirect = false;
        bool shader_storage_buffer = false;
        bool uniform_buffer = false;
        bool texture_filter_anisotropic = false;
        bool texture_compression_bc = false;
        bool raytracing = false;
        bool mesh_shader = false;
        bool conservative_rasterization = false;
        bool timeline_semaphore = false;
        bool descriptor_indexing = false;
        bool dynamic_rendering = false;
    };

    inline vk_features get_vk_features() {
        return vk_features{};
    }

    /// 同样定义信号常量（跨构建可用；本构建下 vulkan 不会被注册）
    inline constexpr const char* vk_backend_not_implemented_message =
        "backend_not_implemented: Vulkan 后端已注册但尚未实现（T3 骨架期，功能自 T4 起落地）";

    // 空构建下无任何注册动作：DSWY_RHI_HAS_VULKAN 未定义 ⇒
    // backend_registry / force_register_all 不会引用 rhi::vulkan 符号
    inline void register_vulkan_backend() {
    }

}

    inline std::unique_ptr<context> create_vulkan_context() {
        return nullptr;
    }

}

#endif
