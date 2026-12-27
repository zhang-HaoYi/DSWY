// profile_switch.h - V3 执行器性能调试层编译期开关（T2 / R1a 迁移定义点）
//
// 用户裁定（方案 §4 关键决策第一条）：调试层开关是头里的宏，不经 CMake option，
// 避免触碰顶层 CMakeLists / cmake/ 禁区。与 T1 的 MYLIB_PERF_PROFILE 同一思路。
//
// ── R1a 改动（方案 2026-11-29-rhi-debug-layer-rework §4「调试联动」）─────────
// MYLIB_V3_PROFILE 的定义点已迁移到中立头 include/debug/debug_config.hpp：
// rhi 自己的调试层需要同一个开关（RHI_DEBUG_ENABLE 缺省取自该中立头派生的
// MYLIB_DEBUG_PROFILE），而宏是 TU 局部的 —— 若让本头去 #define
// RHI_DEBUG_ENABLE，只有包含本头的 v3 TU 能看到，rhi 的 TU 看不到，同一个 inline
// 类型/函数在不同 TU 会编译出不同定义（ODR 违规）；而且方向会变成 rhi → AI（违反 C1）。
// 所以定义点提到中立头，本头改为只包含它。
//
// 使用语义不变：本头的使用者照旧看到 MYLIB_V3_PROFILE，0 = 关闭、1 = 开启，
// 仍然保留 0/1 合法性自检（自检实现随定义点一起迁到中立头）。
//
//  语义变化点（R1a 明确标注）：缺省值从「恒 0」改为「_DEBUG ? 1 : 0」。
//   · 旧：本头 #define MYLIB_V3_PROFILE 0 ⇒ 任何构型都不定义开关 ⇒ 调试层恒关闭；
//   · 新：Debug 构型（_DEBUG 由 /MDd、/MTd、/LDd 定义）⇒ 1 ⇒ 调试层开启；
//         Release 构型 ⇒ 0 ⇒ 与旧行为一致。
//   要恢复「全构型关闭」：把 include/debug/debug_config.hpp 里的 1 改回 0。
//   影响面（哪些 TU/构型真的由关变开）见方案文件
//   docs/compose/plans/2026-11-29-rhi-debug-layer-rework.md §6 R1（R1a 阶段）。
//
// 用法（不新增 CMake option、不加 -D、不改缓存）：
//   · 关闭：在 include/debug/debug_config.hpp 里把主开关写成 0（或用构型的
//     _DEBUG 状态决定）；
//   · 开启：同上写成 1，重建 mylib_ai_neural_network_v3_executor 与目标可执行，
//     并在入口 cpp（demo / 测试的 main 所在 TU）声明调试层静态实例：
//         MYLIB_V3_PROFILE_DECLARE_LAYER(g_v3_profile);
//
// 关闭态零开销的保证方式见 profile_layer.h 的文件头。

#pragma once

// 定义点：中立主开关（只含预处理器逻辑，零 rhi/AI 依赖）。
// 相对路径核对：本文件在 include/AI/neural_network/v3/run/ 下，
// 需要上溯 4 级到 include/ ⇒ ../../../../debug/debug_config.hpp。
//   run -> v3 -> neural_network -> AI -> include
#include "../../../../debug/debug_config.hpp"

// 合法性自检的实现已随定义点迁到中立头（那里对 MYLIB_V3_PROFILE 与
// MYLIB_DEBUG_PROFILE 各做一次 0/1 校验），本头不再重复定义，避免两处漂移。
