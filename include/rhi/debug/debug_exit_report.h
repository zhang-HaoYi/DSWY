#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


// ============================================================================
// Whole-head #if DSWY_RHI_DEBUG_ENABLE wrap (R2, plan section 6 R2 "exit report".)
// Closed state (DSWY_RHI_DEBUG_ENABLE == 0): this header contributes NO type, NO
// function and NO string -- the only shape that satisfies C3 zero-cost-when-off.
// rhi_debug_config.h (macro layer) is included unconditionally BEFORE the #if:
// it is the single definition point of DSWY_RHI_DEBUG_ENABLE (inclusion-order rule).
// Shape per plan section 6 R1 "C3 landing" (whole-head wrap): #pragma once ->
// switch -> #if wrapping both the #include block and the namespace open/close.
// Wrapping only the inside of the namespaces unbalances the braces (C1075).
#include "rhi_debug_config.h"
#include "../../debug/exit_io.hpp"  // T3：退出期安全写共享原语

#if DSWY_RHI_DEBUG_ENABLE // whole-head wrap: closed state => this header is empty

/**
 * @file debug_exit_report.h
 * @brief RHI 调试层退出报告（直接 I/O，绕开 message）
 *
 * ## 职责（方案 section 6 R2 任务 2 + 硬约束 C6）
 *
 * 在调试上下文析构或显式 shutdown 时，汇总一份报告并以直接 I/O 输出：
 *   - 帧数 / 平均帧时 / 平均 FPS（来自 statistics_collector）
 *   - GPU 时间轴可用性与后端名（来自 perf_timeline，不可用就如实报不可用）
 *   - 资源计数（buffer / texture / shader / pipeline / framebuffer）
 *   - 泄漏检查结果（resource_tracker 未释放条目数）
 *
 * ## C6 硬约束（退出期不得走 message）
 *
 * 风险论证与直接 I/O 纪律已统一收敛到 include/debug/exit_io.hpp，本文件不再复述。
 * 本文件只采集快照与组织报告文本；写句柄、一次性闸门与 fflush/fclose 全部调用
 * debug::detail::exit_write_file / exit_claim_once。路径取环境变量
 * DSWY_RHI_DEBUG_REPORT（兼容旧键 DSWY_RHI_DEBUG_REPORT），未设则写 stderr。详见 docs/开发手册/debug/exit_io.md。
 *
 * @see rhi::debug::debug_context
 * @see docs/compose/plans/2026-11-29-rhi-debug-layer-rework.md section 6 R2
 */

#include "statistics.h"
#include "debug_resource.h"
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstdint>

// GPU 时间轴是 T1 的活跃设施（自洽开关 DSWY_PERF_TIMELINE，不叠加第二层），
// 见方案 section 4「perf_timeline.h 不做整头包裹」。
#include "perf_timeline.h"

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace debug {

// 退出报告的快照（便于用例断言与单测，不依赖输出设备）
struct exit_report_snapshot {
    uint64_t frame_count = 0;          // 统计到的总帧数
    double average_frame_time_ms = 0;  // 平均帧时（毫秒）
    double average_fps = 0;            // 平均 FPS
    double gpu_time_ms = 0;            // 最近一次采集到的 GPU 时间（毫秒）
    double cpu_time_ms = 0;            // 最近一次帧的 CPU 时间（毫秒）
    bool timeline_available = false;   // GPU 时间轴是否可用（不伪造）
    const char* timeline_backend = "none";  // 时间轴后端名（"dx12"/"gl"/"vk"/"none"）
    uint64_t buffer_count = 0;         // 资源计数：缓冲
    uint64_t texture_count = 0;        // 资源计数：纹理
    uint64_t shader_count = 0;         // 资源计数：着色器
    uint64_t pipeline_count = 0;       // 资源计数：管线
    uint64_t framebuffer_count = 0;    // 资源计数：帧缓冲
    size_t leak_count = 0;             // 泄漏检查：未释放条目数
    bool ok = false;                   // 快照是否取到（关闭态不产出）
};

// 采集当前调试数据快照（不打印、不阻塞、可在任意线程调用）
inline exit_report_snapshot collect_exit_report_snapshot() {
    exit_report_snapshot s;

    const render_statistics st = statistics_collector::get_instance().get_statistics();
    s.frame_count = st.frame_count;
    s.average_frame_time_ms = st.average_frame_time_ms;
    s.average_fps = st.average_fps;
    s.gpu_time_ms = st.gpu_time_ms;
    s.cpu_time_ms = st.cpu_time_ms;

    // GPU 时间轴：可用性如实上报，不可用不伪造（方案 section 3「明确不做」）
#if DSWY_PERF_TIMELINE
    if (perf_timeline* tl = get_perf_timeline(); tl != nullptr) {
        s.timeline_available = tl->available();
        s.timeline_backend = tl->backend_name();
    }
#endif

    const resource_tracker::resource_statistics rs =
        resource_tracker::get_instance().get_statistics();
    s.buffer_count = static_cast<uint64_t>(rs.buffer_count);
    s.texture_count = static_cast<uint64_t>(rs.texture_count);
    s.shader_count = static_cast<uint64_t>(rs.shader_count);
    s.pipeline_count = static_cast<uint64_t>(rs.pipeline_count);
    s.leak_count = rs.total_count;
    s.framebuffer_count = 0;  // resource_tracker 无 framebuffer 分类（如实留 0）

    s.ok = true;
    return s;
}

namespace detail {

// 直接 I/O 的格式化落地：只依赖 <cstdio>，不构造 std::string（退出期避免堆/锁风险）
inline void report_writef(std::FILE* out, const char* fmt, ...) {
    if (!out) return;
    char line[512];
    va_list args;
    va_start(args, fmt);
    const int n = std::vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    if (n <= 0) return;
    const size_t len = static_cast<size_t>(n) < sizeof(line) - 1
                           ? static_cast<size_t>(n)
                           : sizeof(line) - 1;
    std::fwrite(line, 1, len, out);   // 直接 I/O（C6）
}

// 报告体：把快照写成文本（同一份逻辑供 stderr 与显式文件句柄复用）
inline void report_body(std::FILE* out, const exit_report_snapshot& s) {
    std::fputs("========== RHI 调试层退出报告 ==========\n", out);
    report_writef(out, "[frames] 总帧数=%llu 平均帧时=%.3f ms 平均FPS=%.2f\n",
                  static_cast<unsigned long long>(s.frame_count),
                  s.average_frame_time_ms, s.average_fps);
    report_writef(out, "[gpu-timeline] available=%s backend=%s gpu_time=%.3f ms cpu_time=%.3f ms\n",
                  s.timeline_available ? "true" : "false",
                  s.timeline_backend ? s.timeline_backend : "none",
                  s.gpu_time_ms, s.cpu_time_ms);
    report_writef(out, "[resources] buffer=%llu texture=%llu shader=%llu pipeline=%llu framebuffer=%llu\n",
                  static_cast<unsigned long long>(s.buffer_count),
                  static_cast<unsigned long long>(s.texture_count),
                  static_cast<unsigned long long>(s.shader_count),
                  static_cast<unsigned long long>(s.pipeline_count),
                  static_cast<unsigned long long>(s.framebuffer_count));
    report_writef(out, "[leaks] unreleased=%llu (%s)\n",
                  static_cast<unsigned long long>(s.leak_count),
                  s.leak_count == 0 ? "clean" : "LEAK");
    std::fputs("======================================\n", out);
    std::fflush(out);
}

} // namespace detail

// 输出一次退出报告（幂等；直接 I/O；不走 message / atexit）
// 返回 true = 本次真正输出了报告，false = 已输出过或输出失败。
inline bool write_exit_report_once() {
    if (!::debug::detail::exit_claim_once()) return false;

    const exit_report_snapshot s = collect_exit_report_snapshot();
    // 目标句柄：DSWY_RHI_DEBUG_REPORT 指定文件（追加写，兼容旧键 DSWY_RHI_DEBUG_REPORT），
    // 未设则 stderr；打开失败时沿用原行为回退 stderr，不静默丢报告。
    std::string report_path;
    if (dswy::debug::env_on(DSWY_RHI_DEBUG_REPORT, report_path) && !report_path.empty()) {
        const auto writer = [&s](std::FILE* out) { detail::report_body(out, s); };
        if (::debug::detail::exit_write_file_callback(report_path.c_str(), writer, true)) return true;
    }
    detail::report_body(stderr, s);
    std::fflush(stderr);
    return true;
}

} // namespace debug
} // namespace rhi

#endif // DSWY_RHI_DEBUG_ENABLE -- whole-head wrap end
