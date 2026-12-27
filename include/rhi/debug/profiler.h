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
 * @file profiler.h
 * @brief RHI性能分析器主头文件
 * 
 * 整合GPU计时器、统计数据收集和帧历史记录，提供完整的性能分析功能
 */

// GPU 计时只在 OpenGL 构型下存在。gpu_timer.h 是 GL 专用头（方案 §4：维持 GL 专用、
// 不纳入 DX12 路径），无 GL 构型下包含它会在 rhi/opengl/glew_init.h:7 报 C1083
// （实测链：gpu_timer.h → ../opengl/gl_utils.h → glew_init.h:7 → <GL/glew.h>）。
// 用全局存在性宏断开该链（DSWY_RHI_HAS_OPENGL 由根 CMakeLists add_compile_definitions
// 注入；本宏为假时 GPU 计时接口全部退化为 no-op，其余统计/帧历史不受影响）。
#if defined(DSWY_RHI_HAS_OPENGL) && DSWY_RHI_HAS_OPENGL
#  include "gpu_timer.h"
#endif
#include "statistics.h"
#include "frame_history.h"
#include "debug_macros.h"
#include "../../message/print.hpp"
#include <memory>
#include <string>
#include <sstream>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace debug {

// 性能分析器配置
struct profiler_config {
    bool enable_gpu_timing = true;      // 启用GPU计时
    bool enable_cpu_timing = true;      // 启用CPU计时
    bool enable_frame_history = true;   // 启用帧历史记录
    bool enable_draw_call_tracking = true; // 启用绘制调用追踪
    bool enable_memory_tracking = true; // 启用内存追踪
    size_t max_frame_history = 300;     // 最大帧历史记录数
    size_t max_gpu_timers = 100;        // 最大GPU计时器数量
};

// 性能分析器（单例模式）
class profiler {
public:
    static profiler& get_instance() {
        static profiler instance;
        return instance;
    }

    // 初始化性能分析器
    void initialize(const profiler_config& config = profiler_config()) {
        std::lock_guard<std::mutex> lock(profiler_mutex);
        
        current_config = config;

#if defined(DSWY_RHI_HAS_OPENGL) && DSWY_RHI_HAS_OPENGL
        if (config.enable_gpu_timing) {
            gpu_timer_pool_ = std::unique_ptr<rhi::debug::gpu_timer_pool>(new rhi::debug::gpu_timer_pool(config.max_gpu_timers));
        }
#endif

        if (config.enable_frame_history) {
            frame_history_recorder = std::make_unique<frame_history>(config.max_frame_history);
        }
        
        is_initialized = true;
        print(MES::_inf, "[Profiler] 性能分析器已初始化");
    }

    // 关闭性能分析器
    // quiet = true 时不调用 print（C6：退出期不得走 message）。
    // debug_context 的析构/shutdown 走 quiet 路径；外部显式 shutdown_profiler()
    // 仍走默认 quiet=false，保留既有输出行为（C4 只约束关闭态构型，不受影响）。
    void shutdown(bool quiet = false) {
        std::lock_guard<std::mutex> lock(profiler_mutex);
        
#if defined(DSWY_RHI_HAS_OPENGL) && DSWY_RHI_HAS_OPENGL
        gpu_timer_pool_.reset();
#endif
        frame_history_recorder.reset();
        is_initialized = false;
        
        if (!quiet) {
            print(MES::_inf, "[Profiler] 性能分析器已关闭");
        }
    }

    // 开始帧
    void begin_frame() {
        if (!is_initialized) return;
        
        statistics_collector::get_instance().begin_frame();
        
        if (current_config.enable_cpu_timing) {
            frame_cpu_timer.begin();
        }
    }

    // 结束帧
    void end_frame() {
        if (!is_initialized) return;
        
        if (current_config.enable_cpu_timing) {
            frame_cpu_timer.end();
            statistics_collector::get_instance().set_cpu_time(
                frame_cpu_timer.get_elapsed_time_ms()
            );
        }
        
        statistics_collector::get_instance().end_frame();
        
        if (current_config.enable_frame_history) {
            auto stats = statistics_collector::get_instance().get_statistics();
            frame_history_recorder->record_frame(stats);
        }
    }

    // 创建GPU计时器
    size_t create_gpu_timer(const std::string& name) {
#if defined(DSWY_RHI_HAS_OPENGL) && DSWY_RHI_HAS_OPENGL
        if (!is_initialized || !gpu_timer_pool_) return 0;
        return gpu_timer_pool_->create_timer(name);
#else
        (void)name;
        return 0;   // 无 GL 构型：GPU 计时不可用（gpu_timer_pool_ 不存在）
#endif
    }

    // 开始GPU计时
    void begin_gpu_timer(size_t timer_id) {
#if defined(DSWY_RHI_HAS_OPENGL) && DSWY_RHI_HAS_OPENGL
        if (!is_initialized || !gpu_timer_pool_) return;
        gpu_timer_pool_->begin(timer_id);
#else
        (void)timer_id;
#endif
    }

    // 结束GPU计时
    void end_gpu_timer(size_t timer_id) {
#if defined(DSWY_RHI_HAS_OPENGL) && DSWY_RHI_HAS_OPENGL
        if (!is_initialized || !gpu_timer_pool_) return;
        gpu_timer_pool_->end(timer_id);
#else
        (void)timer_id;
#endif
    }

    // 获取GPU计时结果（毫秒）
    double get_gpu_time_ms(size_t timer_id) {
#if defined(DSWY_RHI_HAS_OPENGL) && DSWY_RHI_HAS_OPENGL
        if (!is_initialized || !gpu_timer_pool_) return 0.0;
        return gpu_timer_pool_->get_elapsed_time_ms(timer_id);
#else
        (void)timer_id;
        return 0.0;
#endif
    }

    // 记录绘制调用
    void record_draw(uint32_t vertex_count, uint32_t instance_count = 1) {
        if (!is_initialized || !current_config.enable_draw_call_tracking) return;
        statistics_collector::get_instance().record_draw_call(vertex_count, instance_count);
    }

    // 记录索引绘制调用
    void record_indexed_draw(uint32_t index_count, uint32_t instance_count = 1) {
        if (!is_initialized || !current_config.enable_draw_call_tracking) return;
        statistics_collector::get_instance().record_indexed_draw_call(index_count, instance_count);
    }

    // 记录资源创建
    void record_resource_created(const std::string& type, size_t memory = 0) {
        if (!is_initialized || !current_config.enable_memory_tracking) return;
        statistics_collector::get_instance().record_resource_created(type, memory);
    }

    // 记录资源销毁
    void record_resource_destroyed(const std::string& type, size_t memory = 0) {
        if (!is_initialized || !current_config.enable_memory_tracking) return;
        statistics_collector::get_instance().record_resource_destroyed(type, memory);
    }

    // 获取当前统计信息
    render_statistics get_statistics() const {
        return statistics_collector::get_instance().get_statistics();
    }

    // 获取性能趋势
    frame_history::performance_trend get_performance_trend(size_t sample_count = 30) const {
        if (!is_initialized || !frame_history_recorder) {
            return frame_history::performance_trend();
        }
        return frame_history_recorder->calculate_trend(sample_count);
    }

    // 获取最近的帧历史
    std::vector<frame_data> get_recent_frames(size_t count) const {
        if (!is_initialized || !frame_history_recorder) {
            return std::vector<frame_data>();
        }
        return frame_history_recorder->get_recent_frames(count);
    }

    // 重置统计信息
    void reset() {
        statistics_collector::get_instance().reset();
        if (frame_history_recorder) {
            frame_history_recorder->clear();
        }
    }

    // 打印性能报告
    void print_report() const {
        auto stats = get_statistics();
        print(MES::_inf, "\n========== 性能分析报告 ==========");
        print(MES::_inf, stats.to_string());
        
        if (frame_history_recorder) {
            auto trend = frame_history_recorder->calculate_trend();
            print(MES::_inf, "\n性能趋势:");
            print(MES::_inf, "  FPS趋势: " + std::to_string(trend.fps_trend));
            print(MES::_inf, "  帧时间趋势: " + std::to_string(trend.frame_time_trend));
            print(MES::_inf, "  绘制调用趋势: " + std::to_string(trend.draw_call_trend));
            print(MES::_inf, "  内存趋势: " + std::to_string(trend.memory_trend));
            print(MES::_inf, "  性能改善: " + std::string(trend.is_performance_improving ? "是" : "否"));
        }
        
        print(MES::_inf, "==================================\n");
    }

    // 导出性能报告（JSON格式）
    bool export_report_json(const std::string& file_path) const {
        bool success = true;
        
        success &= statistics_collector::get_instance().export_to_json(file_path);
        
        if (frame_history_recorder) {
            std::string history_path = file_path;
            size_t dot_pos = history_path.rfind('.');
            if (dot_pos != std::string::npos) {
                history_path.insert(dot_pos, "_history");
            } else {
                history_path += "_history.json";
            }
            success &= frame_history_recorder->export_to_json(history_path);
        }
        
        return success;
    }

    // 导出性能报告（CSV格式）
    bool export_report_csv(const std::string& file_path) const {
        bool success = true;
        
        success &= statistics_collector::get_instance().export_to_csv(file_path);
        
        if (frame_history_recorder) {
            std::string history_path = file_path;
            size_t dot_pos = history_path.rfind('.');
            if (dot_pos != std::string::npos) {
                history_path.insert(dot_pos, "_history");
            } else {
                history_path += "_history.csv";
            }
            success &= frame_history_recorder->export_to_csv(history_path);
        }
        
        return success;
    }

    // 获取配置
    const profiler_config& get_config() const {
        return current_config;
    }

    // 检查是否已初始化
    bool is_ready() const {
        return is_initialized;
    }

private:
    profiler() = default;
    ~profiler() = default;
    profiler(const profiler&) = delete;
    profiler& operator=(const profiler&) = delete;

    mutable std::mutex profiler_mutex;
    profiler_config current_config;
#if defined(DSWY_RHI_HAS_OPENGL) && DSWY_RHI_HAS_OPENGL
    std::unique_ptr<gpu_timer_pool> gpu_timer_pool_;   // GL 专用，无 GL 构型下不存在
#endif
    std::unique_ptr<frame_history> frame_history_recorder;
    cpu_timer frame_cpu_timer;
    bool is_initialized = false;
};

// 全局便捷函数
inline void init_profiler(const profiler_config& config = profiler_config()) {
    profiler::get_instance().initialize(config);
}

inline void shutdown_profiler() {
    profiler::get_instance().shutdown();
}

inline void profiler_begin_frame() {
    profiler::get_instance().begin_frame();
}

inline void profiler_end_frame() {
    profiler::get_instance().end_frame();
}

inline size_t create_gpu_timer(const std::string& name) {
    return profiler::get_instance().create_gpu_timer(name);
}

inline void profiler_begin_gpu_timer(size_t timer_id) {
    profiler::get_instance().begin_gpu_timer(timer_id);
}

inline void profiler_end_gpu_timer(size_t timer_id) {
    profiler::get_instance().end_gpu_timer(timer_id);
}

inline double get_gpu_timer_result(size_t timer_id) {
    return profiler::get_instance().get_gpu_time_ms(timer_id);
}

inline void profiler_record_draw(uint32_t vertex_count, uint32_t instance_count = 1) {
    profiler::get_instance().record_draw(vertex_count, instance_count);
}

inline void profiler_record_indexed_draw(uint32_t index_count, uint32_t instance_count = 1) {
    profiler::get_instance().record_indexed_draw(index_count, instance_count);
}

inline render_statistics get_profiler_stats() {
    return profiler::get_instance().get_statistics();
}

inline void print_profiler_report() {
    profiler::get_instance().print_report();
}

inline void reset_profiler() {
    profiler::get_instance().reset();
}

inline bool export_profiler_json(const std::string& file_path) {
    return profiler::get_instance().export_report_json(file_path);
}

inline bool export_profiler_csv(const std::string& file_path) {
    return profiler::get_instance().export_report_csv(file_path);
}

// RAII风格的帧计时器
class scoped_frame_timer {
public:
    scoped_frame_timer() {
        profiler_begin_frame();
    }
    
    ~scoped_frame_timer() {
        profiler_end_frame();
    }
};

// RAII风格的GPU计时器
class scoped_gpu_timer {
public:
    scoped_gpu_timer(size_t timer_id)
        : timer_id(timer_id) {
        profiler_begin_gpu_timer(timer_id);
    }
    
    ~scoped_gpu_timer() {
        profiler_end_gpu_timer(timer_id);
    }
    
    double get_time_ms() const {
        return get_gpu_timer_result(timer_id);
    }

private:
    size_t timer_id;
};

} // namespace debug
} // namespace rhi

#endif // DSWY_RHI_DEBUG_ENABLE -- whole-head wrap end
