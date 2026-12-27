#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


// ============================================================================
// Whole-head #if DSWY_RHI_DEBUG_ENABLE wrap (R1b, plan section 6 R1 "C3 landing".)
// Closed state (DSWY_RHI_DEBUG_ENABLE == 0): this header contributes NO type, NO
// function and NO string -- the only shape that satisfies C3 zero-cost-when-off
// (R0 measured: sprinkling #if over individual print sites still left 669
// rhi::debug symbols in the closed-state obj).
// rhi_debug_config.h (macro layer) is included unconditionally BEFORE the #if:
// it is the single definition point of DSWY_RHI_DEBUG_ENABLE, and every header that
// writes RHI_TRACE must include it directly anyway (inclusion-order rule).
// Shape per plan section 6 R1 "C3 landing" (whole-head wrap overlay): #pragma once -> switch
// -> #if wrapping both the #include block and the namespace open/close. Wrapping
// only the inside of the namespaces unbalances the braces (C1075).
#include "rhi_debug_config.h"

#if DSWY_RHI_DEBUG_ENABLE // whole-head wrap: closed state => this header is empty

// metrics_timer.h - 纯标准库的 CPU 计时器与帧时间记录器（R0 拆分产物）
//
// 方案：docs/compose/plans/2026-11-29-rhi-debug-layer-rework.md §7.1 偏差台账
//       「新增 include/rhi/debug/metrics_timer.h —— 实现细节，非方案偏差」。
//
// ── 为什么要有这个头 ───────────────────────────────────────────────────────
// cpu_timer / frame_time_recorder 原本住在 gpu_timer.h 里，而 gpu_timer.h
// 是 GL 专用头（#include "../opengl/gl_utils.h" → glew_init.h:7 →
// <GL/glew.h>）。statistics.h 用到这两个类却没包含它们 ⇒ R0 探针报
// statistics.h(368,15) error C3646: "frame_timer" 等 13 条。直接补
// #include "gpu_timer.h" 会把 GL 硬依赖传染进统计类（实测无 GL 构建 C1083），
// 所以把这 119 行纯标准库内容拆到本头，statistics.h 改包含本头。
//
// ── ODR 约束（R0 实测教训，勿回退）────────────────────────────────────────
// 这两个类只能有一个定义点。gpu_timer.h 里若再留一份副本，all12 合并 TU
// 在 E1 态会炸 C2011（cpu_timer 重复定义）。已从 gpu_timer.h 删除并改为
// #include "metrics_timer.h" —— 不要把类搬回去。
//
// ── 整头 #if DSWY_RHI_DEBUG_ENABLE 包裹（C3）──────────────────────────────────
// 与其余重头同一口径：关闭态本头为空，不产生任何类型/符号。
// 本头只有这一层包裹（R1b 修复轮 P4：原先「整头包裹内再套一层 #if」的双层结构
// 与宏层 include 的重复出现已合并，与其余 10 个重头同形）。
// 注意 rhi_debug_config.h 必须在 #if 之前无条件包含（宏层是
// DSWY_RHI_DEBUG_ENABLE 的唯一定义点，见该头「包含序规则」）。

#include <chrono>
#include <cstdint>
#include <cstddef>
#include <deque>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace debug {

// CPU计时器（用于测量CPU时间）
class cpu_timer {
public:
    cpu_timer() : started(false) {}

    // 开始计时
    void begin() {
        start_time = std::chrono::high_resolution_clock::now();
        started = true;
    }

    // 结束计时
    void end() {
        if (started) {
            end_time = std::chrono::high_resolution_clock::now();
            started = false;
        }
    }

    // 获取耗时（纳秒）
    uint64_t get_elapsed_time_ns() const {
        if (started) {
            return 0;
        }
        auto duration = std::chrono::duration_cast<std::chrono::nanoseconds>(end_time - start_time);
        return duration.count();
    }

    // 获取耗时（毫秒）
    double get_elapsed_time_ms() const {
        return get_elapsed_time_ns() / 1000000.0;
    }

    // 获取耗时（微秒）
    double get_elapsed_time_us() const {
        return get_elapsed_time_ns() / 1000.0;
    }

private:
    std::chrono::high_resolution_clock::time_point start_time;
    std::chrono::high_resolution_clock::time_point end_time;
    bool started;
};

// 帧时间记录器
class frame_time_recorder {
public:
    frame_time_recorder(size_t max_frames = 60) : max_frame_count(max_frames) {}

    // 记录一帧
    void record_frame(double frame_time_ms) {
        frame_times.push_back(frame_time_ms);
        if (frame_times.size() > max_frame_count) {
            frame_times.pop_front();
        }
    }

    // 获取平均帧时间
    double get_average_frame_time() const {
        if (frame_times.empty()) return 0.0;

        double sum = 0.0;
        for (double time : frame_times) {
            sum += time;
        }
        return sum / frame_times.size();
    }

    // 获取平均FPS
    double get_average_fps() const {
        double avg_time = get_average_frame_time();
        if (avg_time > 0.0) {
            return 1000.0 / avg_time;
        }
        return 0.0;
    }

    // 获取最小帧时间
    double get_min_frame_time() const {
        if (frame_times.empty()) return 0.0;

        double min_time = frame_times[0];
        for (double time : frame_times) {
            if (time < min_time) min_time = time;
        }
        return min_time;
    }

    // 获取最大帧时间
    double get_max_frame_time() const {
        if (frame_times.empty()) return 0.0;

        double max_time = frame_times[0];
        for (double time : frame_times) {
            if (time > max_time) max_time = time;
        }
        return max_time;
    }

    // 获取帧时间历史
    const std::deque<double>& get_frame_times() const {
        return frame_times;
    }

    // 清空历史记录
    void clear() {
        frame_times.clear();
    }

    // 获取记录的帧数
    size_t get_frame_count() const {
        return frame_times.size();
    }

private:
    std::deque<double> frame_times;
    size_t max_frame_count;
};

} // namespace debug
} // namespace rhi

#endif // DSWY_RHI_DEBUG_ENABLE -- whole-head wrap end
