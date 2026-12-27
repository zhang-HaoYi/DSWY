/**
 * @file git_error.hpp
 * @brief git 子模块统一错误类型
 * @details 定义 comm::git 领域错误枚举，并提供 ADL 可用的 error_message 重载，
 *          使 git 模块的公共 API 统一使用 dswy::result<T, GitError> 作为返回值。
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


#include "../../dswy/result.hpp"
#include <ostream>
#include <string>

namespace comm::git {

/**
 * @brief git 子模块领域错误枚举
 * @details 第一项必须为 success = 0，以符合 dswy::result<T, E> 的成功判定约定。
 */
enum class GitError {
    success = 0,              ///< 成功
    git_not_found,            ///< 未解析到 git 可执行文件
    git_path_invalid,         ///< git 路径不存在或不是普通文件
    invalid_argument,         ///< 参数非法（空参数、控制字符、路径文本无法解码）
    process_start_failed,     ///< 子进程创建失败
    process_io_failed,        ///< 管道读写失败
    timeout,                  ///< 命令执行超时
    nonzero_exit,             ///< 子进程返回非零退出码
    output_limit_exceeded,    ///< 输出超过上限，已中止并清理进程
    destination_exists,       ///< clone 目标已存在且非空（git 不允许克隆进非空目录）
    not_a_repository,         ///< 目标目录不存在或缺少 .git（pull 目标不是工作区）
    internal_error            ///< 内部错误
};

/**
 * @brief git 子模块统一结果类型别名
 */
template<typename T>
using GitResult = dswy::result<T, GitError>;

/**
 * @brief GitError 的中文描述（ADL）
 * @details 该重载位于 comm::git 命名空间内，dswy::result 的 error_string() 会通过 ADL
 *          优先找到此函数，从而输出模块级精确错误描述。
 */
inline std::string error_message(GitError e) {
    switch (e) {
        case GitError::success: return "成功";
        case GitError::git_not_found: return "未找到 git 可执行文件";
        case GitError::git_path_invalid: return "git 路径无效（不存在或不是文件）";
        case GitError::invalid_argument: return "参数非法";
        case GitError::process_start_failed: return "子进程创建失败";
        case GitError::process_io_failed: return "管道读写失败";
        case GitError::timeout: return "命令执行超时";
        case GitError::nonzero_exit: return "子进程返回非零退出码";
        case GitError::output_limit_exceeded: return "输出超过上限";
        case GitError::destination_exists: return "clone 目标已存在且非空";
        case GitError::not_a_repository: return "目标不是 git 工作区（缺少 .git）";
        case GitError::internal_error: return "内部错误";
        default: return "未知 git 错误";
    }
}

/**
 * @brief GitError 的流输出重载
 * @details 使 enum class 可直接用于日志、测试断言等需要 << 运算符的场景。
 */
inline std::ostream& operator<<(std::ostream& os, GitError e) {
    os << error_message(e) << " (" << static_cast<int>(e) << ")";
    return os;
}

/**
 * @brief 将 GitError 映射为项目级 dswy::error_code
 * @details 便于跨模块调用方做通用错误处理。
 */
inline dswy::error_code to_dswy_error(GitError e) noexcept {
    switch (e) {
        case GitError::success: return dswy::error_code::success;
        case GitError::git_not_found: return dswy::error_code::not_found;
        case GitError::git_path_invalid:
        case GitError::invalid_argument: return dswy::error_code::invalid_argument;
        case GitError::process_start_failed:
        case GitError::process_io_failed:
        case GitError::nonzero_exit:
        case GitError::output_limit_exceeded: return dswy::error_code::io_error;
        case GitError::timeout: return dswy::error_code::timeout;
        case GitError::destination_exists: return dswy::error_code::already_exists;
        case GitError::not_a_repository: return dswy::error_code::not_found;
        case GitError::internal_error:
        default: return dswy::error_code::internal_error;
    }
}

} // namespace comm::git

// ==============================================================================
// 变量别名向后兼容区（旧函数名 to_mylib_error 内联转发到 to_dswy_error）
// ==============================================================================

namespace comm::git {

inline dswy::error_code to_mylib_error(GitError e) noexcept {
    return to_dswy_error(e);
}

} // namespace comm::git
