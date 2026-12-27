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

// cpu_timer / frame_time_recorder moved to metrics_timer.h (plan 7.1 deviation ledger).
// This header keeps only the GL-only gpu_timer / gpu_timer_pool. Do NOT move the
// classes back: two definitions would break merged TUs with C2011 (R0 whatif4).

#include "metrics_timer.h"

/**
 * @file gpu_timer.h
 * @brief GPU计时器封装
 * 
 * 提供GPU时间戳查询功能，用于测量GPU执行时间
 * 基于OpenGL Timer Query实现
 */

#include "../opengl/gl_utils.h"
#include "../../message/print.hpp"
#include <GL/glew.h>
#include <string>
#include <chrono>
#include <vector>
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

// GPU计时器类（基于OpenGL Timer Query）
class gpu_timer {
public:
    gpu_timer() : query_ids{0, 0}, started(false) {
        glGenQueries(2, query_ids);
    }

    ~gpu_timer() {
        if (query_ids[0] != 0) {
            glDeleteQueries(2, query_ids);
        }
    }

    // 开始计时
    void begin() {
        if (!started) {
            glBeginQuery(GL_TIME_ELAPSED, query_ids[0]);
            started = true;
        }
    }

    // 结束计时
    void end() {
        if (started) {
            glEndQuery(GL_TIME_ELAPSED);
            started = false;
        }
    }

    // 获取耗时（纳秒）
    // 注意：这个调用会阻塞CPU等待GPU完成
    uint64_t get_elapsed_time_ns() {
        GLuint64 time_ns = 0;
        glGetQueryObjectui64v(query_ids[0], GL_QUERY_RESULT, &time_ns);
        return time_ns;
    }

    // 获取耗时（毫秒）
    double get_elapsed_time_ms() {
        return get_elapsed_time_ns() / 1000000.0;
    }

    // 检查结果是否可用（非阻塞）
    bool is_result_available() {
        GLint available = 0;
        glGetQueryObjectiv(query_ids[0], GL_QUERY_RESULT_AVAILABLE, &available);
        return available == GL_TRUE;
    }

    // 尝试获取结果（非阻塞）
    // 如果结果可用，返回true并填充time_ns
    bool try_get_result(uint64_t& time_ns) {
        if (is_result_available()) {
            time_ns = get_elapsed_time_ns();
            return true;
        }
        return false;
    }

private:
    GLuint query_ids[2];
    bool started;
};

// GPU计时器池（用于管理多个计时器）
class gpu_timer_pool {
public:
    gpu_timer_pool(size_t max_timers = 100) : max_count(max_timers) {}

    // 创建或获取一个计时器
    size_t create_timer(const std::string& name) {
        size_t index = timers.size();
        timers.emplace_back(std::make_unique<gpu_timer>());
        timer_names.push_back(name);
        return index;
    }

    // 开始计时
    void begin(size_t index) {
        if (index < timers.size()) {
            timers[index]->begin();
        }
    }

    // 结束计时
    void end(size_t index) {
        if (index < timers.size()) {
            timers[index]->end();
        }
    }

    // 获取耗时（毫秒）
    double get_elapsed_time_ms(size_t index) {
        if (index < timers.size()) {
            return timers[index]->get_elapsed_time_ms();
        }
        return 0.0;
    }

    // 获取计时器名称
    const std::string& get_timer_name(size_t index) const {
        static const std::string empty;
        if (index < timer_names.size()) {
            return timer_names[index];
        }
        return empty;
    }

    // 获取计时器数量
    size_t get_timer_count() const {
        return timers.size();
    }

    // 清空所有计时器
    void clear() {
        timers.clear();
        timer_names.clear();
    }

private:
    std::vector<std::unique_ptr<gpu_timer>> timers;
    std::vector<std::string> timer_names;
    size_t max_count;
};



} // namespace debug
} // namespace rhi

#endif // DSWY_RHI_DEBUG_ENABLE -- whole-head wrap end
