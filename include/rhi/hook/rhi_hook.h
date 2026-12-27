#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


/**
 * @file rhi_hook.h
 * @brief rhi 侧图形 API present 抓帧钩子（原子槽，默认透明、显式安装）
 *
 * 方案：docs/compose/plans/2026-12-18-CV截图函数重写与RHI图形API钩子联合开发.md
 * §6 T2 / C16；用户裁定 Q5 / 新增依赖 3（代码风格与引用融入现有 rhi）。
 *
 * ── 这是「接在 rhi 既有 present 路径上的钩子槽」，不是平行抽象 ─────────────
 * 复用现有 rhi 抽象：后端类型用 rhi::backend_type（include/rhi/types.h），
 * 后端能力经 rhi::backend_registry / rhi::context_factory 识别，上下文用
 * rhi::context（include/rhi/context.h），设备用 rhi::device（include/rhi/device.h），
 * 交换链用 rhi::swapchain（include/rhi/resources.h）。钩子本身只提供「进程唯一
 * 的原子快照槽 + 抓帧入口」，不另立一套 present/context 抽象。
 *
 * ── 默认透明、显式安装 ─────────────────────────────────────────────────────
 * 槽位为 std::atomic<std::shared_ptr<const present_hook>>：未安装（默认）时
 * present 抓帧入口返回空快照（capture_status::unsupported），对现有 present
 * 行为零影响；install_present_hook 显式安装才生效，传 nullptr 卸载。
 * 读写均为原子快照（install/get 与 backend_registry / context_provider_slot
 * 同款纪律：写侧换指针、读侧取快照，与并发换槽无数据竞争）。
 *
 * ── 关闭态（DSWY_RHI_HOOK_ENABLE == 0）整头为空 ────────────────────────────────
 * 不产生槽、不产生符号；平台专属头由本头 #if 门控包含。
 *
 * @see rhi::debug::context_wrap_slot / install_context_wrapper（include/rhi/debug/debug_hook.h）
 * @see rhi::context_provider_slot / set_context_provider（include/rhi/context.h）
 * @see rhi::hook::frame_capture（include/rhi/hook/rhi_hook_types.h）
 */

#include "../../config.hpp"
#include "rhi_hook_config.h"

#if DSWY_RHI_HOOK_ENABLE // whole-head wrap: closed state => hook API empty

#include "rhi_hook_types.h"
#include "../context.h"       // rhi::context / context_factory（复用现有抽象）
#include "../backend_registry.h"

#include <atomic>
#include <functional>
#include <memory>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace hook {

    /// present 抓帧钩子函数形态：吃进当前 rhi 上下文与帧号，吐出一帧原始像素快照。
    /// 钩子实现通过 context 向下取 device / swapchain，不依赖 CV / OpenCV。
    using present_hook = std::function<frame_capture(context*, uint64_t)>;

    /// 进程级 present 钩子槽（inline 函数局部静态 = 全程序唯一，无 ODR 分裂）
    /// 与 rhi::context_provider_slot 同款「原子 shared_ptr 快照」手法。
    inline std::atomic<std::shared_ptr<const present_hook>>& present_hook_slot() {
        static std::atomic<std::shared_ptr<const present_hook>> slot{};
        return slot;
    }

    /// 快照读取当前钩子（线程安全）：非空 = 已安装，调用方持强引用直至用完。
    inline std::shared_ptr<const present_hook> get_present_hook() {
        return present_hook_slot().load(std::memory_order_acquire);
    }

    /// 安装 present 钩子（传空函数即卸载 = 回到「零影响」旧行为）。线程安全原子换槽。
    inline void install_present_hook(present_hook fn) {
        std::shared_ptr<present_hook> next;
        if (fn) {
            next = std::make_shared<present_hook>(std::move(fn));
        }
        present_hook_slot().store(
            std::shared_ptr<const present_hook>(std::move(next)),
            std::memory_order_release);
    }

    /// 当前是否已安装钩子（快照语义，与 install 并发无数据竞争）。
    inline bool is_present_hook_installed() {
        return static_cast<bool>(get_present_hook());
    }

    /**
     * @brief 抓帧统一入口（钩子已安装时经钩子执行，否则软失败）
     *
     * 典型用法：在引擎 present 调用点之前调用本函数。未安装钩子时返回
     * status = unsupported 的空快照，对现有 present 行为零影响；安装后由钩子
     * 按 backend 下探 device/swapchain 完成 CopyTextureRegion/glReadPixels 抓帧。
     *
     * @param ctx          当前 rhi 上下文（可为空 = 无 GPU 上下文 → 软失败）
     * @param frame_number 调用方给的帧号（钩子可忽略、自维护，也可直接透传）
     * @return 一帧原始像素快照；见 frame_capture.status
     */
    DSWY_API frame_capture capture_present_frame(context* ctx, uint64_t frame_number);

    /**
     * @brief 用注册表探测后端可用性后，为指定后端安装默认钩子（DX12/GL）
     *
     * 依附 backend_registry 纪律：未注册的后端不安装，返回 false；注册但
     * 未实现（如 Vulkan）也返回 false（软失败）。安装后可用 capture_present_frame
     * 抓帧。与底层实现同源一一对应（DX12/GL 的平台实现见对应头）。
     *
     * @param type 期望后端（backend_type::directx12 / opengl）
     * @return true 已安装；false 该后端无可用抓帧实现（软失败，不改变槽位）
     */
    DSWY_API bool install_default_hook(backend_type type);

} // namespace hook
} // namespace rhi

// 平台专属头放在 present_hook 定义之后（它们声明的函数返回/接收该类型）。
// Vulkan 目前 swapchain 未实现：只保留接口软失败，不提供平台专属抓帧头。
#if defined(_WIN32) || defined(_WIN64)
#  include "dx12_present_hook.h"   // DX12 present 前 CopyTextureRegion → READBACK → Map
#endif
#if defined(DSWY_RHI_HAS_OPENGL)
#  include "gl_present_hook.h"     // GL glReadPixels 抓帧
#endif

#endif // DSWY_RHI_HOOK_ENABLE -- whole-head wrap end
