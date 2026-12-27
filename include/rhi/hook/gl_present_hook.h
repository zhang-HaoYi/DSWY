#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


// gl_present_hook.h - OpenGL present 前的整帧回读（平台专属，受 #if 门控）
//
// 用法：本头只声明函数；由 dswy_rhi_hook 实现（src/rhi/hook/rhi_hook_gl.cpp）。
// 仅当 DSWY_RHI_HOOK_ENABLE == 1 且本构建含 OpenGL 后端（DSWY_RHI_HAS_OPENGL）时，
// 由 rhi_hook.h 包含。关闭态本头整体为空。
//
// 抓帧路径（参考 include/rhi/opengl/gl_context.h 的 present 与
// include/rhi/opengl/gl_device.h 的 gl_swapchain_texture::readback_pixels）：
//   gl_context::make_current_on_thread() 绑上下文 → glReadPixels 从绑定的默认
//   帧缓冲读出 RGBA8 → 逐行写入输出缓冲。不改变当前帧缓冲绑定与像素存储模式。

#include "../../config.hpp"
#include "rhi_hook_config.h"

#if DSWY_RHI_HOOK_ENABLE && defined(DSWY_RHI_HAS_OPENGL)

#include "rhi_hook_types.h"
#include "rhi_hook.h"   // present_hook 函数形态（whole-head 已在 #if 内）

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {

class context; // 前向声明，GL SDK 头封在 .cpp

namespace hook {

    /// 用 OpenGL 后端上下文抓一帧（内部 dynamic_cast 到 gl_context）。
    /// @param ctx          当前 rhi 上下文（必须 actual 为 gl_context）
    /// @param frame_number 透传到输出快照的帧号
    /// @return 结果快照；非 GL 上下文或任何失败 → status = unsupported
    DSWY_API frame_capture capture_frame_gl(context* ctx, uint64_t frame_number);

    /// 构造一个「GL 默认钩子」函数对象（供 install_default_hook 使用）。
    DSWY_API present_hook make_gl_hook();

} // namespace hook
} // namespace rhi

#endif // DSWY_RHI_HOOK_ENABLE && DSWY_RHI_HAS_OPENGL
