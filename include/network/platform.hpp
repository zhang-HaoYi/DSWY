/**
 * @file platform.hpp
 * @brief 平台抽象层
 *
 * 提供跨平台的网络API封装，支持Windows和Linux
 * - 套接字创建和管理
 * - 平台相关的错误处理
 * - 句柄管理
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名与依赖）
// ==============================================================================
#pragma once

#if defined(_WIN32) || defined(_WIN64)
    #ifndef WINSOCK_LEAN_AND_MEAN
        #define WINSOCK_LEAN_AND_MEAN
    #endif
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #ifndef _WINSOCKAPI_
        #define _WINSOCKAPI_
    #endif
#endif

#include "types.hpp"
#include "platform_error.hpp"
#include <memory>
#include <string>
#include <cstdint>
#include "../config.hpp"
// ==============================================================================
// 变量别名向后兼容区（DSWY_API / MYLIB_* 旧名统一由 network_compat.hpp 回写）
// ==============================================================================
#include "network_compat.hpp"

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================

// 平台检测宏
#if defined(_WIN32) || defined(_WIN64)
    #define NETWORK_PLATFORM_WINDOWS 1
#else
    #define NETWORK_PLATFORM_WINDOWS 0
#endif

// 平台相关类型定义
#if NETWORK_PLATFORM_WINDOWS
    #include <winsock2.h>
    #pragma comment(lib, "ws2_32.lib")
    typedef int socklen_t;
    typedef UINT_PTR socket_handle_type;
    #define SOCKET_INVALID static_cast<socket_handle_type>(~0)
#else
    #include <sys/socket.h>
    #include <netinet/in.h>
    #include <arpa/inet.h>
    #include <unistd.h>
    #include <fcntl.h>
    #include <errno.h>
    typedef int socket_handle_type;
    #define SOCKET_INVALID -1
#endif

namespace network {

/// 套接字句柄类型
typedef socket_handle_type handle_type;

namespace platform {

namespace detail {

// 网络初始化和清理
DSWY_API platform_result<void> init_network();
DSWY_API void cleanup_network();

// 套接字创建和管理
DSWY_API platform_result<socket_handle_type> create_socket(int domain, int type, int protocol);
DSWY_API platform_result<void> close_socket(socket_handle_type sock);

// 套接字选项设置
DSWY_API platform_result<void> set_non_blocking(socket_handle_type sock, bool enable);
DSWY_API platform_result<void> set_reuse_address(socket_handle_type sock, bool enable);
DSWY_API platform_result<void> set_reuse_port(socket_handle_type sock, bool enable);
DSWY_API platform_result<void> set_keep_alive(socket_handle_type sock, bool enable);
DSWY_API platform_result<void> set_send_timeout(socket_handle_type sock, uint32_t timeout_ms);
DSWY_API platform_result<void> set_recv_timeout(socket_handle_type sock, uint32_t timeout_ms);
DSWY_API platform_result<void> set_send_buffer_size(socket_handle_type sock, uint32_t size);
DSWY_API platform_result<void> set_recv_buffer_size(socket_handle_type sock, uint32_t size);

// 套接字操作
DSWY_API platform_result<void> bind_socket(socket_handle_type sock, const void* addr, size_t addr_len);
DSWY_API platform_result<void> listen_socket(socket_handle_type sock, int backlog);
DSWY_API platform_result<void> connect_socket(socket_handle_type sock, const void* addr, size_t addr_len);
DSWY_API platform_result<socket_handle_type> accept_socket(socket_handle_type sock, void* addr, size_t* addr_len);

// 数据传输（保持原始系统调用返回值，以便区分 0/正数/负数）
DSWY_API int send_socket(socket_handle_type sock, const char* data, size_t length);
DSWY_API int receive_socket(socket_handle_type sock, char* buffer, size_t buffer_size);
DSWY_API int send_to_socket(socket_handle_type sock, const void* dest, size_t dest_len, const char* data, size_t length);
DSWY_API int receive_from_socket(socket_handle_type sock, void* sender, size_t* sender_len, char* buffer, size_t buffer_size);

DSWY_API platform_result<void> shutdown_socket(socket_handle_type sock);

/**
 * @brief 套接字句柄删除器（用于智能指针）
 */
struct DSWY_API socket_handle_deleter {
    void operator()(socket_handle_type sock) const;
};

using unique_socket = std::unique_ptr<socket_handle_type, socket_handle_deleter>;

DSWY_API platform_result<void> get_last_error();
DSWY_API const char* error_to_string(int error_code);

}

}

DSWY_API int translate_error_code(int error_code);

}