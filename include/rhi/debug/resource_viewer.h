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
 * @file resource_viewer.h
 * @brief RHI资源查看器
 * 
 * 提供资源列表查看、过滤、搜索、排序和导出功能
 * 与 resource_tracker 和 statistics_collector 协同工作
 */

#include "debug_macros.h"
#include "debug_resource.h"
#include "../types.h"
#include "../../message/print.hpp"
#include <string>
#include <vector>
#include <unordered_map>
#include <algorithm>
#include <mutex>
#include <sstream>
#include <fstream>
#include <chrono>
#include <memory>
#include <limits>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace debug {

// 资源类型枚举（用于过滤和分类）
enum class resource_kind {
    all,                // 所有资源
    buffer,             // 缓冲区
    texture,            // 纹理
    sampler,            // 采样器
    shader,             // 着色器
    pipeline_layout,    // 管线布局
    graphics_pipeline,  // 图形管线
    compute_pipeline,   // 计算管线
    command_pool,       // 命令池
    command_buffer,     // 命令缓冲区
    fence,              // 围栏
    semaphore,          // 信号量
    swapchain,          // 交换链
    render_pass,        // 渲染通道
    framebuffer         // 帧缓冲区
};

// 资源条目信息
struct resource_entry {
    resource_kind kind;                     // 资源类型
    std::string kind_name;                  // 类型名称（字符串）
    void* ptr;                              // 资源指针
    std::string name;                       // 资源名称（可选）
    size_t memory_size;                     // 内存大小（字节）
    std::string additional_info;            // 附加信息（格式、尺寸等）
    std::chrono::system_clock::time_point create_time; // 创建时间
    std::chrono::system_clock::time_point last_access; // 最后访问时间
    bool is_valid;                          // 是否有效

    resource_entry()
        : kind(resource_kind::all)
        , ptr(nullptr)
        , memory_size(0)
        , is_valid(true)
        , create_time(std::chrono::system_clock::now())
        , last_access(std::chrono::system_clock::now())
    {}

    // 获取创建时间的格式化字符串
    std::string get_create_time_str() const {
        auto time_t = std::chrono::system_clock::to_time_t(create_time);
        std::tm tm{};
        localtime_s(&tm, &time_t);
        char buf[32];
        strftime(buf, sizeof(buf), "%H:%M:%S", &tm);
        return std::string(buf);
    }

    // 获取内存大小的可读字符串
    std::string get_memory_str() const {
        if (memory_size == 0) return "N/A";
        if (memory_size < 1024) return std::to_string(memory_size) + " B";
        if (memory_size < 1024 * 1024) {
            return std::to_string(memory_size / 1024) + " KB";
        }
        return std::to_string(memory_size / (1024 * 1024)) + " MB";
    }

    // 转换为JSON格式
    std::string to_json() const {
        std::ostringstream oss;
        oss << "    {\n";
        oss << "      \"kind\": \"" << kind_name << "\",\n";
        oss << "      \"ptr\": \"" << ptr << "\",\n";
        oss << "      \"name\": \"" << name << "\",\n";
        oss << "      \"memory_size\": " << memory_size << ",\n";
        oss << "      \"additional_info\": \"" << additional_info << "\",\n";
        oss << "      \"is_valid\": " << (is_valid ? "true" : "false") << "\n";
        oss << "    }";
        return oss.str();
    }
};

// 资源过滤器
struct resource_filter {
    resource_kind kind_filter = resource_kind::all;  // 类型过滤
    std::string name_search;                         // 名称搜索关键字
    size_t min_memory = 0;                           // 最小内存过滤
    size_t max_memory = (std::numeric_limits<size_t>::max)(); // 最大内存过滤
    bool show_invalid = false;                       // 是否显示无效资源
    bool sort_by_memory = false;                     // 按内存大小排序
    bool sort_descending = true;                     // 是否降序排序
};

// 资源查看器（单例模式）
class resource_viewer {
public:
    static resource_viewer& get_instance() {
        static resource_viewer instance;
        return instance;
    }

    // 注册资源到查看器
    void register_resource(
        resource_kind kind,
        void* ptr,
        const std::string& name = "",
        size_t memory_size = 0,
        const std::string& additional_info = ""
    ) {
        std::lock_guard<std::mutex> lock(viewer_mutex);

        resource_entry entry;
        entry.kind = kind;
        entry.kind_name = kind_to_string(kind);
        entry.ptr = ptr;
        entry.name = name.empty() ? (kind_to_string(kind) + "_" + ptr_to_str(ptr)) : name;
        entry.memory_size = memory_size;
        entry.additional_info = additional_info;
        entry.create_time = std::chrono::system_clock::now();
        entry.last_access = std::chrono::system_clock::now();
        entry.is_valid = true;

        std::string key = ptr_to_str(ptr);
        resource_map[key] = entry;
        resource_list.push_back(entry);

#if DSWY_RHI_DEBUG_ENABLE
        if (should_log(debug_level::verbose)) {
            std::ostringstream oss;
            oss << "资源查看器注册: " << entry.name
                << " (内存: " << entry.get_memory_str() << ")";
            print(MES::_log, oss.str());
        }
#endif
    }

    // 注销资源
    void unregister_resource(void* ptr) {
        std::lock_guard<std::mutex> lock(viewer_mutex);

        std::string key = ptr_to_str(ptr);
        auto it = resource_map.find(key);
        if (it != resource_map.end()) {
            it->second.is_valid = false;
            it->second.last_access = std::chrono::system_clock::now();
        }
    }

    // 更新资源信息
    void update_resource(void* ptr, const std::string& name, size_t memory_size, const std::string& additional_info) {
        std::lock_guard<std::mutex> lock(viewer_mutex);

        std::string key = ptr_to_str(ptr);
        auto it = resource_map.find(key);
        if (it != resource_map.end()) {
            if (!name.empty()) it->second.name = name;
            if (memory_size > 0) it->second.memory_size = memory_size;
            if (!additional_info.empty()) it->second.additional_info = additional_info;
            it->second.last_access = std::chrono::system_clock::now();
        }
    }

    // 获取所有资源列表
    std::vector<resource_entry> get_all_resources() const {
        std::lock_guard<std::mutex> lock(viewer_mutex);
        return resource_list;
    }

    // 获取有效资源列表
    std::vector<resource_entry> get_valid_resources() const {
        std::lock_guard<std::mutex> lock(viewer_mutex);

        std::vector<resource_entry> result;
        for (const auto& entry : resource_list) {
            if (entry.is_valid) {
                result.push_back(entry);
            }
        }
        return result;
    }

    // 按类型获取资源列表
    std::vector<resource_entry> get_resources_by_kind(resource_kind kind) const {
        std::lock_guard<std::mutex> lock(viewer_mutex);

        std::vector<resource_entry> result;
        for (const auto& entry : resource_list) {
            if (entry.is_valid && entry.kind == kind) {
                result.push_back(entry);
            }
        }
        return result;
    }

    // 使用过滤器查询资源
    std::vector<resource_entry> query_resources(const resource_filter& filter) const {
        std::lock_guard<std::mutex> lock(viewer_mutex);

        std::vector<resource_entry> result;
        for (const auto& entry : resource_list) {
            // 有效性过滤
            if (!filter.show_invalid && !entry.is_valid) continue;

            // 类型过滤
            if (filter.kind_filter != resource_kind::all && entry.kind != filter.kind_filter) continue;

            // 名称搜索
            if (!filter.name_search.empty()) {
                std::string search_lower = filter.name_search;
                std::string name_lower = entry.name;
                std::transform(search_lower.begin(), search_lower.end(), search_lower.begin(), ::tolower);
                std::transform(name_lower.begin(), name_lower.end(), name_lower.begin(), ::tolower);
                if (name_lower.find(search_lower) == std::string::npos) continue;
            }

            // 内存大小过滤
            if (entry.memory_size < filter.min_memory || entry.memory_size > filter.max_memory) continue;

            result.push_back(entry);
        }

        // 排序
        if (filter.sort_by_memory) {
            if (filter.sort_descending) {
                std::sort(result.begin(), result.end(),
                    [](const resource_entry& a, const resource_entry& b) {
                        return a.memory_size > b.memory_size;
                    });
            } else {
                std::sort(result.begin(), result.end(),
                    [](const resource_entry& a, const resource_entry& b) {
                        return a.memory_size < b.memory_size;
                    });
            }
        }

        return result;
    }

    // 获取资源总数
    size_t get_resource_count() const {
        std::lock_guard<std::mutex> lock(viewer_mutex);
        size_t count = 0;
        for (const auto& entry : resource_list) {
            if (entry.is_valid) count++;
        }
        return count;
    }

    // 获取特定类型的资源数量
    size_t get_resource_count_by_kind(resource_kind kind) const {
        std::lock_guard<std::mutex> lock(viewer_mutex);
        size_t count = 0;
        for (const auto& entry : resource_list) {
            if (entry.is_valid && entry.kind == kind) count++;
        }
        return count;
    }

    // 获取总内存使用量
    size_t get_total_memory() const {
        std::lock_guard<std::mutex> lock(viewer_mutex);
        size_t total = 0;
        for (const auto& entry : resource_list) {
            if (entry.is_valid) {
                total += entry.memory_size;
            }
        }
        return total;
    }

    // 获取按类型分组的统计信息
    struct kind_statistics {
        size_t buffer_count = 0;
        size_t texture_count = 0;
        size_t sampler_count = 0;
        size_t shader_count = 0;
        size_t pipeline_count = 0;
        size_t other_count = 0;
        size_t buffer_memory = 0;
        size_t texture_memory = 0;
        size_t total_memory = 0;
    };

    kind_statistics get_kind_statistics() const {
        std::lock_guard<std::mutex> lock(viewer_mutex);

        kind_statistics stats;
        for (const auto& entry : resource_list) {
            if (!entry.is_valid) continue;

            switch (entry.kind) {
                case resource_kind::buffer:
                    stats.buffer_count++;
                    stats.buffer_memory += entry.memory_size;
                    break;
                case resource_kind::texture:
                    stats.texture_count++;
                    stats.texture_memory += entry.memory_size;
                    break;
                case resource_kind::sampler:
                    stats.sampler_count++;
                    break;
                case resource_kind::shader:
                    stats.shader_count++;
                    break;
                case resource_kind::graphics_pipeline:
                case resource_kind::compute_pipeline:
                case resource_kind::pipeline_layout:
                    stats.pipeline_count++;
                    break;
                default:
                    stats.other_count++;
                    break;
            }
        }
        stats.total_memory = stats.buffer_memory + stats.texture_memory;
        return stats;
    }

    // 生成资源报告文本
    std::string generate_report() const {
        std::lock_guard<std::mutex> lock(viewer_mutex);

        auto stats = get_kind_statistics();
        size_t valid_count = get_resource_count();

        std::ostringstream oss;
        oss << "========== 资源查看报告 ==========\n";
        oss << "总资源数: " << valid_count
            << " (已销毁: " << (resource_list.size() - valid_count) << ")\n";
        oss << "\n--- 按类型统计 ---\n";
        oss << "  缓冲区: " << stats.buffer_count
            << " (内存: " << format_bytes(stats.buffer_memory) << ")\n";
        oss << "  纹理: " << stats.texture_count
            << " (内存: " << format_bytes(stats.texture_memory) << ")\n";
        oss << "  采样器: " << stats.sampler_count << "\n";
        oss << "  着色器: " << stats.shader_count << "\n";
        oss << "  管线: " << stats.pipeline_count << "\n";
        oss << "  其他: " << stats.other_count << "\n";
        oss << "  总内存: " << format_bytes(stats.total_memory) << "\n";
        oss << "\n--- 资源详情 ---\n";

        if (resource_list.empty()) {
            oss << "  (无资源)\n";
        } else {
            for (const auto& entry : resource_list) {
                if (!entry.is_valid) continue;
                oss << "  [" << entry.kind_name << "] "
                    << entry.name
                    << " | 内存: " << entry.get_memory_str()
                    << " | 创建: " << entry.get_create_time_str()
                    << " | " << entry.additional_info << "\n";
            }
        }

        oss << "==================================\n";
        return oss.str();
    }

    // 导出资源列表为JSON
    bool export_to_json(const std::string& file_path) const {
        std::lock_guard<std::mutex> lock(viewer_mutex);

        std::ofstream file(file_path);
        if (!file.is_open()) {
            print(MES::_err, "无法打开文件: " + file_path);
            return false;
        }

        auto stats = get_kind_statistics();

        file << "{\n";
        file << "  \"export_time\": \"" << get_current_time_str() << "\",\n";
        file << "  \"summary\": {\n";
        file << "    \"total_resources\": " << get_resource_count() << ",\n";
        file << "    " << json_key_value("buffer_count", stats.buffer_count) << ",\n";
        file << "    " << json_key_value("texture_count", stats.texture_count) << ",\n";
        file << "    " << json_key_value("total_memory_bytes", stats.total_memory) << "\n";
        file << "  },\n";
        file << "  \"resources\": [\n";

        bool first = true;
        for (const auto& entry : resource_list) {
            if (!entry.is_valid) continue;
            if (!first) file << ",\n";
            file << entry.to_json();
            first = false;
        }

        file << "\n  ]\n";
        file << "}\n";
        file.close();

        print(MES::_inf, "资源列表已导出到: " + file_path);
        return true;
    }

    // 导出资源列表为CSV
    bool export_to_csv(const std::string& file_path) const {
        std::lock_guard<std::mutex> lock(viewer_mutex);

        std::ofstream file(file_path);
        if (!file.is_open()) {
            print(MES::_err, "无法打开文件: " + file_path);
            return false;
        }

        file << "kind,name,ptr,memory_size,additional_info,create_time,is_valid\n";
        for (const auto& entry : resource_list) {
            if (!entry.is_valid) continue;
            file << entry.kind_name << ","
                 << "\"" << entry.name << "\","
                 << entry.ptr << ","
                 << entry.memory_size << ","
                 << "\"" << entry.additional_info << "\","
                 << entry.get_create_time_str() << ","
                 << (entry.is_valid ? "true" : "false") << "\n";
        }

        file.close();
        print(MES::_inf, "资源列表已导出到: " + file_path);
        return true;
    }

    // 导出资源列表为文本格式
    bool export_to_text(const std::string& file_path) const {
        std::lock_guard<std::mutex> lock(viewer_mutex);

        std::ofstream file(file_path);
        if (!file.is_open()) {
            print(MES::_err, "无法打开文件: " + file_path);
            return false;
        }

        file << generate_report();
        file.close();

        print(MES::_inf, "资源报告已导出到: " + file_path);
        return true;
    }

    // 清空查看器
    void clear() {
        std::lock_guard<std::mutex> lock(viewer_mutex);
        resource_map.clear();
        resource_list.clear();
        RHI_DEBUG_INFO("资源查看器已清空");
    }

    // 刷新统计信息（从 resource_tracker 同步数据）
    void refresh_from_tracker() {
        std::lock_guard<std::mutex> lock(viewer_mutex);

        auto tracker_stats = resource_tracker::get_instance().get_statistics();

        RHI_DEBUG_VERBOSE("资源查看器已从追踪器同步，当前资源数: "
            + std::to_string(tracker_stats.total_count));
    }

    // 打印资源报告到控制台
    void print_report() const {
        print(MES::_inf, generate_report());
    }

private:
    resource_viewer() = default;
    ~resource_viewer() = default;
    resource_viewer(const resource_viewer&) = delete;
    resource_viewer& operator=(const resource_viewer&) = delete;

    // 资源类型转字符串
    static std::string kind_to_string(resource_kind kind) {
        switch (kind) {
            case resource_kind::buffer:             return "buffer";
            case resource_kind::texture:            return "texture";
            case resource_kind::sampler:            return "sampler";
            case resource_kind::shader:             return "shader";
            case resource_kind::pipeline_layout:    return "pipeline_layout";
            case resource_kind::graphics_pipeline:  return "graphics_pipeline";
            case resource_kind::compute_pipeline:   return "compute_pipeline";
            case resource_kind::command_pool:       return "command_pool";
            case resource_kind::command_buffer:     return "command_buffer";
            case resource_kind::fence:              return "fence";
            case resource_kind::semaphore:          return "semaphore";
            case resource_kind::swapchain:          return "swapchain";
            case resource_kind::render_pass:        return "render_pass";
            case resource_kind::framebuffer:        return "framebuffer";
            default:                                return "unknown";
        }
    }

    // 指针转字符串
    static std::string ptr_to_str(void* ptr) {
        std::ostringstream oss;
        oss << ptr;
        return oss.str();
    }

    // 格式化字节数为可读字符串
    static std::string format_bytes(size_t bytes) {
        if (bytes == 0) return "0 B";
        if (bytes < 1024) return std::to_string(bytes) + " B";
        if (bytes < 1024 * 1024) {
            return std::to_string(bytes / 1024) + " KB";
        }
        if (bytes < 1024 * 1024 * 1024) {
            return std::to_string(bytes / (1024 * 1024)) + " MB";
        }
        return std::to_string(bytes / (1024 * 1024 * 1024)) + " GB";
    }

    // 获取当前时间字符串
    static std::string get_current_time_str() {
        auto now = std::chrono::system_clock::now();
        auto time_t = std::chrono::system_clock::to_time_t(now);
        std::tm tm{};
        localtime_s(&tm, &time_t);
        char buf[64];
        strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm);
        return std::string(buf);
    }

    // JSON键值对（数值）
    static std::string json_key_value(const std::string& key, size_t value) {
        return "\"" + key + "\": " + std::to_string(value);
    }

    mutable std::mutex viewer_mutex;
    std::unordered_map<std::string, resource_entry> resource_map;  // 指针 -> 条目（快速查找）
    std::vector<resource_entry> resource_list;                      // 有序列表（遍历显示）
};

// ============ 全局便捷函数 ============

// 注册资源到查看器
inline void viewer_register_resource(
    resource_kind kind,
    void* ptr,
    const std::string& name = "",
    size_t memory_size = 0,
    const std::string& additional_info = ""
) {
    resource_viewer::get_instance().register_resource(kind, ptr, name, memory_size, additional_info);
}

// 从查看器注销资源
inline void viewer_unregister_resource(void* ptr) {
    resource_viewer::get_instance().unregister_resource(ptr);
}

// 更新资源信息
inline void viewer_update_resource(void* ptr, const std::string& name, size_t memory_size, const std::string& additional_info) {
    resource_viewer::get_instance().update_resource(ptr, name, memory_size, additional_info);
}

// 获取所有有效资源
inline std::vector<resource_entry> viewer_get_all_resources() {
    return resource_viewer::get_instance().get_valid_resources();
}

// 按类型获取资源
inline std::vector<resource_entry> viewer_get_resources_by_kind(resource_kind kind) {
    return resource_viewer::get_instance().get_resources_by_kind(kind);
}

// 获取资源总数
inline size_t viewer_get_resource_count() {
    return resource_viewer::get_instance().get_resource_count();
}

// 获取总内存使用量
inline size_t viewer_get_total_memory() {
    return resource_viewer::get_instance().get_total_memory();
}

// 打印资源报告
inline void viewer_print_report() {
    resource_viewer::get_instance().print_report();
}

// 导出资源列表为JSON
inline bool viewer_export_json(const std::string& file_path) {
    return resource_viewer::get_instance().export_to_json(file_path);
}

// 导出资源列表为CSV
inline bool viewer_export_csv(const std::string& file_path) {
    return resource_viewer::get_instance().export_to_csv(file_path);
}

// 导出资源列表为文本
inline bool viewer_export_text(const std::string& file_path) {
    return resource_viewer::get_instance().export_to_text(file_path);
}

// 清空资源查看器
inline void viewer_clear() {
    resource_viewer::get_instance().clear();
}

} // namespace debug
} // namespace rhi

#endif // DSWY_RHI_DEBUG_ENABLE -- whole-head wrap end
