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
 * @file statistics.h
 * @brief 统计数据收集
 * 
 * 收集和管理渲染统计数据，包括绘制调用、资源统计、内存使用等
 */

#include "metrics_timer.h"
#include "../../message/print.hpp"
#include <string>
#include <vector>
#include <unordered_map>
#include <mutex>
#include <sstream>
#include <fstream>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace debug {

// 渲染统计信息
struct render_statistics {
    // 帧统计
    uint64_t frame_count = 0;
    double current_fps = 0.0;
    double average_fps = 0.0;
    double min_frame_time_ms = 0.0;
    double max_frame_time_ms = 0.0;
    double average_frame_time_ms = 0.0;
    
    // 绘制调用统计
    uint64_t draw_calls = 0;
    uint64_t draw_calls_per_frame = 0;
    uint64_t indexed_draw_calls = 0;
    uint64_t instanced_draw_calls = 0;
    
    // 几何统计
    uint64_t triangle_count = 0;
    uint64_t vertex_count = 0;
    uint64_t index_count = 0;
    
    // 资源统计
    uint64_t buffer_count = 0;
    uint64_t texture_count = 0;
    uint64_t shader_count = 0;
    uint64_t pipeline_count = 0;
    uint64_t framebuffer_count = 0;
    
    // 内存统计（字节）
    uint64_t buffer_memory = 0;
    uint64_t texture_memory = 0;
    uint64_t total_memory = 0;
    
    // GPU时间统计
    double gpu_time_ms = 0.0;
    double cpu_time_ms = 0.0;
    
    // 重置统计
    void reset() {
        frame_count = 0;
        current_fps = 0.0;
        average_fps = 0.0;
        min_frame_time_ms = 0.0;
        max_frame_time_ms = 0.0;
        average_frame_time_ms = 0.0;
        draw_calls = 0;
        draw_calls_per_frame = 0;
        indexed_draw_calls = 0;
        instanced_draw_calls = 0;
        triangle_count = 0;
        vertex_count = 0;
        index_count = 0;
        buffer_count = 0;
        texture_count = 0;
        shader_count = 0;
        pipeline_count = 0;
        framebuffer_count = 0;
        buffer_memory = 0;
        texture_memory = 0;
        total_memory = 0;
        gpu_time_ms = 0.0;
        cpu_time_ms = 0.0;
    }
    
    // 转换为字符串
    std::string to_string() const {
        std::ostringstream oss;
        oss << "=== 渲染统计信息 ===\n";
        oss << "帧统计:\n";
        oss << "  总帧数: " << frame_count << "\n";
        oss << "  当前FPS: " << current_fps << "\n";
        oss << "  平均FPS: " << average_fps << "\n";
        oss << "  帧时间: " << average_frame_time_ms << " ms\n";
        oss << "  最小帧时间: " << min_frame_time_ms << " ms\n";
        oss << "  最大帧时间: " << max_frame_time_ms << " ms\n";
        oss << "\n绘制调用:\n";
        oss << "  总绘制调用: " << draw_calls << "\n";
        oss << "  每帧绘制调用: " << draw_calls_per_frame << "\n";
        oss << "  索引绘制调用: " << indexed_draw_calls << "\n";
        oss << "  实例绘制调用: " << instanced_draw_calls << "\n";
        oss << "\n几何统计:\n";
        oss << "  三角形数量: " << triangle_count << "\n";
        oss << "  顶点数量: " << vertex_count << "\n";
        oss << "  索引数量: " << index_count << "\n";
        oss << "\n资源统计:\n";
        oss << "  缓冲区: " << buffer_count << "\n";
        oss << "  纹理: " << texture_count << "\n";
        oss << "  着色器: " << shader_count << "\n";
        oss << "  管线: " << pipeline_count << "\n";
        oss << "  帧缓冲区: " << framebuffer_count << "\n";
        oss << "\n内存统计:\n";
        oss << "  缓冲区内存: " << (buffer_memory / 1024.0 / 1024.0) << " MB\n";
        oss << "  纹理内存: " << (texture_memory / 1024.0 / 1024.0) << " MB\n";
        oss << "  总内存: " << (total_memory / 1024.0 / 1024.0) << " MB\n";
        oss << "\n时间统计:\n";
        oss << "  GPU时间: " << gpu_time_ms << " ms\n";
        oss << "  CPU时间: " << cpu_time_ms << " ms\n";
        return oss.str();
    }
    
    // 转换为JSON格式
    std::string to_json() const {
        std::ostringstream oss;
        oss << "{\n";
        oss << "  \"frame_statistics\": {\n";
        oss << "    \"frame_count\": " << frame_count << ",\n";
        oss << "    \"current_fps\": " << current_fps << ",\n";
        oss << "    \"average_fps\": " << average_fps << ",\n";
        oss << "    \"average_frame_time_ms\": " << average_frame_time_ms << ",\n";
        oss << "    \"min_frame_time_ms\": " << min_frame_time_ms << ",\n";
        oss << "    \"max_frame_time_ms\": " << max_frame_time_ms << "\n";
        oss << "  },\n";
        oss << "  \"draw_statistics\": {\n";
        oss << "    \"draw_calls\": " << draw_calls << ",\n";
        oss << "    \"draw_calls_per_frame\": " << draw_calls_per_frame << ",\n";
        oss << "    \"indexed_draw_calls\": " << indexed_draw_calls << ",\n";
        oss << "    \"instanced_draw_calls\": " << instanced_draw_calls << "\n";
        oss << "  },\n";
        oss << "  \"geometry_statistics\": {\n";
        oss << "    \"triangle_count\": " << triangle_count << ",\n";
        oss << "    \"vertex_count\": " << vertex_count << ",\n";
        oss << "    \"index_count\": " << index_count << "\n";
        oss << "  },\n";
        oss << "  \"resource_statistics\": {\n";
        oss << "    \"buffer_count\": " << buffer_count << ",\n";
        oss << "    \"texture_count\": " << texture_count << ",\n";
        oss << "    \"shader_count\": " << shader_count << ",\n";
        oss << "    \"pipeline_count\": " << pipeline_count << ",\n";
        oss << "    \"framebuffer_count\": " << framebuffer_count << "\n";
        oss << "  },\n";
        oss << "  \"memory_statistics\": {\n";
        oss << "    \"buffer_memory_bytes\": " << buffer_memory << ",\n";
        oss << "    \"texture_memory_bytes\": " << texture_memory << ",\n";
        oss << "    \"total_memory_bytes\": " << total_memory << "\n";
        oss << "  },\n";
        oss << "  \"time_statistics\": {\n";
        oss << "    \"gpu_time_ms\": " << gpu_time_ms << ",\n";
        oss << "    \"cpu_time_ms\": " << cpu_time_ms << "\n";
        oss << "  }\n";
        oss << "}";
        return oss.str();
    }
    
    // 转换为CSV格式
    std::string to_csv() const {
        std::ostringstream oss;
        oss << "frame_count,current_fps,average_fps,average_frame_time_ms,"
            << "min_frame_time_ms,max_frame_time_ms,draw_calls,draw_calls_per_frame,"
            << "indexed_draw_calls,instanced_draw_calls,triangle_count,vertex_count,"
            << "index_count,buffer_count,texture_count,shader_count,pipeline_count,"
            << "framebuffer_count,buffer_memory,texture_memory,total_memory,"
            << "gpu_time_ms,cpu_time_ms\n";
        oss << frame_count << "," << current_fps << "," << average_fps << ","
            << average_frame_time_ms << "," << min_frame_time_ms << "," << max_frame_time_ms << ","
            << draw_calls << "," << draw_calls_per_frame << "," << indexed_draw_calls << ","
            << instanced_draw_calls << "," << triangle_count << "," << vertex_count << ","
            << index_count << "," << buffer_count << "," << texture_count << ","
            << shader_count << "," << pipeline_count << "," << framebuffer_count << ","
            << buffer_memory << "," << texture_memory << "," << total_memory << ","
            << gpu_time_ms << "," << cpu_time_ms << "\n";
        return oss.str();
    }
};

// 统计数据收集器（单例模式）
class statistics_collector {
public:
    static statistics_collector& get_instance() {
        static statistics_collector instance;
        return instance;
    }

    // 开始新帧
    void begin_frame() {
        std::lock_guard<std::mutex> lock(collector_mutex);
        frame_timer.begin();
        
        // 重置每帧统计
        current_stats.draw_calls_per_frame = 0;
    }

    // 结束当前帧
    void end_frame() {
        std::lock_guard<std::mutex> lock(collector_mutex);
        frame_timer.end();
        
        double frame_time = frame_timer.get_elapsed_time_ms();
        frame_recorder.record_frame(frame_time);
        
        current_stats.frame_count++;
        current_stats.current_fps = (frame_time > 0.0) ? (1000.0 / frame_time) : 0.0;
        current_stats.average_fps = frame_recorder.get_average_fps();
        current_stats.average_frame_time_ms = frame_recorder.get_average_frame_time();
        current_stats.min_frame_time_ms = frame_recorder.get_min_frame_time();
        current_stats.max_frame_time_ms = frame_recorder.get_max_frame_time();
    }

    // 记录绘制调用
    void record_draw_call(uint32_t vertex_count, uint32_t instance_count = 1) {
        std::lock_guard<std::mutex> lock(collector_mutex);
        current_stats.draw_calls++;
        current_stats.draw_calls_per_frame++;
        current_stats.vertex_count += vertex_count;
        
        if (instance_count > 1) {
            current_stats.instanced_draw_calls++;
        }
        
        // 估算三角形数量（假设是三角形列表）
        current_stats.triangle_count += vertex_count / 3;
    }

    // 记录索引绘制调用
    void record_indexed_draw_call(uint32_t index_count, uint32_t instance_count = 1) {
        std::lock_guard<std::mutex> lock(collector_mutex);
        current_stats.draw_calls++;
        current_stats.draw_calls_per_frame++;
        current_stats.indexed_draw_calls++;
        current_stats.index_count += index_count;
        
        if (instance_count > 1) {
            current_stats.instanced_draw_calls++;
        }
        
        // 估算三角形数量
        current_stats.triangle_count += index_count / 3;
    }

    // 记录资源创建
    void record_resource_created(const std::string& resource_type, size_t memory_size = 0) {
        std::lock_guard<std::mutex> lock(collector_mutex);
        
        if (resource_type == "buffer") {
            current_stats.buffer_count++;
            current_stats.buffer_memory += memory_size;
        } else if (resource_type == "texture") {
            current_stats.texture_count++;
            current_stats.texture_memory += memory_size;
        } else if (resource_type == "shader") {
            current_stats.shader_count++;
        } else if (resource_type == "pipeline") {
            current_stats.pipeline_count++;
        } else if (resource_type == "framebuffer") {
            current_stats.framebuffer_count++;
        }
        
        current_stats.total_memory = current_stats.buffer_memory + current_stats.texture_memory;
    }

    // 记录资源销毁
    void record_resource_destroyed(const std::string& resource_type, size_t memory_size = 0) {
        std::lock_guard<std::mutex> lock(collector_mutex);
        
        if (resource_type == "buffer") {
            if (current_stats.buffer_count > 0) current_stats.buffer_count--;
            if (current_stats.buffer_memory >= memory_size) {
                current_stats.buffer_memory -= memory_size;
            }
        } else if (resource_type == "texture") {
            if (current_stats.texture_count > 0) current_stats.texture_count--;
            if (current_stats.texture_memory >= memory_size) {
                current_stats.texture_memory -= memory_size;
            }
        } else if (resource_type == "shader") {
            if (current_stats.shader_count > 0) current_stats.shader_count--;
        } else if (resource_type == "pipeline") {
            if (current_stats.pipeline_count > 0) current_stats.pipeline_count--;
        } else if (resource_type == "framebuffer") {
            if (current_stats.framebuffer_count > 0) current_stats.framebuffer_count--;
        }
        
        current_stats.total_memory = current_stats.buffer_memory + current_stats.texture_memory;
    }

    // 设置GPU时间
    void set_gpu_time(double time_ms) {
        std::lock_guard<std::mutex> lock(collector_mutex);
        current_stats.gpu_time_ms = time_ms;
    }

    // 设置CPU时间
    void set_cpu_time(double time_ms) {
        std::lock_guard<std::mutex> lock(collector_mutex);
        current_stats.cpu_time_ms = time_ms;
    }

    // 获取当前统计信息
    render_statistics get_statistics() const {
        std::lock_guard<std::mutex> lock(collector_mutex);
        return current_stats;
    }

    // 重置统计信息
    void reset() {
        std::lock_guard<std::mutex> lock(collector_mutex);
        current_stats.reset();
        frame_recorder.clear();
    }

    // 导出为JSON文件
    bool export_to_json(const std::string& file_path) const {
        std::lock_guard<std::mutex> lock(collector_mutex);
        
        std::ofstream file(file_path);
        if (!file.is_open()) {
            print(MES::_err, "无法打开文件: " + file_path);
            return false;
        }
        
        file << current_stats.to_json();
        file.close();
        
        print(MES::_inf, "统计数据已导出到: " + file_path);
        return true;
    }

    // 导出为CSV文件
    bool export_to_csv(const std::string& file_path) const {
        std::lock_guard<std::mutex> lock(collector_mutex);
        
        std::ofstream file(file_path);
        if (!file.is_open()) {
            print(MES::_err, "无法打开文件: " + file_path);
            return false;
        }
        
        file << current_stats.to_csv();
        file.close();
        
        print(MES::_inf, "统计数据已导出到: " + file_path);
        return true;
    }

    // 打印统计信息
    void print_statistics() const {
        std::lock_guard<std::mutex> lock(collector_mutex);
        print(MES::_inf, current_stats.to_string());
    }

private:
    statistics_collector() = default;
    ~statistics_collector() = default;
    statistics_collector(const statistics_collector&) = delete;
    statistics_collector& operator=(const statistics_collector&) = delete;

    mutable std::mutex collector_mutex;
    render_statistics current_stats;
    cpu_timer frame_timer;
    frame_time_recorder frame_recorder;
};

// 全局便捷函数
inline void begin_frame_stats() {
    statistics_collector::get_instance().begin_frame();
}

inline void end_frame_stats() {
    statistics_collector::get_instance().end_frame();
}

inline void record_draw(uint32_t vertex_count, uint32_t instance_count = 1) {
    statistics_collector::get_instance().record_draw_call(vertex_count, instance_count);
}

inline void record_indexed_draw(uint32_t index_count, uint32_t instance_count = 1) {
    statistics_collector::get_instance().record_indexed_draw_call(index_count, instance_count);
}

inline render_statistics get_render_stats() {
    return statistics_collector::get_instance().get_statistics();
}

inline void print_render_stats() {
    statistics_collector::get_instance().print_statistics();
}

inline void reset_render_stats() {
    statistics_collector::get_instance().reset();
}

} // namespace debug
} // namespace rhi

#endif // DSWY_RHI_DEBUG_ENABLE -- whole-head wrap end
