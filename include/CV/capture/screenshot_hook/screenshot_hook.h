/**
 * @file screenshot_hook.h
 * @brief CV 与 rhi::hook 联合截图统一入口（聚合链接库 dswy_cv_screenshot_hook）
 *
 * 本头只提供两类入口：
 *   ① 与 CV 侧完全同签名的 grab_screenshot 转发入口——同一 API 传不同
 *      capture_scheme 即可切换 gdi/gdi_plus/bitblt/dx12/opengl/vulkan 六值；
 *   ② 带 rhi::context* 的便捷入口 grab_screenshot_with_context，以及进程级
 *      context* 注入槽 set_active_context / get_active_context。
 *
 * 联合构建下，dx12/opengl/vulkan 三键由本库的覆盖工厂经 rhi present 钩子抓帧
 * 并转成 cv::Mat（BGR）；gdi/gdi_plus/bitblt 三键保持 T1 内置系统实现不变。
 * 六个 scheme 统一经 runtime::registry::TypeRegistry 无参工厂分派。
 *
 * 关闭态（RHI_HOOK_ENABLE == 0，见 rhi/hook/rhi_hook_config.h）：覆盖工厂仍
 * 注册（保证六值分派面不变），但 rhi 三值走软失败分支返回 unsupported，编译
 * 不依赖任何钩子符号。
 *
 * 范围参数与 scheme 正交：rhi 三值的窗口范围语义由传入的 context 所绑定的
 * present 帧提供（不先抓全屏再裁剪），全屏为默认；见手册易错点。
 */

#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名与 dswy:: 命名空间）
// ==============================================================================


#include "CV/capture/screenshot/screenshot.h"
#include "CV/capture/screenshot/screenshot_scheme.h"

#include <atomic>
#include <cstdint>

// 只前向声明，避免本头把 rhi 实现头拖入消费者依赖面。
namespace rhi {
class context;
}

namespace CV::capture::screenshot_hook {

// 复用 T1 定义在兄弟命名空间 screenshot 的类型，便于本命名空间内直接使用。
using screenshot::capture_request;
using screenshot::capture_scheme;
using screenshot::capture_scope;

// 进程级 context* 注入槽（inline 函数局部静态 = 全程序唯一，无 ODR 分裂）。
// 覆盖工厂无参，从本槽读取当前上下文；与 rhi 既有原子槽同款纪律。
inline std::atomic<rhi::context*>& active_context_slot() noexcept {
    static std::atomic<rhi::context*> slot{nullptr};
    return slot;
}

// 注入当前 rhi 上下文（nullptr 表示清空）。线程安全原子换槽。
DSWY_API void set_active_context(rhi::context* ctx) noexcept;

// 读取当前注入的 rhi 上下文（快照语义）。
DSWY_API rhi::context* get_active_context() noexcept;

// 覆盖工厂是否已安装（幂等标志）。
DSWY_API bool rhi_overrides_installed() noexcept;

// 把 dx12/opengl/vulkan 三键覆盖为「经 rhi present 钩子抓帧转 cv::Mat」的无参
// 工厂（overwrite=true）。首次调用 grab_screenshot 时自动执行，亦可显式调用。
// 幂等：重复调用不重复注册。
DSWY_API dswy::result<void> install_rhi_overrides();

// 与 CV 侧同签名的统一转发入口：六 scheme 经同一 TypeRegistry 分派。
DSWY_API dswy::result<cv::Mat> grab_screenshot(const capture_request& request);
DSWY_API dswy::result<cv::Mat> grab_screenshot(capture_scheme scheme,
                                       const capture_scope& scope);

// 带 rhi 上下文的便捷入口：先把 ctx 注入进程槽，再走同一分派入口。
// 系统三值忽略 ctx（保持 T1 行为）；rhi 三值从槽里取 ctx 抓 present 帧。
DSWY_API dswy::result<cv::Mat> grab_screenshot_with_context(capture_scheme scheme,
                                                    const capture_scope& scope,
                                                    rhi::context* ctx);

// 单调递增帧号源（供覆盖工厂与测试核对帧号透传）。
DSWY_API std::uint64_t next_frame_number() noexcept;

}  // namespace CV::capture::screenshot_hook
