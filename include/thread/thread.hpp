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

// 类型别名由子头文件转发提供，此处不再重复声明自引用别名：
//   thread::thread_pool → thread/pool.hpp（转发到 runtime::thread_pool）
//   thread::task_token<T> → thread/task_token.hpp（转发到 runtime::task_token<T>）
// 原 `using thread_pool = thread_pool;` / `using task_token = task_token;`
// 会触发 C2955（别名模板缺少模板参数）且对调用方无任何作用。

}
