/**
 * @file platform.hpp
 * @brief 平台抽象层
 *
 * 提供跨平台的网络API封装，支持Windows和Linux
 * - 套接字创建和管理
 * - 平台相关的错误处理
 * - 句柄管理
 */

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
#include "config.hpp"
#include "platform_error.hpp"

// 平台检测宏
#if defined(_WIN32) || defined(_WIN64)
    #define NETWORK_PLATFORM_WINDOWS 1
#else
    #define NETWORK_PLATFORM_WINDOWS 0
#endif

#include <memory>
#include <string>
#include <cstdint>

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
MYLIB_API platform_result<void> init_network();
MYLIB_API void cleanup_network();

// 套接字创建和管理
MYLIB_API platform_result<socket_handle_type> create_socket(int domain, int type, int protocol);
MYLIB_API platform_result<void> close_socket(socket_handle_type sock);

// 套接字选项设置
MYLIB_API platform_result<void> set_non_blocking(socket_handle_type sock, bool enable);
MYLIB_API platform_result<void> set_reuse_address(socket_handle_type sock, bool enable);
MYLIB_API platform_result<void> set_reuse_port(socket_handle_type sock, bool enable);
MYLIB_API platform_result<void> set_keep_alive(socket_handle_type sock, bool enable);
MYLIB_API platform_result<void> set_send_timeout(socket_handle_type sock, uint32_t timeout_ms);
MYLIB_API platform_result<void> set_recv_timeout(socket_handle_type sock, uint32_t timeout_ms);
MYLIB_API platform_result<void> set_send_buffer_size(socket_handle_type sock, uint32_t size);
MYLIB_API platform_result<void> set_recv_buffer_size(socket_handle_type sock, uint32_t size);

// 套接字操作
MYLIB_API platform_result<void> bind_socket(socket_handle_type sock, const void* addr, size_t addr_len);
MYLIB_API platform_result<void> listen_socket(socket_handle_type sock, int backlog);
MYLIB_API platform_result<void> connect_socket(socket_handle_type sock, const void* addr, size_t addr_len);
MYLIB_API platform_result<socket_handle_type> accept_socket(socket_handle_type sock, void* addr, size_t* addr_len);

// 数据传输（保持原始系统调用返回值，以便区分 0/正数/负数）
MYLIB_API int send_socket(socket_handle_type sock, const char* data, size_t length);
MYLIB_API int receive_socket(socket_handle_type sock, char* buffer, size_t buffer_size);
MYLIB_API int send_to_socket(socket_handle_type sock, const void* dest, size_t dest_len, const char* data, size_t length);
MYLIB_API int receive_from_socket(socket_handle_type sock, void* sender, size_t* sender_len, char* buffer, size_t buffer_size);

MYLIB_API platform_result<void> shutdown_socket(socket_handle_type sock);

/**
 * @brief 套接字句柄删除器（用于智能指针）
 */
struct socket_handle_deleter {
    void operator()(socket_handle_type sock) const;
};

using unique_socket = std::unique_ptr<socket_handle_type, socket_handle_deleter>;

MYLIB_API platform_result<void> get_last_error();
MYLIB_API const char* error_to_string(int error_code);

}

}

MYLIB_API int translate_error_code(int error_code);

}
