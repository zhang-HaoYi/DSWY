/**
 * @file task_token.hpp
 * @brief 任务令牌类向后兼容转发头
 *
 * 原 thread::task_token 已迁移至 runtime::task_token；
 * 本头仅保留模板别名转发，真实实现位于 runtime 模块。
 */

#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名与 DSWY_API 说明）
// ==============================================================================

#include "config.hpp"
#include "runtime/task_token.hpp"

// 本头仅含 using 别名转发，不声明需要导出的符号，故不使用 DSWY_API 修饰。
// DSWY_API 及其向后兼容别名 MYLIB_API 由 include/config.hpp 统一定义；
// 规范目标类型为 runtime::task_token<T>。

// ==============================================================================
// 变量别名向后兼容区（thread:: 旧名映射到 runtime:: 规范名）
// ==============================================================================

namespace thread {

// thread::task_token<T> -> runtime::task_token<T>
template<typename T>
using task_token = runtime::task_token<T>;

}  // namespace thread

// ==============================================================================
// 正文要求合规区（仅使用 runtime:: 侧规范名）
// ==============================================================================

// 本头无正文实现：所有任务令牌定义归属于 runtime::task_token<T>，
// 禁止在此新增 thread:: 侧实现或自引用别名。
