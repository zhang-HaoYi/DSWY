#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


/**
 * @file rhi_hook_types.h
 * @brief rhi 图形 API 钩子的数据形态与结果码（独立于任何后端 SDK）
 *
 * 本头是 rhi::hook 的最小公共数据面：帧元数据帧号、后端类型映射与抓帧结果。
 * 不引用 OpenCV / CV，不引入任何后端 SDK 头；后端类型直接复用 rhi::backend_type
 * （include/rhi/types.h），不另立平行枚举（方案 C16）。
 *
 * 关闭态（DSWY_RHI_HOOK_ENABLE == 0）：整个 rhi::hook 钩子 API 为空，本头只保留
 * 与后端无关的基础数据形态（帧结果/元数据），便于上层在无钩子构型下仍能
 * 编译出「软失败」分支。平台专属钩子头由 rhi_hook.h 用 #if 门控包含。
 *
 * @see rhi::backend_type
 * @see rhi::hook
 */

#include "../types.h"

#include <cstdint>
#include <vector>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace hook {

    /// 抓帧结果码：unsupported 统一表达「无上下文 / 后端未实现 / 无 GPU 设备」
    enum class capture_status {
        ok,             ///< 抓帧成功，pixels / width / height 有效
        unsupported,    ///< 软失败：无可用上下文或后端未实现（VK / 无 GPU）
        failed          ///< 已安装钩子但底层抓帧调用失败
    };

    /// 一帧原始像素快照：字节 + 宽高 + 后端类型 + 帧号
    /// 像素为后端原生布局（DX12/GL 均为 BGRA/RGBA 8 位，逐行紧密排列），
    /// 上层按 backend_type 决定通道语义；本层不做任何颜色空间转换。
    struct frame_capture {
        std::vector<uint8_t> pixels;      ///< 原始像素字节，长度 = width * height * bytes_per_pixel
        uint32_t width = 0;               ///< 像素宽
        uint32_t height = 0;              ///< 像素高
        backend_type backend = backend_type::none;  ///< 来源后端（复用 rhi::backend_type）
        uint64_t frame_number = 0;        ///< 单调递增帧号
        capture_status status = capture_status::unsupported;  ///< 结果码
    };

} // namespace hook
} // namespace rhi
