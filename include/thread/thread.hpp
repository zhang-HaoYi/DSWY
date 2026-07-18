/**
 * @file thread.hpp
 * @brief 线程模块主入口
 * 
 * 包含线程池和任务令牌的统一入口
 */

#pragma once

#include "task_token.hpp"
#include "pool.hpp"

namespace thread {

// 类型别名，方便使用
using thread_pool = thread_pool;
using task_token = task_token;

}
