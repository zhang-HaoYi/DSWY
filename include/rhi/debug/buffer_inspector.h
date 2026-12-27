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
 * @file buffer_inspector.h
 * @brief RHI缓冲区检查器
 * 
 * 提供缓冲区资源列表查看、元数据显示和数据内容检查功能
 * 支持十六进制查看、格式化显示和数据导出
 */

#include "resource_viewer.h"
#include "debug_macros.h"
#include "../../message/print.hpp"
#include "../types.h"
#include <string>
#include <vector>
#include <unordered_map>
#include <algorithm>
#include <mutex>
#include <sstream>
#include <fstream>
#include <iomanip>
#include <cstring>
#include <cctype>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace debug {

// 缓冲区元数据
struct buffer_meta_info {
    std::string name;                       // 缓冲区名称
    void* ptr;                              // 缓冲区指针
    size_t size;                            // 缓冲区大小（字节）
    buffer_type type;                       // 缓冲区类型
    buffer_usage usage;                     // 缓冲区用途
    memory_property memory;                 // 内存属性
    bool is_mapped;                         // 是否已映射
    bool is_valid;                          // 是否有效

    // 获取缓冲区类型字符串
    std::string get_type_str() const {
        switch (type) {
            case buffer_type::vertex:   return "Vertex";
            case buffer_type::index:    return "Index";
            case buffer_type::uniform:  return "Uniform";
            case buffer_type::storage:  return "Storage";
            case buffer_type::staging:  return "Staging";
            default:                    return "Unknown";
        }
    }

    // 获取内存属性字符串
    std::string get_memory_str() const {
        std::string result;
        if (static_cast<int>(memory) == 0) {
            result = "DeviceLocal";
        } else {
            if (static_cast<int>(memory) & static_cast<int>(memory_property::host_visible)) {
                result += "HostVisible ";
            }
            if (static_cast<int>(memory) & static_cast<int>(memory_property::host_coherent)) {
                result += "HostCoherent ";
            }
            if (static_cast<int>(memory) & static_cast<int>(memory_property::device_local)) {
                result += "DeviceLocal";
            }
            if (result.empty()) result = "Unknown";
        }
        return result;
    }

    // 获取大小字符串
    std::string get_size_str() const {
        if (size == 0) return "0 B";
        if (size < 1024) return std::to_string(size) + " B";
        if (size < 1024 * 1024) {
            return std::to_string(size / 1024) + " KB (" + std::to_string(size) + " B)";
        }
        return std::to_string(size / (1024 * 1024)) + " MB ("
             + std::to_string(size / 1024) + " KB)";
    }

    // 生成完整描述字符串
    std::string to_string() const {
        std::ostringstream oss;
        oss << "[" << get_type_str() << "] "
            << name
            << " | 大小: " << get_size_str()
            << " | 内存: " << get_memory_str()
            << " | " << (is_mapped ? "已映射" : "未映射");
        return oss.str();
    }

    // 转换为JSON格式
    std::string to_json() const {
        std::ostringstream oss;
        oss << "    {\n";
        oss << "      \"name\": \"" << name << "\",\n";
        oss << "      \"ptr\": \"" << ptr << "\",\n";
        oss << "      \"type\": \"" << get_type_str() << "\",\n";
        oss << "      \"size_bytes\": " << size << ",\n";
        oss << "      \"memory_property\": \"" << get_memory_str() << "\",\n";
        oss << "      \"is_mapped\": " << (is_mapped ? "true" : "false") << ",\n";
        oss << "      \"is_valid\": " << (is_valid ? "true" : "false") << "\n";
        oss << "    }";
        return oss.str();
    }
};

// 缓冲区数据视图（十六进制显示用）
struct buffer_data_view {
    size_t offset;              // 数据偏移量
    std::string hex_data;       // 十六进制数据
    std::string ascii_data;     // ASCII可读数据
    std::string type_hint;      // 类型提示（float/int/uint）
    std::string value_preview;  // 值预览

    buffer_data_view() : offset(0) {}
};

// 缓冲区查看器配置
struct buffer_inspector_config {
    size_t bytes_per_line = 16;             // 每行显示字节数
    size_t max_preview_size = 1024;         // 最大预览大小（字节）
    bool show_ascii = true;                 // 显示ASCII侧
    bool show_offset = true;                // 显示偏移量
    bool group_by_type = false;             // 按类型分组
};

// 缓冲区检查器（单例模式）
class buffer_inspector {
public:
    static buffer_inspector& get_instance() {
        static buffer_inspector instance;
        return instance;
    }

    // 注册缓冲区
    void register_buffer(
        void* ptr,
        const std::string& name,
        size_t size,
        buffer_type type,
        buffer_usage usage,
        memory_property memory
    ) {
        std::lock_guard<std::mutex> lock(inspector_mutex);

        buffer_meta_info info;
        info.ptr = ptr;
        info.name = name.empty() ? ("buffer_" + ptr_to_str(ptr)) : name;
        info.size = size;
        info.type = type;
        info.usage = usage;
        info.memory = memory;
        info.is_mapped = false;
        info.is_valid = true;

        buffer_map[ptr_to_str(ptr)] = info;

        // 同时注册到资源查看器
        resource_viewer::get_instance().register_resource(
            resource_kind::buffer,
            ptr,
            info.name,
            info.size,
            info.to_string()
        );

#if DSWY_RHI_DEBUG_ENABLE
        if (should_log(debug_level::verbose)) {
            print(MES::_log, "缓冲区检查器注册: " + info.to_string());
        }
#endif
    }

    // 注销缓冲区
    void unregister_buffer(void* ptr) {
        std::lock_guard<std::mutex> lock(inspector_mutex);

        std::string key = ptr_to_str(ptr);
        auto it = buffer_map.find(key);
        if (it != buffer_map.end()) {
            it->second.is_valid = false;
            resource_viewer::get_instance().unregister_resource(ptr);
        }
    }

    // 标记缓冲区为已映射
    void mark_mapped(void* ptr) {
        std::lock_guard<std::mutex> lock(inspector_mutex);

        std::string key = ptr_to_str(ptr);
        auto it = buffer_map.find(key);
        if (it != buffer_map.end()) {
            it->second.is_mapped = true;
        }
    }

    // 标记缓冲区为未映射
    void mark_unmapped(void* ptr) {
        std::lock_guard<std::mutex> lock(inspector_mutex);

        std::string key = ptr_to_str(ptr);
        auto it = buffer_map.find(key);
        if (it != buffer_map.end()) {
            it->second.is_mapped = false;
        }
    }

    // 获取所有缓冲区元数据
    std::vector<buffer_meta_info> get_all_buffers() const {
        std::lock_guard<std::mutex> lock(inspector_mutex);

        std::vector<buffer_meta_info> result;
        for (const auto& [key, info] : buffer_map) {
            (void)key;
            if (info.is_valid) {
                result.push_back(info);
            }
        }
        return result;
    }

    // 按类型获取缓冲区
    std::vector<buffer_meta_info> get_buffers_by_type(buffer_type type) const {
        std::lock_guard<std::mutex> lock(inspector_mutex);

        std::vector<buffer_meta_info> result;
        for (const auto& [key, info] : buffer_map) {
            (void)key;
            if (info.is_valid && info.type == type) {
                result.push_back(info);
            }
        }
        return result;
    }

    // 获取缓冲区计数
    size_t get_buffer_count() const {
        std::lock_guard<std::mutex> lock(inspector_mutex);
        size_t count = 0;
        for (const auto& [key, info] : buffer_map) {
            (void)key;
            if (info.is_valid) count++;
        }
        return count;
    }

    // 获取缓冲区总内存
    size_t get_total_buffer_memory() const {
        std::lock_guard<std::mutex> lock(inspector_mutex);
        size_t total = 0;
        for (const auto& [key, info] : buffer_map) {
            (void)key;
            if (info.is_valid) {
                total += info.size;
            }
        }
        return total;
    }

    // 检查缓冲区是否存在
    bool has_buffer(void* ptr) const {
        std::lock_guard<std::mutex> lock(inspector_mutex);
        std::string key = ptr_to_str(ptr);
        auto it = buffer_map.find(key);
        return it != buffer_map.end() && it->second.is_valid;
    }

    // 获取缓冲区信息
    std::optional<buffer_meta_info> get_buffer_info(void* ptr) const {
        std::lock_guard<std::mutex> lock(inspector_mutex);
        std::string key = ptr_to_str(ptr);
        auto it = buffer_map.find(key);
        if (it != buffer_map.end() && it->second.is_valid) {
            return it->second;
        }
        return std::nullopt;
    }

    // 生成十六进制数据视图（需传入已映射的数据指针）
    std::vector<buffer_data_view> generate_hex_view(
        const void* data,
        size_t data_size,
        const buffer_inspector_config& config = buffer_inspector_config()
    ) const {
        std::vector<buffer_data_view> views;

        if (!data || data_size == 0) return views;

        size_t preview_size = std::min(data_size, config.max_preview_size);
        const uint8_t* bytes = static_cast<const uint8_t*>(data);

        for (size_t offset = 0; offset < preview_size; offset += config.bytes_per_line) {
            buffer_data_view view;
            view.offset = offset;

            size_t line_size = std::min(config.bytes_per_line, preview_size - offset);

            // 十六进制数据
            std::ostringstream hex_oss;
            std::ostringstream ascii_oss;

            for (size_t i = 0; i < line_size; ++i) {
                if (i > 0 && i % 4 == 0) {
                    hex_oss << " ";  // 每4字节加空格分隔
                }
                hex_oss << std::hex << std::setw(2) << std::setfill('0')
                        << static_cast<int>(bytes[offset + i]) << " ";

                char c = static_cast<char>(bytes[offset + i]);
                ascii_oss << (std::isprint(static_cast<unsigned char>(c)) ? c : '.');
            }

            // 填充剩余空格（保持对齐）
            size_t remaining = config.bytes_per_line - line_size;
            for (size_t i = 0; i < remaining; ++i) {
                if (i > 0 && (line_size + i) % 4 == 0) {
                    hex_oss << " ";
                }
                hex_oss << "   ";
            }

            view.hex_data = hex_oss.str();
            view.ascii_data = ascii_oss.str();

            // 尝试类型提示（前几个值）
            if (line_size >= 4) {
                float float_val;
                std::memcpy(&float_val, &bytes[offset], sizeof(float));
                view.type_hint = "float";
                view.value_preview = std::to_string(float_val);
            }

            views.push_back(view);
        }

        // 如果数据被截断，添加提示
        if (preview_size < data_size) {
            buffer_data_view trunc_view;
            trunc_view.offset = preview_size;
            trunc_view.hex_data = "... (剩余 " + std::to_string(data_size - preview_size) + " 字节未显示)";
            views.push_back(trunc_view);
        }

        return views;
    }

    // 生成缓冲区报告
    std::string generate_report() const {
        std::lock_guard<std::mutex> lock(inspector_mutex);

        size_t count = get_buffer_count();
        size_t total_mem = get_total_buffer_memory();

        // 按类型统计
        size_t vertex_count = 0, index_count = 0, uniform_count = 0, storage_count = 0, staging_count = 0;
        size_t vertex_mem = 0, index_mem = 0, uniform_mem = 0, storage_mem = 0, staging_mem = 0;

        for (const auto& [key, info] : buffer_map) {
            (void)key;
            if (!info.is_valid) continue;
            switch (info.type) {
                case buffer_type::vertex:
                    vertex_count++; vertex_mem += info.size; break;
                case buffer_type::index:
                    index_count++; index_mem += info.size; break;
                case buffer_type::uniform:
                    uniform_count++; uniform_mem += info.size; break;
                case buffer_type::storage:
                    storage_count++; storage_mem += info.size; break;
                case buffer_type::staging:
                    staging_count++; staging_mem += info.size; break;
            }
        }

        std::ostringstream oss;
        oss << "========== 缓冲区检查报告 ==========\n";
        oss << "缓冲区总数: " << count << "\n";
        oss << "总内存: " << format_bytes(total_mem) << "\n";
        oss << "\n--- 按类型统计 ---\n";
        oss << "  Vertex:  " << vertex_count << " (" << format_bytes(vertex_mem) << ")\n";
        oss << "  Index:   " << index_count << " (" << format_bytes(index_mem) << ")\n";
        oss << "  Uniform: " << uniform_count << " (" << format_bytes(uniform_mem) << ")\n";
        oss << "  Storage: " << storage_count << " (" << format_bytes(storage_mem) << ")\n";
        oss << "  Staging: " << staging_count << " (" << format_bytes(staging_mem) << ")\n";
        oss << "\n--- 缓冲区详情 ---\n";

        if (buffer_map.empty()) {
            oss << "  (无缓冲区)\n";
        } else {
            int index = 0;
            for (const auto& [key, info] : buffer_map) {
                (void)key;
                if (!info.is_valid) continue;
                oss << "  [" << (++index) << "] " << info.to_string() << "\n";
            }
        }

        oss << "=====================================\n";
        return oss.str();
    }

    // 导出缓冲区列表为JSON
    bool export_to_json(const std::string& file_path) const {
        std::lock_guard<std::mutex> lock(inspector_mutex);

        std::ofstream file(file_path);
        if (!file.is_open()) {
            print(MES::_err, "无法打开文件: " + file_path);
            return false;
        }

        file << "{\n";
        file << "  \"buffer_count\": " << get_buffer_count() << ",\n";
        file << "  \"total_memory_bytes\": " << get_total_buffer_memory() << ",\n";
        file << "  \"buffers\": [\n";

        bool first = true;
        for (const auto& [key, info] : buffer_map) {
            (void)key;
            if (!info.is_valid) continue;
            if (!first) file << ",\n";
            file << info.to_json();
            first = false;
        }

        file << "\n  ]\n";
        file << "}\n";
        file.close();

        print(MES::_inf, "缓冲区列表已导出到: " + file_path);
        return true;
    }

    // 导出缓冲区列表为CSV
    bool export_to_csv(const std::string& file_path) const {
        std::lock_guard<std::mutex> lock(inspector_mutex);

        std::ofstream file(file_path);
        if (!file.is_open()) {
            print(MES::_err, "无法打开文件: " + file_path);
            return false;
        }

        file << "name,type,size_bytes,memory_property,is_mapped\n";
        for (const auto& [key, info] : buffer_map) {
            (void)key;
            if (!info.is_valid) continue;
            file << "\"" << info.name << "\","
                 << info.get_type_str() << ","
                 << info.size << ","
                 << info.get_memory_str() << ","
                 << (info.is_mapped ? "true" : "false") << "\n";
        }

        file.close();
        print(MES::_inf, "缓冲区列表已导出到: " + file_path);
        return true;
    }

    // 导出十六进制数据到文本文件
    bool export_hex_data(
        const void* data,
        size_t data_size,
        const std::string& file_path,
        const buffer_inspector_config& config = buffer_inspector_config()
    ) const {
        std::ofstream file(file_path);
        if (!file.is_open()) {
            print(MES::_err, "无法打开文件: " + file_path);
            return false;
        }

        auto views = generate_hex_view(data, data_size, config);
        for (const auto& view : views) {
            if (config.show_offset) {
                file << std::hex << std::setw(8) << std::setfill('0')
                     << view.offset << "  ";
            }

            file << "| " << view.hex_data << " |";

            if (config.show_ascii) {
                file << " " << view.ascii_data;
            }

            file << "\n";
        }

        file.close();
        print(MES::_inf, "缓冲区数据已导出到: " + file_path);
        return true;
    }

    // 打印缓冲区报告
    void print_report() const {
        print(MES::_inf, generate_report());
    }

    // 清空检查器
    void clear() {
        std::lock_guard<std::mutex> lock(inspector_mutex);
        buffer_map.clear();
        RHI_DEBUG_INFO("缓冲区检查器已清空");
    }

private:
    buffer_inspector() = default;
    ~buffer_inspector() = default;
    buffer_inspector(const buffer_inspector&) = delete;
    buffer_inspector& operator=(const buffer_inspector&) = delete;

    static std::string ptr_to_str(void* ptr) {
        std::ostringstream oss;
        oss << ptr;
        return oss.str();
    }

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

    mutable std::mutex inspector_mutex;
    std::unordered_map<std::string, buffer_meta_info> buffer_map;
};

// ============ 全局便捷函数 ============

// 注册缓冲区
inline void inspector_register_buffer(
    void* ptr,
    const std::string& name,
    size_t size,
    buffer_type type,
    buffer_usage usage,
    memory_property memory
) {
    buffer_inspector::get_instance().register_buffer(ptr, name, size, type, usage, memory);
}

// 注销缓冲区
inline void inspector_unregister_buffer(void* ptr) {
    buffer_inspector::get_instance().unregister_buffer(ptr);
}

// 标记缓冲区为已映射
inline void inspector_mark_mapped(void* ptr) {
    buffer_inspector::get_instance().mark_mapped(ptr);
}

// 标记缓冲区为未映射
inline void inspector_mark_unmapped(void* ptr) {
    buffer_inspector::get_instance().mark_unmapped(ptr);
}

// 获取所有缓冲区
inline std::vector<buffer_meta_info> inspector_get_all_buffers() {
    return buffer_inspector::get_instance().get_all_buffers();
}

// 获取缓冲区数量
inline size_t inspector_get_buffer_count() {
    return buffer_inspector::get_instance().get_buffer_count();
}

// 获取缓冲区总内存
inline size_t inspector_get_total_buffer_memory() {
    return buffer_inspector::get_instance().get_total_buffer_memory();
}

// 检查缓冲区是否存在
inline bool inspector_has_buffer(void* ptr) {
    return buffer_inspector::get_instance().has_buffer(ptr);
}

// 打印缓冲区报告
inline void inspector_print_report() {
    buffer_inspector::get_instance().print_report();
}

// 导出缓冲区列表为JSON
inline bool inspector_export_json(const std::string& file_path) {
    return buffer_inspector::get_instance().export_to_json(file_path);
}

// 导出缓冲区列表为CSV
inline bool inspector_export_csv(const std::string& file_path) {
    return buffer_inspector::get_instance().export_to_csv(file_path);
}

// 导出十六进制数据
inline bool inspector_export_hex(
    const void* data,
    size_t data_size,
    const std::string& file_path
) {
    return buffer_inspector::get_instance().export_hex_data(data, data_size, file_path);
}

// 清空缓冲区检查器
inline void inspector_clear() {
    buffer_inspector::get_instance().clear();
}

} // namespace debug
} // namespace rhi

#endif // DSWY_RHI_DEBUG_ENABLE -- whole-head wrap end
