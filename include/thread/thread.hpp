/**
 * @file thread.hpp
 * @brief 线程兼容转发模块统一入口
 *
 * 聚合类型别名与便捷函数的向后兼容转发头，真实实现位于 runtime 模块。
 */

#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名与 DSWY_API 说明）
// ==============================================================================

#include "config.hpp"
#include "task_token.hpp"
#include "pool.hpp"

// 本头为聚合入口，不含需要导出的符号，故不使用 DSWY_API 修饰。
// DSWY_API 及其向后兼容别名 MYLIB_API 由 include/config.hpp 统一定义；
// 规范替代入口为 runtime/thread_pool.hpp 与 runtime/task_token.hpp，
// 规范目标为 runtime::thread_pool、runtime::task_token<T>、runtime::get_pool()。

// ==============================================================================
// 变量别名向后兼容区（thread:: 旧名映射到 runtime:: 规范名）
// ==============================================================================

// thread::thread_pool -> runtime::thread_pool（由 thread/pool.hpp 提供）
// thread::task_token<T> -> runtime::task_token<T>（由 thread/task_token.hpp 提供）
// thread::get_pool() -> runtime::get_pool()（由 thread/pool.hpp 提供）
// 禁止自引用别名 using thread_pool = thread_pool; / using task_token = task_token;
// 该写法会触发 C2955（别名模板缺少模板参数）且对调用方无任何作用。

// ==============================================================================
// 正文要求合规区（仅使用 runtime:: 侧规范名）
// ==============================================================================

// 本头无正文实现：新代码请直接包含 runtime/thread_pool.hpp 与
// runtime/task_token.hpp，并使用 runtime:: 侧规范名。
