#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


// dx12_present_hook.h - DX12 present 前的整帧回读（平台专属，受 #if 门控）
//
// 用法：本头只声明函数；由 dswy_rhi_hook 实现（src/rhi/hook/rhi_hook_dx12.cpp）。
// 仅当 DSWY_RHI_HOOK_ENABLE == 1 且编译平台为 Windows 时，由 rhi_hook.h 包含。
// 关闭态本头整体为空，不产生任何符号。
//
// 抓帧路径（参考 include/rhi/directx12/dx12_texture_staging.h 与
// include/rhi/directx12/dx12_context.h 的 present / readback_pixel_debug）：
//   ① 从 dx12_context 取当前回缓冲与原生设备/命令队列；
//   ② PRESENT → COPY_SOURCE 资源屏障（D3D12_PLACED_SUBRESOURCE_FOOTPRINT 求 pitch）；
//   ③ CopyTextureRegion → READBACK 堆 → Map/Unmap 逐行 memcpy 到输出缓冲；
//   ④ COPY_SOURCE → PRESENT 还原，提交命令列表并等待 GPU，恢复回缓冲跟踪状态。
// 全程不改变渲染语义；任何一步失败都返回 unsupported/false 软失败。

#include "../../config.hpp"
#include "rhi_hook_config.h"

#if DSWY_RHI_HOOK_ENABLE && (defined(_WIN32) || defined(_WIN64))

#include "rhi_hook_types.h"
#include "rhi_hook.h"   // present_hook 函数形态（whole-head 已在 #if 内）
#include <memory>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {

class context; // 前向声明，避免拉入 dx12_context.h（平台 SDK 头封在 .cpp）

namespace hook {

    /// 用 DX12 后端上下文抓一帧（内部 dynamic_cast 到 dx12_context）。
    /// @param ctx          当前 rhi 上下文（必须 actual 为 dx12_context）
    /// @param frame_number 透传到输出快照的帧号
    /// @return 结果快照；非 DX12 上下文或任何失败 → status = unsupported
    DSWY_API frame_capture capture_frame_dx12(context* ctx, uint64_t frame_number);

    /// 构造一个「DX12 默认钩子」函数对象（供 install_default_hook 使用）。
    /// 返回空函数表示本构型无 DX12 抓帧能力（软失败）。
    DSWY_API present_hook make_dx12_hook();

} // namespace hook
} // namespace rhi

#endif // DSWY_RHI_HOOK_ENABLE && Windows
