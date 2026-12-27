#pragma once

// rhi_hook_config.h - rhi::hook 的编译期开关（永远编译，只做开关派生）
//
// 沿用 rhi debug 层的两层纪律（include/rhi/debug/rhi_debug_config.h）：
//   · 开关取自中立头 MYLIB_DEBUG_PROFILE（其派生自 MYLIB_V3_PROFILE，
//     缺省 _DEBUG ? 1 : 0；全局走 cmake/Variables.cmake 的 MYLIB_DEBUG_LAYER）。
//     本层不引入 rhi/debug/rhi_debug_config.h，避免 hook 在关闭态反向拉进
//     debug 层的 print/追踪宏，保持「默认透明、零成本」。
//   · 外部 #define RHI_HOOK_ENABLE 直接编译期 #error（与 RHI_DEBUG_ENABLE
//     封死覆盖口的口径一致），禁止制造分叉宏。
//   · 关闭态（RHI_HOOK_ENABLE == 0）：rhi_hook.h 整头为空，平台专属头不被
//     包含，不产生任何钩子槽 / 符号 / 串联依赖。

#include "../../debug/debug_config.hpp"

#ifdef RHI_HOOK_ENABLE
#  error "RHI_HOOK_ENABLE 禁止外部覆盖：请走统一 cmake 入口 -DMYLIB_DEBUG_LAYER=ON（cmake/Variables.cmake）"
#endif
#define RHI_HOOK_ENABLE MYLIB_DEBUG_PROFILE

#if RHI_HOOK_ENABLE != 0 && RHI_HOOK_ENABLE != 1
#  error "RHI_HOOK_ENABLE 只允许 0（关闭）或 1（开启）"
#endif
