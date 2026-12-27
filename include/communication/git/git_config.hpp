/**
 * @file git_config.hpp
 * @brief git 路径解析与校验入口
 * @details 解析优先级：显式路径 > 环境变量 DSWY_GIT_PATH > PATH 搜索；
 *          解析入口全部 try/catch，绝不向调用方抛出。
 */

#pragma once
// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


#include "git_error.hpp"

#include <string>

namespace comm::git {

/**
 * @brief 校验 git 可执行文件路径（必须非空且为普通文件）
 * @param path UTF-8 路径
 * @return 通过返回 success；否则返回 git_path_invalid（message 含原因）
 */
DSWY_API GitResult<void> validate_git_executable(const std::string& path);

/**
 * @brief 解析 git 可执行文件路径
 * @param explicit_path 显式路径；非空时优先使用，非法直接失败不回退
 * @return 解析后的 UTF-8 路径；全部来源未命中返回 git_not_found
 */
DSWY_API GitResult<std::string> resolve_git_path(const std::string& explicit_path);

} // namespace comm::git
