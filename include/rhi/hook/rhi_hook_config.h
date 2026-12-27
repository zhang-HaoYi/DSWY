#pragma once

// ==============================================================================
// include/rhi/hook/rhi_hook_config.h
// rhi::hook 的编译期开关（永远编译，只做开关派生）
//
// 沿用 rhi debug 层的两层纪律（include/rhi/debug/rhi_debug_config.h）：
//   - 开关取自中立头 include/debug/debug_config.hpp 的 DSWY_DEBUG_PROFILE
//     （其派生自 DSWY_V3_PROFILE，缺省 _DEBUG ? 1 : 0；全局走 cmake/Variables.cmake
//     的 DSWY_DEBUG_LAYER）。本层不引入 rhi/debug/rhi_debug_config.h，避免 hook 在
//     关闭态反向拉进 debug 层的 print/追踪宏，保持「默认透明、零成本」。
//   - 规范开关为 DSWY_RHI_HOOK_ENABLE，统合登记于 include/debug/debug_config.hpp；
//     外部定义旧名 RHI_HOOK_ENABLE 由该头别名区封口并直接编译期 #error
//     （与 RHI_DEBUG_ENABLE 同一口径，禁止制造分叉宏）；规范名与 DSWY_DEBUG_PROFILE
//     不等值时同样 #error。
//   - 关闭态（DSWY_RHI_HOOK_ENABLE == 0）：rhi_hook.h 整头为空，平台专属头不被包含，
//     不产生任何钩子槽 / 符号 / 串联依赖。
//
// 三段结构：头文件声明区 -> 变量别名向后兼容区 -> 正文要求合规区
// ==============================================================================

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================
#include "../../debug/debug_config.hpp"

// ==============================================================================
// 变量别名向后兼容区（旧名 RHI_HOOK_ENABLE 由 debug_config.hpp 别名区映射为
// DSWY_RHI_HOOK_ENABLE；外部旧名覆盖在该头触发编译期 #error）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
#if DSWY_RHI_HOOK_ENABLE != 0 && DSWY_RHI_HOOK_ENABLE != 1
#  error "DSWY_RHI_HOOK_ENABLE 只允许 0（关闭）或 1（开启）"
#endif
