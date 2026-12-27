/**
 * @file docker_error.hpp
 * @brief Docker IPC 子模块统一错误类型
 * @details 定义 docker_ipc 领域错误枚举，并提供 ADL 可用的 error_message 重载，
 *          使所有公共 API 统一使用 dswy::result<T, docker_error> 作为返回值。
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

namespace docker_ipc {

/**
 * @brief Docker IPC 模块领域错误枚举
 * @details 第一项必须为 success = 0，以符合 dswy::result<T, E> 的成功判定约定。
 */
enum class docker_error {
    success = 0,          ///< 成功
    not_available,        ///< Docker 可执行文件未找到
    daemon_not_running,   ///< Docker daemon 未运行
    invalid_command,      ///< 命令参数非法
    command_failed,       ///< Docker 命令返回非零退出码
    parse_failed,         ///< 输出解析失败
    exec_timeout,         ///< 命令执行超时
    unsupported_platform, ///< 当前平台不支持 Docker IPC（如 Windows 空桩）
    internal_error        ///< 内部错误
};

/**
 * @brief Docker IPC 模块统一结果类型别名
 */
template<typename T>
using docker_result = dswy::result<T, docker_error>;

/**
 * @brief docker_error 的中文描述（ADL）
 * @details 该重载位于 docker_ipc 命名空间内，dswy::result 的 error_string() 会通过 ADL
 *          优先找到此函数，从而输出模块级精确错误描述。
 */
inline std::string error_message(docker_error e) {
    switch (e) {
        case docker_error::success: return "成功";
        case docker_error::not_available: return "Docker 可执行文件未找到";
        case docker_error::daemon_not_running: return "Docker daemon 未运行";
        case docker_error::invalid_command: return "命令参数非法";
        case docker_error::command_failed: return "Docker 命令执行失败";
        case docker_error::parse_failed: return "输出解析失败";
        case docker_error::exec_timeout: return "命令执行超时";
        case docker_error::unsupported_platform: return "当前平台不支持 Docker IPC";
        case docker_error::internal_error: return "内部错误";
        default: return "未知 Docker IPC 错误";
    }
}

/**
 * @brief docker_error 的流输出重载
 * @details 使 enum class 可直接用于日志、测试断言等需要 << 运算符的场景。
 */
inline std::ostream& operator<<(std::ostream& os, docker_error e) {
    os << error_message(e) << " (" << static_cast<int>(e) << ")";
    return os;
}

/**
 * @brief 将 docker_error 映射为项目级 dswy::error_code
 * @details 便于跨模块调用方做通用错误处理。
 */
inline dswy::error_code to_dswy_error(docker_error e) noexcept {
    switch (e) {
        case docker_error::success: return dswy::error_code::success;
        case docker_error::not_available:
        case docker_error::daemon_not_running: return dswy::error_code::not_found;
        case docker_error::invalid_command: return dswy::error_code::invalid_argument;
        case docker_error::command_failed:
        case docker_error::parse_failed:
        case docker_error::exec_timeout: return dswy::error_code::io_error;
        case docker_error::unsupported_platform: return dswy::error_code::unsupported;
        case docker_error::internal_error:
        default: return dswy::error_code::internal_error;
    }
}

} // namespace docker_ipc

// ==============================================================================
// 变量别名向后兼容区（旧函数名 to_mylib_error 内联转发到 to_dswy_error）
// ==============================================================================

namespace docker_ipc {

inline dswy::error_code to_mylib_error(docker_error e) noexcept {
    return to_dswy_error(e);
}

} // namespace docker_ipc
