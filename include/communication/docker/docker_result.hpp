/**
 * @file docker_result.hpp
 * @brief Docker IPC 子模块结果类型别名入口
 * @details 仅暴露 docker_result<T> 别名，便于调用方按需包含。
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


#include "docker_error.hpp"

namespace docker_ipc {

/**
 * @brief Docker IPC 模块统一结果类型别名
 * @tparam T 成功时携带的值类型
 */
template<typename T>
using docker_result = mylib::result<T, docker_error>;

} // namespace docker_ipc
