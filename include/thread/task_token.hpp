/**
 * @file task_token.hpp
 * @brief 任务令牌类（向后兼容转发）
 *
 * 原 thread::task_token 已迁移到 runtime::task_token
 * 本文件提供向后兼容
 */

#pragma once

// 转发到 runtime 模块
#include "runtime/task_token.hpp"

namespace thread {

// 向后兼容别名：thread::task_token -> runtime::task_token
template<typename T>
using task_token = runtime::task_token<T>;

}
