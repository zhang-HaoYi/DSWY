/**
 * @file docker_result.hpp
 * @brief Docker IPC 子模块结果类型别名入口
 * @details 仅暴露 docker_result<T> 别名，便于调用方按需包含。
 */

#pragma once

#include "docker_error.hpp"

namespace docker_ipc {

/**
 * @brief Docker IPC 模块统一结果类型别名
 * @tparam T 成功时携带的值类型
 */
template<typename T>
using docker_result = mylib::result<T, docker_error>;

} // namespace docker_ipc
