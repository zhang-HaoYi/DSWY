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
//   · rhi/debug/rhi_debug_config.h 的 RHI_DEBUG_ENABLE 无条件取自 MYLIB_DEBUG_PROFILE
//     （T2 起覆盖口封死，外部 -D 该宏直接 #error）；
//   · AI/neural_network/v3/run/profile_switch.h 改为只包含本头（保留 0/1 自检）。
// ⇒ 一处 MYLIB_V3_PROFILE=1，两个调试层同时编译开启；零 rhi→AI 依赖、零运行期分支。
// 全局置 1 的统一 CMake 入口是 cmake/Variables.cmake 的 MYLIB_DEBUG_LAYER（T2）。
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
//
// ── 怎么手动开（三态）────────────────────────────────────────────────────
// 用户裁定：调试层可手动定义打开，不必强绑 Debug 构型 —— 强绑 Debug 等于把「能否
// 观测」交给构型，Release 下永远无法取证。因此加一个显式强制旋钮
// MYLIB_DEBUG_PROFILE_FORCE，语义三态：
//
//   MYLIB_DEBUG_PROFILE_FORCE 未定义  ⇒ 沿用构型缺省 _DEBUG ? 1 : 0
//                                      （Debug 开、Release 关；与加本旋钮之前逐字一致）
//   MYLIB_DEBUG_PROFILE_FORCE = 1     ⇒ 强制开启：Release 构型也能开，且
//                                      MYLIB_DEBUG_PROFILE 随之 = 1 ⇒ rhi 调试层同步开
//   MYLIB_DEBUG_PROFILE_FORCE = 0     ⇒ 强制关闭：Debug 构型也关 ⇒ rhi 调试层同步关
//
// 开关就是下面这几行里的普通宏：按需把 MYLIB_DEBUG_PROFILE_FORCE 写成 1 或 0
// （或加一行 #define），重建相关目标即可。这是不改缓存、不动 CMake 的手动通道。
// 统一的 CMake 通道（T2 新增）是入口 MYLIB_DEBUG_LAYER（cmake/Variables.cmake）：
// 它经下面 MYLIB_V3_PROFILE 的 #ifndef 通道全局下发 -DMYLIB_V3_PROFILE=1，
// 不手改本头也能开，日常开态取证推荐走入口。
// 用完请改回未定义（或删掉那一行）：留着 1 会把 Release 构型的缺省语义永久改写，
// 后续任何人重建都在「开态」，很容易把调试开销误当成性能基线。
//
// 优先级：外部已定义 MYLIB_V3_PROFILE（见下面 #ifndef）时以外部值为准，
// 本旋钮不覆盖它 —— 外部覆盖是最强的一层，命令行/上层头可以压过它。
// 统一入口 MYLIB_DEBUG_LAYER 正是经这条通道下发，因此入口 ON 时本旋钮的
// 强制关（=0）不生效；两者同时使用请二选一。
//
// ── 关闭态零成本 ─────────────────────────────────────────────────────────
// 关闭态下两个宏都展开成字面量 0，只参与 #if；不含任何符号、字符串、类型。

#pragma once

// ════════════════════════════════════════════════════════════════════════════
// 强制旋钮：MYLIB_DEBUG_PROFILE_FORCE（0 = 强制关，1 = 强制开，未定义 = 跟构型）
// ════════════════════════════════════════════════════════════════════════════
// 用法见文件头「怎么手动开（三态）」。合法性自检与主开关同形态：#ifdef 判定
// 「有没有定义」而非「值真不真」，故 FORCE = 0 与「未定义」是两件不同的事。
#ifdef MYLIB_DEBUG_PROFILE_FORCE
#  if MYLIB_DEBUG_PROFILE_FORCE != 0 && MYLIB_DEBUG_PROFILE_FORCE != 1
#    error "MYLIB_DEBUG_PROFILE_FORCE 只允许 0（强制关）或 1（强制开）；不定义表示跟构型"
#  endif
#endif

// ════════════════════════════════════════════════════════════════════════════
// 主开关：MYLIB_V3_PROFILE（0 = 关闭，1 = 开启）
// ════════════════════════════════════════════════════════════════════════════
// 保留 #ifndef ⇒ 外部（命令行 / 上层头）已定义时以它为准，不在本头强行覆盖。
// 外部覆盖优先级最高：它压过下面的强制旋钮，也压过构型缺省。
#ifndef MYLIB_V3_PROFILE
#  ifdef MYLIB_DEBUG_PROFILE_FORCE
#    define MYLIB_V3_PROFILE MYLIB_DEBUG_PROFILE_FORCE
#  else
#    ifdef _DEBUG
#      define MYLIB_V3_PROFILE 1
#    else
#      define MYLIB_V3_PROFILE 0
#    endif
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
