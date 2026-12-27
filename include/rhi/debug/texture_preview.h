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
 * @file texture_preview.h
 * @brief RHI纹理预览器
 * 
 * 提供纹理资源列表查看、元数据显示和纹理信息导出功能
 * 与 resource_viewer 配合使用，展示所有已创建的纹理资源详情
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
#include <cmath>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace debug {

// 前向声明：texture_meta_info::get_format_str()（下方 L62）直接调用自由函数，
// 而真正的实现是稍后才定义的 texture_preview::texture_format_to_name 静态成员 ——
// 在 L62 处既未声明也够不着，实测报 C3861（R0 探针根因 4 之一）。
// 修法：提成命名空间自由函数（本声明 + 文件尾定义），实现转发给静态成员。
inline std::string texture_format_to_name(texture_format format);

// 纹理格式信息
struct texture_format_info {
    texture_format format;       // 纹理格式枚举
    std::string name;            // 格式名称
    size_t bytes_per_pixel;      // 每像素字节数
    bool is_srgb;                // 是否为sRGB格式
    bool is_float;               // 是否为浮点格式
    bool has_alpha;              // 是否有Alpha通道
};

// 纹理元数据
struct texture_meta_info {
    std::string name;                       // 纹理名称
    void* ptr;                              // 纹理指针
    texture_type type;                      // 纹理类型
    texture_format format;                  // 纹理格式
    extents3d extents;                      // 纹理尺寸
    uint32_t mip_levels;                    // Mip层级数
    uint32_t array_layers;                  // 数组层数
    texture_usage usage;                    // 纹理用途
    size_t estimated_memory;                // 估算内存占用（字节）
    bool is_valid;                          // 是否有效

    // 获取纹理类型字符串
    std::string get_type_str() const {
        switch (type) {
            case texture_type::texture_2d:  return "2D";
            case texture_type::texture_3d:  return "3D";
            case texture_type::texture_cube: return "Cube";
            default:                        return "Unknown";
        }
    }

    // 获取格式字符串
    std::string get_format_str() const {
        return texture_format_to_name(format);
    }

    // 获取尺寸字符串
    std::string get_extents_str() const {
        if (type == texture_type::texture_3d) {
            return std::to_string(extents.width) + "x"
                 + std::to_string(extents.height) + "x"
                 + std::to_string(extents.depth);
        }
        return std::to_string(extents.width) + "x"
             + std::to_string(extents.height);
    }

    // 获取估算内存的字符串
    std::string get_memory_str() const {
        if (estimated_memory == 0) return "N/A";
        if (estimated_memory < 1024) return std::to_string(estimated_memory) + " B";
        if (estimated_memory < 1024 * 1024) {
            return std::to_string(estimated_memory / 1024) + " KB";
        }
        return std::to_string(estimated_memory / (1024 * 1024)) + " MB";
    }

    // 生成完整描述字符串
    std::string to_string() const {
        std::ostringstream oss;
        oss << "[" << get_type_str() << "] "
            << name
            << " | 格式: " << get_format_str()
            << " | 尺寸: " << get_extents_str()
            << " | Mips: " << mip_levels
            << " | 层数: " << array_layers
            << " | 内存: " << get_memory_str();
        return oss.str();
    }

    // 转换为JSON格式
    std::string to_json() const {
        std::ostringstream oss;
        oss << "    {\n";
        oss << "      \"name\": \"" << name << "\",\n";
        oss << "      \"ptr\": \"" << ptr << "\",\n";
        oss << "      \"type\": \"" << get_type_str() << "\",\n";
        oss << "      \"format\": \"" << get_format_str() << "\",\n";
        oss << "      \"width\": " << extents.width << ",\n";
        oss << "      \"height\": " << extents.height << ",\n";
        oss << "      \"depth\": " << extents.depth << ",\n";
        oss << "      \"mip_levels\": " << mip_levels << ",\n";
        oss << "      \"array_layers\": " << array_layers << ",\n";
        oss << "      \"estimated_memory_bytes\": " << estimated_memory << ",\n";
        oss << "      \"is_valid\": " << (is_valid ? "true" : "false") << "\n";
        oss << "    }";
        return oss.str();
    }
};

// 纹理预览器（单例模式）
class texture_preview {
public:
    static texture_preview& get_instance() {
        static texture_preview instance;
        return instance;
    }

    // 注册纹理元数据
    void register_texture(
        void* ptr,
        const std::string& name,
        texture_type type,
        texture_format format,
        extents3d extents,
        uint32_t mip_levels,
        uint32_t array_layers,
        texture_usage usage
    ) {
        std::lock_guard<std::mutex> lock(preview_mutex);

        texture_meta_info info;
        info.ptr = ptr;
        info.name = name.empty() ? ("texture_" + ptr_to_str(ptr)) : name;
        info.type = type;
        info.format = format;
        info.extents = extents;
        info.mip_levels = mip_levels > 0 ? mip_levels : 1;
        info.array_layers = array_layers > 0 ? array_layers : 1;
        info.usage = usage;
        info.estimated_memory = estimate_texture_memory(format, extents, info.mip_levels, info.array_layers);
        info.is_valid = true;

        texture_map[ptr_to_str(ptr)] = info;

        // 同时注册到资源查看器
        resource_viewer::get_instance().register_resource(
            resource_kind::texture,
            ptr,
            info.name,
            info.estimated_memory,
            info.to_string()
        );

#if DSWY_RHI_DEBUG_ENABLE
        if (should_log(debug_level::verbose)) {
            print(MES::_log, "纹理预览器注册: " + info.to_string());
        }
#endif
    }

    // 注销纹理
    void unregister_texture(void* ptr) {
        std::lock_guard<std::mutex> lock(preview_mutex);

        std::string key = ptr_to_str(ptr);
        auto it = texture_map.find(key);
        if (it != texture_map.end()) {
            it->second.is_valid = false;
            resource_viewer::get_instance().unregister_resource(ptr);
        }
    }

    // 获取所有纹理元数据
    std::vector<texture_meta_info> get_all_textures() const {
        std::lock_guard<std::mutex> lock(preview_mutex);

        std::vector<texture_meta_info> result;
        for (const auto& [key, info] : texture_map) {
            (void)key;
            if (info.is_valid) {
                result.push_back(info);
            }
        }
        return result;
    }

    // 获取纹理计数
    size_t get_texture_count() const {
        std::lock_guard<std::mutex> lock(preview_mutex);
        size_t count = 0;
        for (const auto& [key, info] : texture_map) {
            (void)key;
            if (info.is_valid) count++;
        }
        return count;
    }

    // 获取纹理总内存
    size_t get_total_texture_memory() const {
        std::lock_guard<std::mutex> lock(preview_mutex);
        size_t total = 0;
        for (const auto& [key, info] : texture_map) {
            (void)key;
            if (info.is_valid) {
                total += info.estimated_memory;
            }
        }
        return total;
    }

    // 生成纹理报告
    std::string generate_report() const {
        std::lock_guard<std::mutex> lock(preview_mutex);

        size_t count = get_texture_count();
        size_t total_mem = get_total_texture_memory();

        std::ostringstream oss;
        oss << "========== 纹理预览报告 ==========\n";
        oss << "纹理总数: " << count << "\n";
        oss << "总内存: " << format_bytes(total_mem) << "\n";
        oss << "\n--- 纹理详情 ---\n";

        if (texture_map.empty()) {
            oss << "  (无纹理)\n";
        } else {
            int index = 0;
            for (const auto& [key, info] : texture_map) {
                (void)key;
                if (!info.is_valid) continue;
                oss << "  [" << (++index) << "] " << info.to_string() << "\n";
            }
        }

        oss << "==================================\n";
        return oss.str();
    }

    // 导出纹理列表为JSON
    bool export_to_json(const std::string& file_path) const {
        std::lock_guard<std::mutex> lock(preview_mutex);

        std::ofstream file(file_path);
        if (!file.is_open()) {
            print(MES::_err, "无法打开文件: " + file_path);
            return false;
        }

        file << "{\n";
        file << "  \"texture_count\": " << get_texture_count() << ",\n";
        file << "  \"total_memory_bytes\": " << get_total_texture_memory() << ",\n";
        file << "  \"textures\": [\n";

        bool first = true;
        for (const auto& [key, info] : texture_map) {
            (void)key;
            if (!info.is_valid) continue;
            if (!first) file << ",\n";
            file << info.to_json();
            first = false;
        }

        file << "\n  ]\n";
        file << "}\n";
        file.close();

        print(MES::_inf, "纹理列表已导出到: " + file_path);
        return true;
    }

    // 导出纹理列表为CSV
    bool export_to_csv(const std::string& file_path) const {
        std::lock_guard<std::mutex> lock(preview_mutex);

        std::ofstream file(file_path);
        if (!file.is_open()) {
            print(MES::_err, "无法打开文件: " + file_path);
            return false;
        }

        file << "name,type,format,width,height,depth,mip_levels,array_layers,"
             << "estimated_memory_bytes\n";

        for (const auto& [key, info] : texture_map) {
            (void)key;
            if (!info.is_valid) continue;
            file << "\"" << info.name << "\","
                 << info.get_type_str() << ","
                 << info.get_format_str() << ","
                 << info.extents.width << ","
                 << info.extents.height << ","
                 << info.extents.depth << ","
                 << info.mip_levels << ","
                 << info.array_layers << ","
                 << info.estimated_memory << "\n";
        }

        file.close();
        print(MES::_inf, "纹理列表已导出到: " + file_path);
        return true;
    }

    // 打印纹理报告
    void print_report() const {
        print(MES::_inf, generate_report());
    }

    // 清空预览器
    void clear() {
        std::lock_guard<std::mutex> lock(preview_mutex);
        texture_map.clear();
        RHI_DEBUG_INFO("纹理预览器已清空");
    }

    // ============ 静态工具函数 ============

    // 纹理格式转名称
    static std::string texture_format_to_name(texture_format format) {
        switch (format) {
            case texture_format::r8g8b8a8_unorm:   return "RGBA8_UNORM";
            case texture_format::r8g8b8a8_srgb:    return "RGBA8_SRGB";
            case texture_format::b8g8r8a8_unorm:   return "BGRA8_UNORM";
            case texture_format::b8g8r8a8_srgb:    return "BGRA8_SRGB";
            case texture_format::r32g32b32a32_float: return "RGBA32_FLOAT";
            case texture_format::r32g32_float:      return "RG32_FLOAT";
            case texture_format::r32_float:         return "R32_FLOAT";
            // 整数格式：字节数按 4 字节/通道计入内存估算，名称带 _UINT 以免与浮点混淆
            case texture_format::r32_uint:          return "R32_UINT";
            case texture_format::r32g32_uint:       return "RG32_UINT";
            default:                                return "NONE";
        }
    }

    // 获取格式的每像素字节数
    static size_t get_format_bytes_per_pixel(texture_format format) {
        switch (format) {
            case texture_format::r8g8b8a8_unorm:
            case texture_format::r8g8b8a8_srgb:
            case texture_format::b8g8r8a8_unorm:
            case texture_format::b8g8r8a8_srgb:
                return 4;
            case texture_format::r32g32b32a32_float:
                return 16;
            case texture_format::r32g32_float:
                return 8;
            case texture_format::r32_float:
            case texture_format::r32_uint:
                return 4;
            case texture_format::r32g32_uint:
                return 8;
            default:
                return 0;
        }
    }

    // 获取格式信息
    static texture_format_info get_format_info(texture_format format) {
        texture_format_info info;
        info.format = format;
        info.name = texture_format_to_name(format);
        info.bytes_per_pixel = get_format_bytes_per_pixel(format);

        switch (format) {
            case texture_format::r8g8b8a8_srgb:
            case texture_format::b8g8r8a8_srgb:
                info.is_srgb = true;
                info.is_float = false;
                info.has_alpha = true;
                break;
            case texture_format::r8g8b8a8_unorm:
            case texture_format::b8g8r8a8_unorm:
                info.is_srgb = false;
                info.is_float = false;
                info.has_alpha = true;
                break;
            case texture_format::r32g32b32a32_float:
                info.is_srgb = false;
                info.is_float = true;
                info.has_alpha = true;
                break;
            case texture_format::r32g32_float:
            case texture_format::r32_float:
                info.is_srgb = false;
                info.is_float = true;
                info.has_alpha = false;
                break;
            case texture_format::r32_uint:
            case texture_format::r32g32_uint:
                // 整数格式既非 sRGB 也非浮点：调试转储须按无符号整数解读，
                // 不能走浮点归一化路径
                info.is_srgb = false;
                info.is_float = false;
                info.has_alpha = false;
                break;
            default:
                info.is_srgb = false;
                info.is_float = false;
                info.has_alpha = false;
                break;
        }

        return info;
    }

    // 估算纹理内存（考虑Mip链）
    static size_t estimate_texture_memory(
        texture_format format,
        extents3d extents,
        uint32_t mip_levels,
        uint32_t array_layers
    ) {
        size_t bpp = get_format_bytes_per_pixel(format);
        if (bpp == 0) return 0;

        size_t total = 0;
        uint32_t w = extents.width;
        uint32_t h = extents.height;
        uint32_t d = std::max(extents.depth, 1u);

        for (uint32_t mip = 0; mip < mip_levels; ++mip) {
            size_t mip_size = static_cast<size_t>(w) * h * d * bpp * array_layers;
            total += mip_size;

            // 下一级Mip尺寸减半
            if (w > 1) w /= 2;
            if (h > 1) h /= 2;
            if (d > 1) d /= 2;
        }

        return total;
    }

private:
    texture_preview() = default;
    ~texture_preview() = default;
    texture_preview(const texture_preview&) = delete;
    texture_preview& operator=(const texture_preview&) = delete;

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

    mutable std::mutex preview_mutex;
    std::unordered_map<std::string, texture_meta_info> texture_map;
};

// ============ 全局便捷函数 ============

// 注册纹理
inline void preview_register_texture(
    void* ptr,
    const std::string& name,
    texture_type type,
    texture_format format,
    extents3d extents,
    uint32_t mip_levels = 1,
    uint32_t array_layers = 1,
    texture_usage usage = texture_usage::sampled
) {
    texture_preview::get_instance().register_texture(
        ptr, name, type, format, extents, mip_levels, array_layers, usage
    );
}

// 注销纹理
inline void preview_unregister_texture(void* ptr) {
    texture_preview::get_instance().unregister_texture(ptr);
}

// 获取所有纹理
inline std::vector<texture_meta_info> preview_get_all_textures() {
    return texture_preview::get_instance().get_all_textures();
}

// 获取纹理数量
inline size_t preview_get_texture_count() {
    return texture_preview::get_instance().get_texture_count();
}

// 获取纹理总内存
inline size_t preview_get_total_texture_memory() {
    return texture_preview::get_instance().get_total_texture_memory();
}

// 打印纹理报告
inline void preview_print_report() {
    texture_preview::get_instance().print_report();
}

// 导出纹理列表为JSON
inline bool preview_export_json(const std::string& file_path) {
    return texture_preview::get_instance().export_to_json(file_path);
}

// 导出纹理列表为CSV
inline bool preview_export_csv(const std::string& file_path) {
    return texture_preview::get_instance().export_to_csv(file_path);
}

// 清空纹理预览器
inline void preview_clear() {
    texture_preview::get_instance().clear();
}

// 自由函数实现：转发给 texture_preview 的静态工具（声明见文件头）。
inline std::string texture_format_to_name(texture_format format) {
    return texture_preview::texture_format_to_name(format);
}

} // namespace debug
} // namespace rhi

#endif // DSWY_RHI_DEBUG_ENABLE -- whole-head wrap end
