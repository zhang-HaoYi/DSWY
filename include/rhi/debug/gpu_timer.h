#pragma once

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
