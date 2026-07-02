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

/**
 * @brief 套接字操作结果
 */
struct socket_result {
    bool success;           ///< 是否成功
    int error_code;         ///< 错误代码
    std::string error_message; ///< 错误消息

    socket_result();
    socket_result(bool ok, int code, const std::string& msg);

    static socket_result ok();
    static socket_result error(int code, const std::string& msg);
};

namespace platform {

/**
 * @brief 网络初始化结果
 */
struct network_init_result {
    bool success;
    int error_code;
    std::string message;

    network_init_result();
    network_init_result(bool ok, int code, const std::string& msg);

    static network_init_result ok();
    static network_init_result error(int code, const std::string& msg);
};

namespace detail {

// 网络初始化和清理
MYLIB_API network_init_result init_network();
MYLIB_API void cleanup_network();

// 套接字创建和管理
MYLIB_API socket_handle_type create_socket(int domain, int type, int protocol);
MYLIB_API socket_result close_socket(socket_handle_type sock);

// 套接字选项设置
MYLIB_API socket_result set_non_blocking(socket_handle_type sock, bool enable);
MYLIB_API socket_result set_reuse_address(socket_handle_type sock, bool enable);
MYLIB_API socket_result set_reuse_port(socket_handle_type sock, bool enable);
MYLIB_API socket_result set_keep_alive(socket_handle_type sock, bool enable);
MYLIB_API socket_result set_send_timeout(socket_handle_type sock, uint32_t timeout_ms);
MYLIB_API socket_result set_recv_timeout(socket_handle_type sock, uint32_t timeout_ms);
MYLIB_API socket_result set_send_buffer_size(socket_handle_type sock, uint32_t size);
MYLIB_API socket_result set_recv_buffer_size(socket_handle_type sock, uint32_t size);

// 套接字操作
MYLIB_API socket_result bind_socket(socket_handle_type sock, const void* addr, size_t addr_len);
MYLIB_API socket_result listen_socket(socket_handle_type sock, int backlog);
MYLIB_API socket_result connect_socket(socket_handle_type sock, const void* addr, size_t addr_len);
MYLIB_API socket_handle_type accept_socket(socket_handle_type sock, void* addr, size_t* addr_len);

// 数据传输
MYLIB_API int send_socket(socket_handle_type sock, const char* data, size_t length);
MYLIB_API int receive_socket(socket_handle_type sock, char* buffer, size_t buffer_size);
MYLIB_API int send_to_socket(socket_handle_type sock, const void* dest, size_t dest_len, const char* data, size_t length);
MYLIB_API int receive_from_socket(socket_handle_type sock, void* sender, size_t* sender_len, char* buffer, size_t buffer_size);

MYLIB_API socket_result shutdown_socket(socket_handle_type sock);

/**
 * @brief 套接字句柄删除器（用于智能指针）
 */
struct socket_handle_deleter {
    void operator()(socket_handle_type sock) const;
};

using unique_socket = std::unique_ptr<socket_handle_type, socket_handle_deleter>;

MYLIB_API socket_result get_last_error();
MYLIB_API const char* error_to_string(int error_code);

}

}

MYLIB_API int translate_error_code(int error_code);

}
