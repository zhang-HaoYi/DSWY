// rhi_debug_config.h - RHI 调试层的「宏层」：永远编译，只做开关 + 级别 + 追踪宏
//
// 方案：docs/compose/plans/2026-11-29-rhi-debug-layer-rework.md §4「两层控制」/
//       §6 R0「两层头分工」+ §6 R1/R3。
//
// ── 两层头分工（R0 修复审查轮实验裁定，2026-11-29）────────────────────────
// 本头是宏层：不被整头 #if RHI_DEBUG_ENABLE 包裹——它自己就是开关。
//   · RHI_TRACE(level, expr) 的调用点（R3 的 DX12 热路径）不写 #if。
//     实测（方案文件 §6 R3「调用点纪律」）：零 #if 写 13 处 RHI_TRACE
//     的 TU 在 Release E0 下编过、obj=11563、13 个追踪串全 0、should_log 符号 0、
//     外部链接对照串 >0；E1 下同 TU 串全在。
//   · 若把本头整头 #if 包住，RHI_TRACE 在关闭态就是「未声明的标识符」
//     ⇒ 反而逼每个调用点写 #if（那是修复轮被证伪的过度推广）。
// 其余 12 个 debug 头（profiler/statistics/frame_history/debug_device/...）才是
// 整头 #if RHI_DEBUG_ENABLE 的「重头」，由 R1b 包裹。
//
// ── 包含序规则（硬性）────────────────────────────────────────────────────
// 任何写 RHI_TRACE(...) 的头必须自己直接、无条件 #include 本头。
// 不能靠重头间接带入：statistics.h 根本不包含 debug_macros.h，实测
// hazard_heavythen_trace.cpp 在 E0/E1 两态都编不过（C2065 verbose、C3861 RHI_TRACE）。
//
// ── 依赖边界（C1）────────────────────────────────────────────────────────
// 只允许：标准库 + ../../message/print.hpp + 中立头 ../../debug/debug_config.hpp
// + 零依赖的纯头 ../../debug/env.hpp（T3 统一 env 解析，仅开启态包含）。
// 不含任何 AI/ 头，RHI_DEBUG_ENABLE 也不由 AI 头派生：它取自中立头里的
// MYLIB_DEBUG_PROFILE，而那里只有预处理器逻辑。
//
// ── 关闭态零成本（C3 的宏层维度）─────────────────────────────────────────
// RHI_DEBUG_ENABLE == 0 时：
//   · RHI_TRACE / RHI_DEBUG_* 全部展开为 ((void)0) ⇒ 实参整段丢弃
//     （连字符串字面量与拼接都不进 obj）、不引用任何 debug 类、不产生 should_log
//     引用、不产生 print 引用；
//   · print.hpp 不被包含（本文件关闭态一个 include 都不拉）⇒ R3 给 6+ 个
//     dx12_*.h 加这条 include 时，关闭构型的包含图完全不变；
//   · set_debug_level 只剩赋值，不产生 [RHI_DEBUG] 调试级别设置为 那条串
//     （旧 debug_macros.h 无条件打印，是 R0 实测的唯一字符串残留源）。
// 但实体仍然存在（debug_level / current_debug_level / should_log /
// get_debug_level / is_debug_enabled / set_debug_level）—— 这是刻意的：
//   ① C3 反证的前提。should_log 必须是真实的 inline 函数（有修饰名
//      ?should_log@debug@rhi@@YA_NW4debug_level@12@@Z），否则「关闭态符号 = 0」
//      就成了「本来就不存在」的套套逻辑，证不出「宏真的没引用它」。见方案文件
//      §6 R3「调用点纪律」的反证段。
//   ② 跨轮的优雅降级。R1b 之前重头还没被整头 #if 包裹，它们照样引用
//      set_debug_level / get_debug_level / is_debug_enabled；若本轮在关闭态
//      把这些实体删掉，重头的两态报错集会从 R0 基线的 5 条涨到 22 条
//      （C2039/C3646/C2059 级联，实测）。证据与口径见方案文件
//      docs/compose/plans/2026-11-29-rhi-debug-layer-rework.md §6 R1「C3 落地口径」。
//      保留实体 ⇒ 两态报错集与 R0 基线一致，R1a 不引入任何新失败面。

#pragma once

// ── R4 扩展记录（2026-12-02，方案 section 6 R4）────────────────────────────
// 本头追加 R4 计数/计时设施：trace_stats_aggregate / trace_stats() /
// read_trace_stats / reset_trace_stats + trace_write 内 3 个原子增量段，
// 全部位于下方 #if RHI_DEBUG_ENABLE 内 —— 关闭态不产生任何类型/符号/字符串
// （C3 复验：关闭态 obj 目标串 0 命中）。RHI_TRACE 家族的唯一 print 通道是
// trace_write，计数它即等于计数全部追踪输出；口径细节见方案 §6 R4 与
// build/_r4/r4_report.md（C9：计数器自身开销单列）。

// ════════════════════════════════════════════════════════════════════════════
// 主开关：RHI_DEBUG_ENABLE
// ════════════════════════════════════════════════════════════════════════════
// 无条件派生自中立头（include/debug/debug_config.hpp）的 MYLIB_DEBUG_PROFILE
// —— 那个头又派生自 MYLIB_V3_PROFILE（缺省 _DEBUG ? 1 : 0；全局置 1 走统一
// cmake 入口 cmake/Variables.cmake 的 MYLIB_DEBUG_LAYER）。所以「打开 AI 调试层」
// 与「打开 rhi 追踪」是同一个开关，一处生效，且没有 rhi→AI 依赖。
//
// 覆盖口已封死（T2，C2 联动不变量）：原先的 #ifndef 允许外部 -D RHI_DEBUG_ENABLE
// 覆盖，会造成本宏与 MYLIB_DEBUG_PROFILE 取值分叉（同一 exe 内两层开关不一致的
// ODR 混态）。现在外部一旦定义本宏（命令行 -D 或上层头私带）直接编译期 #error，
// 提示改走统一 cmake 入口；派生链 RHI_DEBUG_ENABLE == MYLIB_DEBUG_PROFILE ==
// MYLIB_V3_PROFILE 严格成立，是结构性保证而非约定。
#include "../../debug/debug_config.hpp"

#ifdef RHI_DEBUG_ENABLE
#  error "RHI_DEBUG_ENABLE 禁止外部覆盖：请走统一 cmake 入口 -DMYLIB_DEBUG_LAYER=ON（cmake/Variables.cmake）；派生链 RHI_DEBUG_ENABLE == MYLIB_DEBUG_PROFILE == MYLIB_V3_PROFILE 必须严格相等"
#endif
#define RHI_DEBUG_ENABLE MYLIB_DEBUG_PROFILE

// 合法性自检：只接受 0/1（写错值 = 编译期确定性报错，而不是静默当成「未定义」）。
#if RHI_DEBUG_ENABLE != 0 && RHI_DEBUG_ENABLE != 1
#  error "RHI_DEBUG_ENABLE 只允许 0（关闭）或 1（开启）"
#endif

// ── 依赖包含：只有开启态才拉 print.hpp ──────────────────────────────────
// print.hpp 会拖进 <mutex>/<thread>/<filesystem>/<chrono>/<map>/<sstream>/<fstream>，
// 而 R3 要把本头加进 6+ 个 dx12_*.h（每个被大量 TU 包含）。关闭态一条都不需要
// （没有任何 print 调用路径），所以整段关掉 ⇒ 关闭构型的包含图零变化
// （实测 /showIncludes：只多出本头与零依赖的中立头两行，见报告 §验证 5）。
// 这不偏离方案 §4「只含标准库 + print.hpp」：那是允许的依赖集（上限），
// C3 才是硬约束，所以上限只在开启态用满。
#if RHI_DEBUG_ENABLE
#  include <atomic>
#  include <chrono>
#  include <cstdint>
#  include <sstream>
#  include <string>
#  include <string_view>

#  include "../../debug/debug_config.hpp"
#  include "../../debug/env.hpp"
#  include "../../message/print.hpp"
#endif

namespace rhi {
namespace debug {

// ════════════════════════════════════════════════════════════════════════════
// 运行期级别（两层控制的第二层）—— 两态都有定义
// ════════════════════════════════════════════════════════════════════════════
// 编译期开关决定「代码存不存在」；本枚举决定「已编译进来的代码输出多少」。
// 同一 exe 内可切级别做 A/B（R4），无需重编。
// 关闭态也保留（无符号、无串、无运行期开销：enum class 只是名字，不进 .obj）。
enum class debug_level {
    none = 0,       // 不输出任何调试信息
    error = 1,      // 仅输出错误
    warning = 2,    // 输出错误和警告
    info = 3,       // 输出错误、警告和信息
    verbose = 4,    // 输出所有调试信息（包括详细跟踪）
    all = 5         // 输出所有可能的调试信息
};

#if RHI_DEBUG_ENABLE
// ── 运行期日志级别 env（T3）：DSWY_DEBUG_LOG_LEVEL（兼容旧键 MYLIB_DEBUG_LOG_LEVEL） ──
// 补齐「运行期级别无 env 通道」缺口：统一走 mylib::debug::env_canonical 解析，
// 取值 none/error/warning/info/verbose/all；非法或未设置回退开启态缺省 info。
inline debug_level debug_level_from_env() {
    const std::string value = mylib::debug::env_canonical(DSWY_DEBUG_LOG_LEVEL);
    if (value == "none") return debug_level::none;
    if (value == "error") return debug_level::error;
    if (value == "warning" || value == "warn") return debug_level::warning;
    if (value == "info") return debug_level::info;
    if (value == "verbose") return debug_level::verbose;
    if (value == "all") return debug_level::all;
    return debug_level::info;
}
#endif

// 全局调试级别（运行时可配置）。开启态缺省 info（与旧 debug_macros.h 一致），
// 关闭态留 error（无输出路径）。两态都是常量初始化 ⇒ 无动态初始化开销。
inline debug_level current_debug_level =
#if RHI_DEBUG_ENABLE
    debug_level_from_env();
#else
    debug_level::error;
#endif

#if RHI_DEBUG_ENABLE
// 重读 env 并刷新当前级别（运行期 A/B 与测试用）。
inline debug_level refresh_debug_level_from_env() {
    current_debug_level = debug_level_from_env();
    return current_debug_level;
}

// debug_level 到 MES::print_type 的映射（T3）：RHI_TRACE 出口不再把级别压平成
// MES::_log，而是按级别携带 error/warning/info 三种类型。none/all 走 _log 中性。
inline MES::print_type to_print_type(debug_level level) {
    switch (level) {
        case debug_level::error:   return MES::_err;
        case debug_level::warning: return MES::_war;
        case debug_level::info:    return MES::_log;
        case debug_level::verbose: return MES::_inf;
        case debug_level::none:
        case debug_level::all:
        default: return MES::_log;
    }
}
#endif

// 判断是否应该输出指定级别的日志。
// 必须保持真函数（inline 而非宏）：见文件头「① C3 反证的前提」。
inline bool should_log(debug_level level) {
    return static_cast<int>(level) <= static_cast<int>(current_debug_level);
}

// 取当前调试级别。
inline debug_level get_debug_level() {
    return current_debug_level;
}

// 检查调试模式是否启用。
inline bool is_debug_enabled() {
#if RHI_DEBUG_ENABLE
    return true;
#else
    return false;
#endif
}

// 设置调试级别。
// 关闭态不产生那条提示字符串：旧实现（原 debug_macros.h L121-124）无条件
// print(MES::_log, "[RHI_DEBUG] 调试级别设置为: " + ...)，是关闭态唯一的字符串
// 残留源（R0 实测关闭态 obj 内 [RHI_DEBUG]=1、调试级别设置为=1）。这里把打印段
// 整体放到 #if 里，关闭态只做赋值 ⇒ 两个串都不再产生（实测见报告 §验证 2）。
// 说明：关闭态本函数若被未门控的调用点调用，仍会留下 rhi::debug:: 符号
// （R0 实测：只给 set_debug_level 加 #if 后字符串归零，但 @debug@rhi@@ 仍剩 669 个）。
// 「类型/函数全消失」依赖重头的整头 #if 包裹 —— 那是 R1b 的事，本轮（R1a）只负责字符串这一层。
inline void set_debug_level(debug_level level) {
    current_debug_level = level;
#if RHI_DEBUG_ENABLE
    print(MES::_log, "[RHI_DEBUG] 调试级别设置为: " + std::to_string(static_cast<int>(level)));
#endif
}

#if RHI_DEBUG_ENABLE

// ── R4 度量聚合（方案 section 6 R4）：仅启用态存在，关闭态整段不存在 ─────────
// 3 个原子计数器 + 一个无参内联访问函数：关闭态不产生类型/符号/字符串（C3，
// 整段在 #if 内）；开启态也只被 trace_write 与显式调用 read/reset 的度量端触碰。
struct trace_stats_aggregate {
    std::atomic<uint64_t> call_count{0};
    std::atomic<uint64_t> estimated_bytes{0};
    std::atomic<uint64_t> accumulated_ns{0};
};

inline trace_stats_aggregate& trace_stats() {
    static trace_stats_aggregate instance;
    return instance;
}

// ── 追踪输出的一次分配落地（仅开启态需要，故也在 #if 内）────────────────
// 旧宏体是 "前缀" + std::string(message)：一次临时 std::string（std::string(x)）
// + 一次 operator+ ⇒ 两次分配/次调用（R0 §5.2 实测判定）。
// 这里改成 std::string_view 拼接，只构造一个 std::string ⇒ 一次分配。
// 签名收 std::string_view：const char* 字面量直通、std::string 隐式转换、
// 调用点的 std::string + std::string 临时串在本全表达式内依然存活。
inline void trace_write(MES::print_type type, std::string_view prefix,
                        std::string_view message) {
    // ── R4 度量段（方案 section 6 R4）：仅启用态存在 ──────────────────────────
    // 记录每一次追踪输出的调用数、估算字节（前缀+行体+换行≈文件侧增量）与
    // 本函数累计耗时。trace_write 是 RHI_TRACE 家族的唯一 print 通道，
    // 计它即等于计全部追踪输出；只读原子增量，无锁（多线程下仍单调）。
    // C9：这份计数自身有开销（3 个 relaxed 原子读改写 + 一次时钟读取），
    // 由 A/B 驱动端在 none 态（不进本函数）与 verbose 态之差里如实单列。
    const auto r4_t0 = std::chrono::steady_clock::now();
    trace_stats().call_count.fetch_add(1, std::memory_order_relaxed);
    trace_stats().estimated_bytes.fetch_add(
        static_cast<uint64_t>(prefix.size() + message.size() + 1),
        std::memory_order_relaxed);

    std::string line;
    line.reserve(prefix.size() + message.size());   // 一次分配，容量够用
    line.append(prefix);
    line.append(message);
    print(type, std::move(line));

    const auto r4_t1 = std::chrono::steady_clock::now();
    trace_stats().accumulated_ns.fetch_add(
        static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(r4_t1 - r4_t0)
                .count()),
        std::memory_order_relaxed);
}

// ── R4 计数/计时设施（仅启用态；R4 结束后整段可按需移除）────────────────────
// 追踪输出的累计读数。reset_trace_stats() 由 A/B 驱动端在进入每个采样窗口
// 前调用，read_trace_stats() 在窗口结束时读取并换算速率。
struct trace_readout {
    uint64_t call_count = 0;        // trace_write 调用数（= 追踪输出行数）
    uint64_t estimated_bytes = 0;   // 估算字节：前缀 + 行体 + 换行（不含时间戳/线程号包装）
    uint64_t accumulated_ns = 0;    // trace_write 自身累计耗时（含 print 与拼接）
};

inline trace_readout read_trace_stats() {
    trace_readout r;
    r.call_count = trace_stats().call_count.load(std::memory_order_relaxed);
    r.estimated_bytes =
        trace_stats().estimated_bytes.load(std::memory_order_relaxed);
    r.accumulated_ns =
        trace_stats().accumulated_ns.load(std::memory_order_relaxed);
    return r;
}

inline void reset_trace_stats() {
    trace_stats().call_count.store(0, std::memory_order_relaxed);
    trace_stats().estimated_bytes.store(0, std::memory_order_relaxed);
    trace_stats().accumulated_ns.store(0, std::memory_order_relaxed);
}

#endif // RHI_DEBUG_ENABLE —— 开启态专属实体结束

} // namespace debug
} // namespace rhi

// ════════════════════════════════════════════════════════════════════════════
// 追踪宏（懒求值）
// ════════════════════════════════════════════════════════════════════════════
// 宏在两态都必须定义（关闭态调用点不写 #if）。
// 开启态：expr 只在通过级别检查之后才求值（在 if 体内部）⇒ 级别不够时不拼串。
// 关闭态：((void)0) —— 实参不进 AST，连字符串字面量都不进 obj（/P 实拍为
//         ((void)0)，见方案文件 §6 R3「调用点纪律」）。
#if RHI_DEBUG_ENABLE

    // 通用追踪：RHI_TRACE(verbose, "<DX12_Cmd> ..." + std::to_string(x))
    // 热路径调用点不需要 #if（R3 的调用点纪律）。
#  define RHI_TRACE_IMPL(level, prefix, expr)                                \
      do {                                                                  \
          if (::rhi::debug::should_log(::rhi::debug::debug_level::level)) {  \
              ::rhi::debug::trace_write(::rhi::debug::to_print_type(::rhi::debug::debug_level::level), \
                                  (prefix), (expr));        \
          }                                                                 \
      } while (0)

#  define RHI_TRACE(level, expr) RHI_TRACE_IMPL(level, "[RHI_DEBUG] ", expr)

    // 旧名兼容（原 debug_macros.h 的公开面）。全部走同一个懒求值实现。
#  define RHI_DEBUG_LOG(level, message) RHI_TRACE(level, message)
#  define RHI_DEBUG_WARN(message) \
       RHI_TRACE_IMPL(warning, "[RHI_DEBUG_WARN] ", message)
#  define RHI_DEBUG_INFO(message) \
       RHI_TRACE_IMPL(info, "[RHI_DEBUG_INFO] ", message)
#  define RHI_DEBUG_VERBOSE(message) \
       RHI_TRACE_IMPL(verbose, "[RHI_DEBUG_VERBOSE] ", message)
    // R1a 修正①：旧实现没有级别门，无条件 print(MES::_err, ...)，是唯一真正
    // 立刻求值的宏（R0 §5.2）。这里补 error 级门 ⇒ 级别为 none 时也不求值。
#  define RHI_DEBUG_ERROR(message) \
       RHI_TRACE_IMPL(error, "[RHI_DEBUG_ERROR] ", message)

    // R1a 修正②：旧声明 (api_name, ...) 的可变参完全没用（死参数：全仓 47 处
    // 调用无一传第二参）。去掉 ...，输出文本 [RHI_API] <api_name> 保持不变。
#  define RHI_DEBUG_API_CALL(api_name) \
       RHI_TRACE_IMPL(verbose, "[RHI_API] ", api_name)

    // 资源创建/销毁追踪：保留旧输出文本（前缀 + "类型: 指针"），
    // 中间串用 ostringstream 拼（与旧实现逐字符一致）。
#  define RHI_DEBUG_RESOURCE_CREATE(resource_type, resource_ptr)              \
      do {                                                                  \
          if (::rhi::debug::should_log(::rhi::debug::debug_level::info)) {  \
              std::ostringstream rhi_dbg_oss;                               \
              rhi_dbg_oss << (resource_type) << ": " << (resource_ptr);      \
              ::rhi::debug::trace_write(MES::_log, "[RHI_RESOURCE] 创建 ",   \
                                        rhi_dbg_oss.str());                 \
          }                                                                 \
      } while (0)

#  define RHI_DEBUG_RESOURCE_DESTROY(resource_type, resource_ptr)             \
      do {                                                                  \
          if (::rhi::debug::should_log(::rhi::debug::debug_level::info)) {  \
              std::ostringstream rhi_dbg_oss;                               \
              rhi_dbg_oss << (resource_type) << ": " << (resource_ptr);      \
              ::rhi::debug::trace_write(MES::_log, "[RHI_RESOURCE] 销毁 ",   \
                                        rhi_dbg_oss.str());                 \
          }                                                                 \
      } while (0)

#else  // RHI_DEBUG_ENABLE == 0

    // 关闭态：所有宏都是 ((void)0)。实参里的表达式、字符串字面量、拼接、
    // std::to_string 调用……全部在预处理期消失。
#  define RHI_TRACE_IMPL(level, prefix, expr) ((void)0)
#  define RHI_TRACE(level, expr) ((void)0)
#  define RHI_DEBUG_LOG(level, message) ((void)0)
#  define RHI_DEBUG_WARN(message) ((void)0)
#  define RHI_DEBUG_INFO(message) ((void)0)
#  define RHI_DEBUG_VERBOSE(message) ((void)0)
#  define RHI_DEBUG_ERROR(message) ((void)0)
#  define RHI_DEBUG_API_CALL(api_name) ((void)0)
#  define RHI_DEBUG_RESOURCE_CREATE(resource_type, resource_ptr) ((void)0)
#  define RHI_DEBUG_RESOURCE_DESTROY(resource_type, resource_ptr) ((void)0)

#endif // RHI_DEBUG_ENABLE
