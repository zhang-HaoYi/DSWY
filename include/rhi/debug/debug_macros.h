// debug_macros.h - 兼容壳（R1a）：实体已迁走，本头只留一句 include
//
// 方案：docs/compose/plans/2026-11-29-rhi-debug-layer-rework.md §6 R0「两层头分工」
//       + §7.3 偏差台账（R0 修复审查轮裁定）。
//
// ── 为什么本头现在是空的（不是「只多加一句 include」）────────────────────
// 宏层的实体（DSWY_RHI_DEBUG_ENABLE / debug_level / current_debug_level /
// should_log / get_debug_level / set_debug_level / is_debug_enabled /
// RHI_DEBUG_* 与 RHI_TRACE 全部宏体）已经迁移到
// include/rhi/debug/rhi_debug_config.h，本头不再保留任何一份副本。
//
// 这不是风格问题，是硬性事实：R0 修复审查轮实测（方案文件 §7.3 偏差台账
// 「debug_macros.h 必须删除迁走实体」条）——若本头只加一句 #include 而保留原
// 实体，同一个 TU 会炸 10 条 C2011/C2084 重复定义：
//     debug_macros.h(31,12)  error C2011: "rhi::debug::debug_level": "enum" 类型重定义
//     debug_macros.h(122,13) error C2084: 函数 "bool rhi::debug::should_log(...)" 已有主体
//     debug_macros.h(127,13) error C2084: 函数 "void rhi::debug::set_debug_level(...)" 已有主体
//     debug_macros.h(135,20) error C2084: 函数 "rhi::debug::get_debug_level(void)" 已有主体
// 按「实体真正删除、只留 include」的形态两态全绿。
//
// ── 为什么这里不需要整头 #if DSWY_RHI_DEBUG_ENABLE 包裹 ──────────────────────
// 本头已无任何实体。整头包裹的意义是「关闭态让类型/函数/字符串消失」，而这里已经
// 没有可消失的东西；包裹反而会制造「宏层靠这个头被带入」的错觉 ——
// 那正是 R0 记录的第二条硬约束（见下）。
//
// ── 包含序规则（硬性，写给本头的包含者）──────────────────────────────────
// 任何写 RHI_TRACE(...) 的头必须自己直接、无条件包含
// rhi/debug/rhi_debug_config.h，不能指望经过本头（或任何重头）间接带入。
// 实测反证：statistics.h 根本不包含本头，hazard_heavythen_trace.cpp 在
// E0/E1 两态都编不过（C2065 verbose / C3861 RHI_TRACE）。
//
// ── 仍然兼容的旧名字 ─────────────────────────────────────────────────────
// 下列名字在本头包含后照旧可用（定义点已移到宏层，名字与语义不变）：
//   DSWY_RHI_DEBUG_ENABLE、rhi::debug::debug_level、rhi::debug::current_debug_level、
//   rhi::debug::should_log、rhi::debug::get_debug_level、
//   rhi::debug::set_debug_level、rhi::debug::is_debug_enabled、
//   RHI_TRACE、RHI_DEBUG_LOG/WARN/INFO/VERBOSE/ERROR、
//   RHI_DEBUG_API_CALL、RHI_DEBUG_RESOURCE_CREATE、RHI_DEBUG_RESOURCE_DESTROY。
// 其中 RHI_DEBUG_API_CALL 的可变参已去掉（旧声明 (api_name, ...) 的 ...
// 从未被使用，是全仓 47 处调用无一传第二参的死参数）。

#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "rhi_debug_config.h"
// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
