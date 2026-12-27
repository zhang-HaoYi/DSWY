#pragma once
// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


/**
 * @file shared_detail.hpp
 * @brief communication 模块公共工具函数
 * @details 从 aria2_rpc 和 ffmpeg_wrapper 的 detail 命名空间中提取的跨模块共享工具
 */

#include <string>
#include <filesystem>
#include <stdexcept>

namespace comm::detail {

DSWY_API char get_path_separator();
DSWY_API bool is_executable_exists(const std::filesystem::path& path);
[[noreturn]] DSWY_API void throw_error(const std::string& message);
DSWY_API std::string base64_encode(const std::string& data);

} // namespace comm::detail
