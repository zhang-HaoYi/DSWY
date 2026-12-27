/**
 * @file pool.hpp
 * @brief 线程池类向后兼容转发头
 *
 * 原 thread::thread_pool 已迁移至 runtime::thread_pool；
 * 本头仅保留类型别名与便捷函数转发，真实实现位于 runtime 模块。
 */

#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名与 DSWY_API 说明）
// ==============================================================================

#include "config.hpp"
#include "runtime/thread_pool.hpp"

// 本头仅含 using 与 inline 转发，不声明需要导出的符号，故不使用 DSWY_API 修饰。
// DSWY_API 及其向后兼容别名 MYLIB_API 由 include/config.hpp 统一定义；
// 规范目标类型为 runtime::thread_pool、runtime::task_token<T>，
// 规范便捷函数为 runtime::get_pool()。

// ==============================================================================
// 变量别名向后兼容区（thread:: 旧名映射到 runtime:: 规范名）
// ==============================================================================

namespace thread {

// thread::thread_pool -> runtime::thread_pool
using thread_pool = runtime::thread_pool;

// thread::task_token<T> -> runtime::task_token<T>
template<typename T>
using task_token = runtime::task_token<T>;

}  // namespace thread

// ==============================================================================
// 正文要求合规区（仅使用 runtime:: 侧规范名）
// ==============================================================================

namespace thread {

inline runtime::thread_pool& get_pool() {
    return runtime::get_pool();
}

}  // namespace thread
