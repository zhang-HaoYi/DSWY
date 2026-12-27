/**
 * @file ffmpeg_path_manager.hpp
 * @brief FFmpeg/FFprobe 路径管理器
 * @details 负责查找、验证和管理 ffmpeg/ffprobe 可执行文件路径
 */

#pragma once
// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


#include <string>
#include <memory>
#include <filesystem>


namespace ffmpeg::detail {

/// 路径管理器：查找和管理 ffmpeg/ffprobe 可执行文件
class DSWY_API path_manager {
public:
    path_manager() = default;
    explicit path_manager(const std::string& user_ffmpeg_path);
    ~path_manager() = default;

    /// 检测并设置可执行文件路径
    void detect_paths(const std::string& user_ffmpeg_path = "");

    /// 是否可用（同时检查 ffmpeg 和 ffprobe）
    bool is_available() const;

    /// 获取 ffmpeg 路径
    std::string get_ffmpeg_path() const;
    /// 设置 ffmpeg 路径
    void set_ffmpeg_path(const std::string& path);
    /// 获取 ffprobe 路径
    std::string get_ffprobe_path() const;

    /// 获取 ffmpeg 版本信息
    std::string get_version() const;

    /// 路径转义（处理空格和特殊字符）
    static std::string escape_path(const std::string& path);
    /// 检查路径是否包含特殊字符
    static bool has_problematic_chars(const std::string& path);

private:
    /// 在 PATH 中查找可执行文件
    static std::string find_in_path(const std::string& exe_name);
    /// 在程序目录中查找可执行文件
    static std::string find_in_program_dir(const std::string& exe_name);
    /// 推断 ffprobe 路径（从 ffmpeg 路径推导）
    std::string deduce_ffprobe_path() const;

    std::string ffmpeg_path_;   ///< ffmpeg 可执行文件路径
    std::string ffprobe_path_;  ///< ffprobe 可执行文件路径
};

} // namespace ffmpeg::detail
