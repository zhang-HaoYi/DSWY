// debug_profile.h - 中立调试主开关（唯一定义点，R1a）
//
// 方案：docs/compose/plans/2026-11-29-rhi-debug-layer-rework.md §4「调试联动」+ §6 R1。
//
// ── 为什么需要这个头（问题的形状）──────────────────────────────────────────
// rhi 自己的调试层要一个编译期开关 RHI_DEBUG_ENABLE，AI v3 执行器要一个
// MYLIB_V3_PROFILE。想让「打开 AI 调试层」时 rhi 追踪也一起编进来，不能让
// profile_switch.h 去 #define RHI_DEBUG_ENABLE：
//   · 宏是 TU 局部的。profile_switch.h 只被 v3 的 TU 包含，rhi 自己的 TU 看不到；
//     于是同一个 inline 类型/函数在不同 TU 会编译出不同定义 —— ODR 违规（链接期
//     怪象），比不生效更糟。
//   · 方向会变成 rhi → AI，违反 C1（rhi 零 AI 依赖）。
//   · 运行期 bool 门（set_enabled()）又比不上 #if 整段剔除 —— 用户已裁定不走那条路。
//
// 可行解（本文件）：把主开关的定义点提到两边都能包含的中立头。
//   · 这里定义 MYLIB_V3_PROFILE（沿用 AI 侧旧名，语义不变：0 关 / 1 开）；
//   · 这里派生 MYLIB_DEBUG_PROFILE；
//   · rhi/debug/rhi_debug_config.h 的 RHI_DEBUG_ENABLE 缺省取自 MYLIB_DEBUG_PROFILE；
//   · AI/neural_network/v3/run/profile_switch.h 改为只包含本头（保留 0/1 自检）。
// ⇒ 一处 MYLIB_V3_PROFILE=1，两个调试层同时编译开启；零 rhi→AI 依赖、零运行期分支。
//
// ── C1 边界（硬性）────────────────────────────────────────────────────────
// 本头只含预处理器逻辑：不包含任何头（rhi/、AI/ 一律禁止，标准库也不需要），
// 不含命名空间、不含类型、不含函数。谁包含它都不会被拖入任何依赖。
//
// ── 缺省值 ────────────────────────────────────────────────────────────────
// MYLIB_V3_PROFILE 缺省 = _DEBUG ? 1 : 0（Debug 构型开、Release 构型关）。
// 注意这是相对 AI 侧旧实现（profile_switch.h 原缺省恒 0）的语义变化点：
//   · 旧：任何构型都不定义 ⇒ 恒 0 ⇒ 调试层关闭（Debug 也关）；
//   · 新：Debug 构型（_DEBUG 由 /MDd、/MTd、/LDd 定义）⇒ 1 ⇒ 调试层开启。
// 影响面（Debug 构型的 v3 执行器/GPU 执行器/调试层 TU 由关闭态翻为开启态）逐 TU
// 记录在方案文件 docs/compose/plans/2026-11-29-rhi-debug-layer-rework.md §6 R1。
// 要恢复「全构型关闭」的旧行为：把下面的 1 改回 0。
//
// ── 关闭态零成本 ─────────────────────────────────────────────────────────
// 关闭态下两个宏都展开成字面量 0，只参与 #if；不含任何符号、字符串、类型。

#pragma once

// ════════════════════════════════════════════════════════════════════════════
// 主开关：MYLIB_V3_PROFILE（0 = 关闭，1 = 开启）
// ════════════════════════════════════════════════════════════════════════════
// 保留 #ifndef ⇒ 外部（命令行 / 上层头）已定义时以它为准，不在本头强行覆盖。
#ifndef MYLIB_V3_PROFILE
#  ifdef _DEBUG
#    define MYLIB_V3_PROFILE 1
#  else
#    define MYLIB_V3_PROFILE 0
#  endif
#endif

// 合法性自检：只接受 0/1（写错值 = 编译期确定性报错，而不是静默当成「未定义」）。
// 写法沿用 profile_switch.h 的原始 #error 形态（语义未变）。
#if MYLIB_V3_PROFILE != 0 && MYLIB_V3_PROFILE != 1
#  error "MYLIB_V3_PROFILE 只允许 0（关闭）或 1（开启）"
#endif

// ════════════════════════════════════════════════════════════════════════════
// 派生开关：MYLIB_DEBUG_PROFILE（所有中立调试设施的开关，rhi 侧取它）
// ════════════════════════════════════════════════════════════════════════════
// 严格派生（不提供独立覆盖）：这样「一处 MYLIB_V3_PROFILE 同时开关两个调试层」是
// 结构性保证，而不是约定；否则两个宏可能取不同值，联动就名存实亡。
// 独立覆盖的代价是 ODR 风险（见文件头），所以这里选择不留口子。
#define MYLIB_DEBUG_PROFILE MYLIB_V3_PROFILE

#if MYLIB_DEBUG_PROFILE != 0 && MYLIB_DEBUG_PROFILE != 1
#  error "MYLIB_DEBUG_PROFILE 只允许 0（关闭）或 1（开启）；本宏由 MYLIB_V3_PROFILE 派生，不要单独定义"
#endif
