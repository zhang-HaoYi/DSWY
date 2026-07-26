/**
 * @file pool.hpp
 * @brief 线程池类（向后兼容转发）
 *
 * 原 thread::thread_pool 已迁移到 runtime::thread_pool
 * 本文件提供向后兼容，将 thread::thread_pool 转发到 runtime::thread_pool
 */

#pragma once

// 转发到 runtime 模块
#include "runtime/thread_pool.hpp"

namespace thread {

// 向后兼容别名：thread::thread_pool -> runtime::thread_pool
using thread_pool = runtime::thread_pool;

// 向后兼容别名：thread::task_token -> runtime::task_token
template<typename T>
using task_token = runtime::task_token<T>;

// 向后兼容便捷函数
inline thread_pool& get_pool() {
    return runtime::get_pool();
}

}
