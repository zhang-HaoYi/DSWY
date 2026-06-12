#pragma once

/**
 * @file shared_detail.hpp
 * @brief communication 模块公共工具函数
 * @details 从 aria2_rpc 和 ffmpeg_wrapper 的 detail 命名空间中提取的跨模块共享工具
 */

#include "../../config.hpp"
#include <string>
#include <filesystem>
#include <stdexcept>

namespace comm::detail {

MYLIB_API char get_path_separator();
MYLIB_API bool is_executable_exists(const std::filesystem::path& path);
[[noreturn]] MYLIB_API void throw_error(const std::string& message);
MYLIB_API std::string base64_encode(const std::string& data);

} // namespace comm::detail
