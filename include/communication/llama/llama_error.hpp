/**
 * @file llama_error.hpp
 * @brief llama 子模块统一错误类型
 * @details 定义 comm::llama 领域错误枚举，并提供 ADL 可用的 error_message 重载，
 *          使本模块公共 API 统一使用 dswy::result<T, LlamaError> 作为返回值。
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

namespace comm::llama {

/**
 * @brief llama 子模块领域错误枚举
 * @details 第一项必须为 success = 0，以符合 dswy::result<T, E> 的成功判定约定。
 */
enum class LlamaError {
    success = 0,           ///< 成功
    invalid_argument,      ///< 参数非法（空可执行路径、端口越界、空请求路径、空 prompt 等）
    not_found,             ///< 目标不存在（JSON 字段缺失等）
    executable_not_found,  ///< 可执行文件不存在
    process_start_failed,  ///< 子进程创建失败
    process_not_running,   ///< 等待就绪期间子进程已退出
    invalid_state,         ///< 当前状态不允许该操作（重复启动、未启动即停止）
    timeout,               ///< 超时（就绪轮询、停机等待、单次请求读写）
    connection_failed,     ///< TCP 连接建立失败（服务未监听/拒绝/地址不可达）
    request_failed,        ///< 连接建立后的发送/接收失败或响应不完整
    parse_error,           ///< HTTP 响应行、头部或 JSON 字段解析失败
    http_error,            ///< HTTP 返回非 2xx（高层接口要求成功时）
    internal_error         ///< 内部错误（强停后进程仍存活等）
};

/**
 * @brief llama 子模块统一结果类型别名
 */
template<typename T>
using llama_result = dswy::result<T, LlamaError>;

/**
 * @brief LlamaError 的中文描述（ADL）
 * @details 该重载位于 comm::llama 命名空间内，dswy::result 的 error_string()
 *          通过 ADL 优先找到此函数，输出模块级精确错误描述。
 */
inline std::string error_message(LlamaError e) {
    switch (e) {
        case LlamaError::success: return "成功";
        case LlamaError::invalid_argument: return "参数非法";
        case LlamaError::not_found: return "目标不存在";
        case LlamaError::executable_not_found: return "可执行文件不存在";
        case LlamaError::process_start_failed: return "子进程创建失败";
        case LlamaError::process_not_running: return "子进程已退出";
        case LlamaError::invalid_state: return "当前状态不允许该操作";
        case LlamaError::timeout: return "操作超时";
        case LlamaError::connection_failed: return "连接失败";
        case LlamaError::request_failed: return "请求收发失败";
        case LlamaError::parse_error: return "解析失败";
        case LlamaError::http_error: return "HTTP 错误响应";
        case LlamaError::internal_error: return "内部错误";
        default: return "未知 llama 错误";
    }
}

/**
 * @brief LlamaError 的流输出重载
 * @details 使 enum class 可直接用于日志、测试断言等需要 << 运算符的场景。
 */
inline std::ostream& operator<<(std::ostream& os, LlamaError e) {
    os << error_message(e) << " (" << static_cast<int>(e) << ")";
    return os;
}

/**
 * @brief 将 LlamaError 映射为项目级 dswy::error_code
 * @details 便于跨模块调用方做通用错误处理。
 */
inline dswy::error_code to_dswy_error(LlamaError e) noexcept {
    switch (e) {
        case LlamaError::success: return dswy::error_code::success;
        case LlamaError::not_found:
        case LlamaError::executable_not_found: return dswy::error_code::not_found;
        case LlamaError::invalid_argument: return dswy::error_code::invalid_argument;
        case LlamaError::process_start_failed:
        case LlamaError::request_failed:
        case LlamaError::parse_error:
        case LlamaError::http_error: return dswy::error_code::io_error;
        case LlamaError::process_not_running: return dswy::error_code::unavailable;
        case LlamaError::invalid_state: return dswy::error_code::unavailable;
        case LlamaError::timeout: return dswy::error_code::timeout;
        case LlamaError::connection_failed: return dswy::error_code::io_error;
        case LlamaError::internal_error:
        default: return dswy::error_code::internal_error;
    }
}

} // namespace comm::llama

// ==============================================================================
// 变量别名向后兼容区（旧函数名 to_mylib_error 内联转发到 to_dswy_error）
// ==============================================================================

namespace comm::llama {

inline dswy::error_code to_mylib_error(LlamaError e) noexcept {
    return to_dswy_error(e);
}

} // namespace comm::llama
