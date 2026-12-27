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

/**
 * @file frame_history.h
 * @brief 帧历史记录
 * 
 * 记录和管理帧历史数据，用于性能分析和趋势展示
 */

#include "statistics.h"
#include "../../message/print.hpp"
#include <vector>
#include <deque>
#include <string>
#include <sstream>
#include <fstream>
#include <mutex>
#include <chrono>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace debug {

// 单帧数据
struct frame_data {
    uint64_t frame_index;
    double frame_time_ms;
    double gpu_time_ms;
    double cpu_time_ms;
    uint64_t draw_calls;
    uint64_t triangle_count;
    uint64_t memory_bytes;
    std::chrono::system_clock::time_point timestamp;
    
    frame_data()
        : frame_index(0)
        , frame_time_ms(0.0)
        , gpu_time_ms(0.0)
        , cpu_time_ms(0.0)
        , draw_calls(0)
        , triangle_count(0)
        , memory_bytes(0)
        , timestamp(std::chrono::system_clock::now())
    {}
    
    // 转换为JSON格式
    std::string to_json() const {
        auto time_t = std::chrono::system_clock::to_time_t(timestamp);
        std::tm tm{};
#ifdef _WIN32
        localtime_s(&tm, &time_t);
#else
        localtime_r(&time_t, &tm);
#endif
        char time_str[64];
        strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", &tm);
        
        std::ostringstream oss;
        oss << "    {\n";
        oss << "      \"frame_index\": " << frame_index << ",\n";
        oss << "      \"frame_time_ms\": " << frame_time_ms << ",\n";
        oss << "      \"gpu_time_ms\": " << gpu_time_ms << ",\n";
        oss << "      \"cpu_time_ms\": " << cpu_time_ms << ",\n";
        oss << "      \"draw_calls\": " << draw_calls << ",\n";
        oss << "      \"triangle_count\": " << triangle_count << ",\n";
        oss << "      \"memory_bytes\": " << memory_bytes << ",\n";
        oss << "      \"timestamp\": \"" << time_str << "\"\n";
        oss << "    }";
        return oss.str();
    }
};

// 帧历史记录器
class frame_history {
public:
    frame_history(size_t max_frames = 300)
        : max_frame_count(max_frames)
        , current_frame_index(0)
    {}

    // 记录一帧
    void record_frame(const render_statistics& stats) {
        std::lock_guard<std::mutex> lock(history_mutex);
        
        frame_data frame;
        frame.frame_index = current_frame_index++;
        frame.frame_time_ms = stats.average_frame_time_ms;
        frame.gpu_time_ms = stats.gpu_time_ms;
        frame.cpu_time_ms = stats.cpu_time_ms;
        frame.draw_calls = stats.draw_calls_per_frame;
        frame.triangle_count = stats.triangle_count;
        frame.memory_bytes = stats.total_memory;
        frame.timestamp = std::chrono::system_clock::now();
        
        frames.push_back(frame);
        
        // 限制历史记录数量
        if (frames.size() > max_frame_count) {
            frames.pop_front();
        }
    }

    // 获取最近的帧数据
    std::vector<frame_data> get_recent_frames(size_t count) const {
        std::lock_guard<std::mutex> lock(history_mutex);
        
        std::vector<frame_data> result;
        size_t start_index = (frames.size() > count) ? (frames.size() - count) : 0;
        
        for (size_t i = start_index; i < frames.size(); ++i) {
            result.push_back(frames[i]);
        }
        
        return result;
    }

    // 获取所有帧数据
    std::vector<frame_data> get_all_frames() const {
        std::lock_guard<std::mutex> lock(history_mutex);
        return std::vector<frame_data>(frames.begin(), frames.end());
    }

    // 获取帧数量
    size_t get_frame_count() const {
        std::lock_guard<std::mutex> lock(history_mutex);
        return frames.size();
    }

    // 清空历史记录
    void clear() {
        std::lock_guard<std::mutex> lock(history_mutex);
        frames.clear();
        current_frame_index = 0;
    }

    // 导出为JSON文件
    bool export_to_json(const std::string& file_path) const {
        std::lock_guard<std::mutex> lock(history_mutex);
        
        std::ofstream file(file_path);
        if (!file.is_open()) {
            print(MES::_err, "无法打开文件: " + file_path);
            return false;
        }
        
        file << "{\n";
        file << "  \"frame_history\": [\n";
        
        for (size_t i = 0; i < frames.size(); ++i) {
            file << frames[i].to_json();
            if (i < frames.size() - 1) {
                file << ",";
            }
            file << "\n";
        }
        
        file << "  ]\n";
        file << "}\n";
        file.close();
        
        print(MES::_inf, "帧历史已导出到: " + file_path);
        return true;
    }

    // 导出为CSV文件
    bool export_to_csv(const std::string& file_path) const {
        std::lock_guard<std::mutex> lock(history_mutex);
        
        std::ofstream file(file_path);
        if (!file.is_open()) {
            print(MES::_err, "无法打开文件: " + file_path);
            return false;
        }
        
        // CSV头部
        file << "frame_index,frame_time_ms,gpu_time_ms,cpu_time_ms,"
             << "draw_calls,triangle_count,memory_bytes,timestamp\n";
        
        // 数据行
        for (const auto& frame : frames) {
            auto time_t = std::chrono::system_clock::to_time_t(frame.timestamp);
            std::tm tm{};
#ifdef _WIN32
            localtime_s(&tm, &time_t);
#else
            localtime_r(&time_t, &tm);
#endif
            char time_str[64];
            strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", &tm);
            
            file << frame.frame_index << ","
                 << frame.frame_time_ms << ","
                 << frame.gpu_time_ms << ","
                 << frame.cpu_time_ms << ","
                 << frame.draw_calls << ","
                 << frame.triangle_count << ","
                 << frame.memory_bytes << ","
                 << time_str << "\n";
        }
        
        file.close();
        print(MES::_inf, "帧历史已导出到: " + file_path);
        return true;
    }

    // 计算性能趋势
    struct performance_trend {
        double fps_trend;           // FPS趋势（正数表示上升，负数表示下降）
        double frame_time_trend;    // 帧时间趋势
        double draw_call_trend;     // 绘制调用趋势
        double memory_trend;        // 内存使用趋势
        bool is_performance_improving; // 性能是否在改善
    };

    performance_trend calculate_trend(size_t sample_count = 30) const {
        std::lock_guard<std::mutex> lock(history_mutex);
        
        performance_trend trend = {};
        
        if (frames.size() < 2) {
            return trend;
        }
        
        size_t start_index = (frames.size() > sample_count) ? (frames.size() - sample_count) : 0;
        size_t count = frames.size() - start_index;
        
        if (count < 2) {
            return trend;
        }
        
        // 计算前半部分和后半部分的平均值
        size_t mid = start_index + count / 2;
        
        double first_half_fps = 0.0;
        double second_half_fps = 0.0;
        double first_half_frame_time = 0.0;
        double second_half_frame_time = 0.0;
        double first_half_draw_calls = 0.0;
        double second_half_draw_calls = 0.0;
        double first_half_memory = 0.0;
        double second_half_memory = 0.0;
        
        size_t first_count = 0;
        size_t second_count = 0;
        
        for (size_t i = start_index; i < frames.size(); ++i) {
            double fps = (frames[i].frame_time_ms > 0.0) ? (1000.0 / frames[i].frame_time_ms) : 0.0;
            
            if (i < mid) {
                first_half_fps += fps;
                first_half_frame_time += frames[i].frame_time_ms;
                first_half_draw_calls += static_cast<double>(frames[i].draw_calls);
                first_half_memory += static_cast<double>(frames[i].memory_bytes);
                first_count++;
            } else {
                second_half_fps += fps;
                second_half_frame_time += frames[i].frame_time_ms;
                second_half_draw_calls += static_cast<double>(frames[i].draw_calls);
                second_half_memory += static_cast<double>(frames[i].memory_bytes);
                second_count++;
            }
        }
        
        if (first_count > 0 && second_count > 0) {
            first_half_fps /= first_count;
            second_half_fps /= first_count;
            first_half_frame_time /= first_count;
            second_half_frame_time /= second_count;
            first_half_draw_calls /= first_count;
            second_half_draw_calls /= second_count;
            first_half_memory /= first_count;
            second_half_memory /= second_count;
            
            trend.fps_trend = second_half_fps - first_half_fps;
            trend.frame_time_trend = second_half_frame_time - first_half_frame_time;
            trend.draw_call_trend = second_half_draw_calls - first_half_draw_calls;
            trend.memory_trend = second_half_memory - first_half_memory;
            
            // 判断性能是否在改善（FPS上升，帧时间下降）
            trend.is_performance_improving = (trend.fps_trend > 0) && (trend.frame_time_trend < 0);
        }
        
        return trend;
    }

private:
    mutable std::mutex history_mutex;
    std::deque<frame_data> frames;
    size_t max_frame_count;
    uint64_t current_frame_index;
};

// 全局帧历史记录器
inline frame_history& get_frame_history() {
    static frame_history history;
    return history;
}

// 便捷函数
inline void record_frame_to_history(const render_statistics& stats) {
    get_frame_history().record_frame(stats);
}

inline void export_frame_history_json(const std::string& file_path) {
    get_frame_history().export_to_json(file_path);
}

inline void export_frame_history_csv(const std::string& file_path) {
    get_frame_history().export_to_csv(file_path);
}

inline void clear_frame_history() {
    get_frame_history().clear();
}

} // namespace debug
} // namespace rhi

#endif // DSWY_RHI_DEBUG_ENABLE -- whole-head wrap end
