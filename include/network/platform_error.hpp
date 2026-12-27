/**
 * @file platform_error.hpp
 * @brief network/platform 模块统一错误类型
 *
 * 定义 network::platform_error 领域错误枚举，并为其提供 ADL 可用的 error_message 重载，
 * 使 network/platform 子模块统一使用 dswy::result<T, network::platform_error> 作为返回值。
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名与依赖）
// ==============================================================================
#pragma once

#include <string>
#include "../dswy/result.hpp"
#include "../config.hpp"
// ==============================================================================
// 变量别名向后兼容区（DSWY_API / MYLIB_* 旧名统一由 network_compat.hpp 回写）
// ==============================================================================
#include "network_compat.hpp"

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================

namespace network {

/**
 * @brief network/platform 模块领域错误枚举
 *
 * 第一项必须为 success = 0，以符合 dswy::result<T, E> 的成功判定约定。
 */
enum class platform_error {
    success = 0,          // 成功
    not_initialized,      // 网络子系统未初始化
    already_initialized,  // 网络子系统已初始化
    socket_create_failed, // 套接字创建失败
    invalid_socket,       // 无效套接字句柄
    bind_failed,          // 绑定地址失败
    listen_failed,        // 监听失败
    connect_failed,       // 连接失败
    accept_failed,        // 接受连接失败
    send_failed,          // 发送失败
    receive_failed,       // 接收失败
    set_option_failed,    // 设置套接字选项失败
    close_failed,         // 关闭套接字失败
    shutdown_failed,      // 关闭套接字读写失败
    operation_not_supported, // 操作不支持
    address_in_use,       // 地址已被占用
    connection_refused,   // 连接被拒绝
    connection_reset,     // 连接被重置
    connection_timeout,   // 连接超时
    would_block,          // 操作将阻塞
    unknown_error         // 未知错误
};

/**
 * @brief network/platform 模块统一结果类型别名
 */
template<typename T>
using platform_result = dswy::result<T, platform_error>;

/**
 * @brief platform_error 的文字描述（ADL）
 *
 * 该重载位于 network 命名空间内，dswy::result 的 error_string() 会通过 ADL
 * 优先找到此函数，从而输出模块级精确错误描述。
 */
inline std::string error_message(platform_error e) {
    switch (e) {
        case platform_error::success:                return "成功";
        case platform_error::not_initialized:        return "网络子系统未初始化";
        case platform_error::already_initialized:    return "网络子系统已初始化";
        case platform_error::socket_create_failed:   return "套接字创建失败";
        case platform_error::invalid_socket:         return "无效套接字句柄";
        case platform_error::bind_failed:            return "绑定地址失败";
        case platform_error::listen_failed:          return "监听失败";
        case platform_error::connect_failed:         return "连接失败";
        case platform_error::accept_failed:          return "接受连接失败";
        case platform_error::send_failed:            return "发送失败";
        case platform_error::receive_failed:         return "接收失败";
        case platform_error::set_option_failed:      return "设置套接字选项失败";
        case platform_error::close_failed:           return "关闭套接字失败";
        case platform_error::shutdown_failed:        return "关闭套接字读写失败";
        case platform_error::operation_not_supported:return "操作不支持";
        case platform_error::address_in_use:         return "地址已被占用";
        case platform_error::connection_refused:     return "连接被拒绝";
        case platform_error::connection_reset:       return "连接被重置";
        case platform_error::connection_timeout:     return "连接超时";
        case platform_error::would_block:            return "操作将阻塞";
        case platform_error::unknown_error:
        default:                                     return "未知错误";
    }
}

/**
 * @brief 将 platform_error 映射到项目级 dswy::error_code
 *
 * 便于跨模块调用方做通用错误处理。
 */
inline dswy::error_code to_dswy_error(platform_error e) noexcept {
    switch (e) {
        case platform_error::success:                return dswy::error_code::success;
        case platform_error::not_initialized:
        case platform_error::already_initialized:    return dswy::error_code::not_initialized;
        case platform_error::invalid_socket:         return dswy::error_code::invalid_argument;
        case platform_error::socket_create_failed:
        case platform_error::bind_failed:
        case platform_error::listen_failed:
        case platform_error::connect_failed:
        case platform_error::accept_failed:
        case platform_error::send_failed:
        case platform_error::receive_failed:
        case platform_error::set_option_failed:
        case platform_error::close_failed:
        case platform_error::shutdown_failed:        return dswy::error_code::io_error;
        case platform_error::operation_not_supported:return dswy::error_code::unsupported;
        case platform_error::address_in_use:         return dswy::error_code::already_exists;
        case platform_error::connection_refused:
        case platform_error::connection_reset:
        case platform_error::would_block:            return dswy::error_code::unavailable;
        case platform_error::connection_timeout:     return dswy::error_code::timeout;
        default:                                     return dswy::error_code::unknown;
    }
}

} // namespace network

// ==============================================================================
// 变量别名向后兼容区（旧函数名 to_mylib_error 内联转发到 to_dswy_error）
// ==============================================================================

namespace network {

inline dswy::error_code to_mylib_error(platform_error e) noexcept {
    return to_dswy_error(e);
}

} // namespace network