#include "network/platform.hpp"
#include <cstring>
#include <string>

namespace network {

socket_result::socket_result()
    : success(true)
    , error_code(0)
    , error_message()
    , result_(platform_result<void>::success()) {}

socket_result::socket_result(bool ok, int code, const std::string& msg)
    : success(ok)
    , error_code(code)
    , error_message(msg)
    , result_(ok ? platform_result<void>::success()
                 : platform_result<void>::failure(platform_error::unknown_error, msg)) {}

socket_result socket_result::ok() { return socket_result(); }

socket_result socket_result::error(int code, const std::string& msg) {
    return socket_result(false, code, msg);
}

namespace platform {

network_init_result::network_init_result()
    : success(true)
    , error_code(0)
    , message()
    , result_(platform_result<void>::success()) {}

network_init_result::network_init_result(bool ok, int code, const std::string& msg)
    : success(ok)
    , error_code(code)
    , message(msg)
    , result_(ok ? platform_result<void>::success()
                 : platform_result<void>::failure(platform_error::unknown_error, msg)) {}

network_init_result::network_init_result(const platform_result<void>& result)
    : success(result.ok())
    , error_code(success ? 0 : static_cast<int>(result.error()))
    , message(result.error_string())
    , result_(result) {}

network_init_result network_init_result::ok() { return network_init_result(); }

network_init_result network_init_result::error(int code, const std::string& msg) {
    return network_init_result(false, code, msg);
}

namespace detail {

/**
 * @brief 将平台最近一次错误码映射为 platform_error
 * @param err 错误码；Windows 下为 WSA 错误码，Linux 下为 errno；
 *            传入负值时表示自动获取当前错误码
 */
platform_error map_last_error(int err = -1) {
#if NETWORK_PLATFORM_WINDOWS
    if (err < 0) {
        err = WSAGetLastError();
    }
    switch (err) {
        case WSANOTINITIALISED: return platform_error::not_initialized;
        case WSAEADDRINUSE:     return platform_error::address_in_use;
        case WSAECONNREFUSED:   return platform_error::connection_refused;
        case WSAECONNRESET:     return platform_error::connection_reset;
        case WSAETIMEDOUT:      return platform_error::connection_timeout;
        case WSAEWOULDBLOCK:    return platform_error::would_block;
        case WSAEOPNOTSUPP:     return platform_error::operation_not_supported;
        default:                return platform_error::unknown_error;
    }
#else
    if (err < 0) {
        err = errno;
    }
    switch (err) {
        case EBADF:
        case ENOTSOCK:          return platform_error::invalid_socket;
        case EADDRINUSE:        return platform_error::address_in_use;
        case ECONNREFUSED:      return platform_error::connection_refused;
        case ECONNRESET:        return platform_error::connection_reset;
        case ETIMEDOUT:         return platform_error::connection_timeout;
        case EAGAIN:
#if EAGAIN != EWOULDBLOCK
        case EWOULDBLOCK:
#endif
            return platform_error::would_block;
        case EOPNOTSUPP:
        case ENOTSUP:           return platform_error::operation_not_supported;
        default:                return platform_error::unknown_error;
    }
#endif
}

platform_result<void> init_network() {
#if NETWORK_PLATFORM_WINDOWS
    WSADATA wsa_data;
    int result = WSAStartup(MAKEWORD(2, 2), &wsa_data);
    if (result != 0) {
        return platform_result<void>::failure(
            map_last_error(result),
            std::string("WSAStartup 失败: ") + error_to_string(result));
    }
    if (LOBYTE(wsa_data.wVersion) != 2 || HIBYTE(wsa_data.wVersion) != 2) {
        WSACleanup();
        return platform_result<void>::failure(
            platform_error::unknown_error,
            "请求的 Winsock 2.2 版本不可用");
    }
    return platform_result<void>::success();
#else
    return platform_result<void>::success();
#endif
}

void cleanup_network() {
#if NETWORK_PLATFORM_WINDOWS
    WSACleanup();
#endif
}

platform_result<socket_handle_type> create_socket(int domain, int type, int protocol) {
#if NETWORK_PLATFORM_WINDOWS
    SOCKET sock = ::socket(domain, type, protocol);
    if (sock == INVALID_SOCKET) {
        int err = WSAGetLastError();
        return platform_result<socket_handle_type>::failure(
            platform_error::socket_create_failed,
            std::string("创建套接字失败: ") + error_to_string(err));
    }
    return platform_result<socket_handle_type>::success(static_cast<socket_handle_type>(sock));
#else
    int sock = ::socket(domain, type, protocol);
    if (sock < 0) {
        return platform_result<socket_handle_type>::failure(
            platform_error::socket_create_failed,
            std::string("创建套接字失败: ") + error_to_string(errno));
    }
    return platform_result<socket_handle_type>::success(static_cast<socket_handle_type>(sock));
#endif
}

platform_result<void> close_socket(socket_handle_type sock) {
    if (sock == SOCKET_INVALID) {
        return platform_result<void>::success();
    }
#if NETWORK_PLATFORM_WINDOWS
    int result = closesocket(static_cast<SOCKET>(sock));
    int err = WSAGetLastError();
#else
    int result = close(static_cast<int>(sock));
    int err = errno;
#endif
    if (result != 0) {
        return platform_result<void>::failure(
            platform_error::close_failed,
            std::string("关闭套接字失败: ") + error_to_string(err));
    }
    return platform_result<void>::success();
}

platform_result<void> set_non_blocking(socket_handle_type sock, bool enable) {
    if (sock == SOCKET_INVALID) {
        return platform_result<void>::failure(platform_error::invalid_socket, "无效套接字句柄");
    }
#if NETWORK_PLATFORM_WINDOWS
    u_long mode = enable ? 1 : 0;
    if (ioctlsocket(static_cast<SOCKET>(sock), FIONBIO, &mode) != 0) {
        int err = WSAGetLastError();
        return platform_result<void>::failure(
            platform_error::set_option_failed,
            std::string("设置非阻塞模式失败: ") + error_to_string(err));
    }
#else
    int flags = fcntl(static_cast<int>(sock), F_GETFL, 0);
    if (flags < 0) {
        return platform_result<void>::failure(
            platform_error::set_option_failed,
            std::string("获取套接字标志失败: ") + error_to_string(errno));
    }
    if (enable) {
        flags |= O_NONBLOCK;
    } else {
        flags &= ~O_NONBLOCK;
    }
    if (fcntl(static_cast<int>(sock), F_SETFL, flags) < 0) {
        return platform_result<void>::failure(
            platform_error::set_option_failed,
            std::string("设置非阻塞模式失败: ") + error_to_string(errno));
    }
#endif
    return platform_result<void>::success();
}

platform_result<void> set_reuse_address(socket_handle_type sock, bool enable) {
    if (sock == SOCKET_INVALID) {
        return platform_result<void>::failure(platform_error::invalid_socket, "无效套接字句柄");
    }
    int optval = enable ? 1 : 0;
#if NETWORK_PLATFORM_WINDOWS
    if (setsockopt(static_cast<SOCKET>(sock), SOL_SOCKET, SO_REUSEADDR,
                   (const char*)&optval, sizeof(optval)) != 0) {
        int err = WSAGetLastError();
        return platform_result<void>::failure(
            platform_error::set_option_failed,
            std::string("设置 SO_REUSEADDR 失败: ") + error_to_string(err));
    }
#else
    if (setsockopt(static_cast<int>(sock), SOL_SOCKET, SO_REUSEADDR,
                   &optval, sizeof(optval)) < 0) {
        return platform_result<void>::failure(
            platform_error::set_option_failed,
            std::string("设置 SO_REUSEADDR 失败: ") + error_to_string(errno));
    }
#endif
    return platform_result<void>::success();
}

platform_result<void> set_reuse_port([[maybe_unused]] socket_handle_type sock,
                                     [[maybe_unused]] bool enable) {
#if NETWORK_PLATFORM_WINDOWS
    // Windows 不支持 SO_REUSEPORT，保持原有行为直接返回成功
    return platform_result<void>::success();
#else
    if (sock == SOCKET_INVALID) {
        return platform_result<void>::failure(platform_error::invalid_socket, "无效套接字句柄");
    }
    int optval = enable ? 1 : 0;
    if (setsockopt(static_cast<int>(sock), SOL_SOCKET, SO_REUSEPORT,
                   &optval, sizeof(optval)) < 0) {
        return platform_result<void>::failure(
            platform_error::set_option_failed,
            std::string("设置 SO_REUSEPORT 失败: ") + error_to_string(errno));
    }
    return platform_result<void>::success();
#endif
}

platform_result<void> set_keep_alive(socket_handle_type sock, bool enable) {
    if (sock == SOCKET_INVALID) {
        return platform_result<void>::failure(platform_error::invalid_socket, "无效套接字句柄");
    }
    int optval = enable ? 1 : 0;
#if NETWORK_PLATFORM_WINDOWS
    if (setsockopt(static_cast<SOCKET>(sock), SOL_SOCKET, SO_KEEPALIVE,
                   (const char*)&optval, sizeof(optval)) != 0) {
        int err = WSAGetLastError();
        return platform_result<void>::failure(
            platform_error::set_option_failed,
            std::string("设置 SO_KEEPALIVE 失败: ") + error_to_string(err));
    }
#else
    if (setsockopt(static_cast<int>(sock), SOL_SOCKET, SO_KEEPALIVE,
                   &optval, sizeof(optval)) < 0) {
        return platform_result<void>::failure(
            platform_error::set_option_failed,
            std::string("设置 SO_KEEPALIVE 失败: ") + error_to_string(errno));
    }
#endif
    return platform_result<void>::success();
}

platform_result<void> set_send_timeout(socket_handle_type sock, uint32_t timeout_ms) {
    if (sock == SOCKET_INVALID) {
        return platform_result<void>::failure(platform_error::invalid_socket, "无效套接字句柄");
    }
#if NETWORK_PLATFORM_WINDOWS
    if (setsockopt(static_cast<SOCKET>(sock), SOL_SOCKET, SO_SNDTIMEO,
                   (const char*)&timeout_ms, sizeof(timeout_ms)) != 0) {
        int err = WSAGetLastError();
        return platform_result<void>::failure(
            platform_error::set_option_failed,
            std::string("设置发送超时失败: ") + error_to_string(err));
    }
#else
    struct timeval tv;
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    if (setsockopt(static_cast<int>(sock), SOL_SOCKET, SO_SNDTIMEO,
                   &tv, sizeof(tv)) < 0) {
        return platform_result<void>::failure(
            platform_error::set_option_failed,
            std::string("设置发送超时失败: ") + error_to_string(errno));
    }
#endif
    return platform_result<void>::success();
}

platform_result<void> set_recv_timeout(socket_handle_type sock, uint32_t timeout_ms) {
    if (sock == SOCKET_INVALID) {
        return platform_result<void>::failure(platform_error::invalid_socket, "无效套接字句柄");
    }
#if NETWORK_PLATFORM_WINDOWS
    if (setsockopt(static_cast<SOCKET>(sock), SOL_SOCKET, SO_RCVTIMEO,
                   (const char*)&timeout_ms, sizeof(timeout_ms)) != 0) {
        int err = WSAGetLastError();
        return platform_result<void>::failure(
            platform_error::set_option_failed,
            std::string("设置接收超时失败: ") + error_to_string(err));
    }
#else
    struct timeval tv;
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    if (setsockopt(static_cast<int>(sock), SOL_SOCKET, SO_RCVTIMEO,
                   &tv, sizeof(tv)) < 0) {
        return platform_result<void>::failure(
            platform_error::set_option_failed,
            std::string("设置接收超时失败: ") + error_to_string(errno));
    }
#endif
    return platform_result<void>::success();
}

platform_result<void> set_send_buffer_size(socket_handle_type sock, uint32_t size) {
    if (sock == SOCKET_INVALID) {
        return platform_result<void>::failure(platform_error::invalid_socket, "无效套接字句柄");
    }
#if NETWORK_PLATFORM_WINDOWS
    if (setsockopt(static_cast<SOCKET>(sock), SOL_SOCKET, SO_SNDBUF,
                   (const char*)&size, sizeof(size)) != 0) {
        int err = WSAGetLastError();
        return platform_result<void>::failure(
            platform_error::set_option_failed,
            std::string("设置发送缓冲区大小失败: ") + error_to_string(err));
    }
#else
    if (setsockopt(static_cast<int>(sock), SOL_SOCKET, SO_SNDBUF,
                   &size, sizeof(size)) < 0) {
        return platform_result<void>::failure(
            platform_error::set_option_failed,
            std::string("设置发送缓冲区大小失败: ") + error_to_string(errno));
    }
#endif
    return platform_result<void>::success();
}

platform_result<void> set_recv_buffer_size(socket_handle_type sock, uint32_t size) {
    if (sock == SOCKET_INVALID) {
        return platform_result<void>::failure(platform_error::invalid_socket, "无效套接字句柄");
    }
#if NETWORK_PLATFORM_WINDOWS
    if (setsockopt(static_cast<SOCKET>(sock), SOL_SOCKET, SO_RCVBUF,
                   (const char*)&size, sizeof(size)) != 0) {
        int err = WSAGetLastError();
        return platform_result<void>::failure(
            platform_error::set_option_failed,
            std::string("设置接收缓冲区大小失败: ") + error_to_string(err));
    }
#else
    if (setsockopt(static_cast<int>(sock), SOL_SOCKET, SO_RCVBUF,
                   &size, sizeof(size)) < 0) {
        return platform_result<void>::failure(
            platform_error::set_option_failed,
            std::string("设置接收缓冲区大小失败: ") + error_to_string(errno));
    }
#endif
    return platform_result<void>::success();
}

platform_result<void> bind_socket(socket_handle_type sock, const void* addr, size_t addr_len) {
    if (sock == SOCKET_INVALID) {
        return platform_result<void>::failure(platform_error::invalid_socket, "无效套接字句柄");
    }
#if NETWORK_PLATFORM_WINDOWS
    if (bind(static_cast<SOCKET>(sock), static_cast<const sockaddr*>(addr),
             static_cast<int>(addr_len)) != 0) {
        return platform_result<void>::failure(
            map_last_error(),
            std::string("绑定套接字失败: ") + error_to_string(WSAGetLastError()));
    }
#else
    if (bind(static_cast<int>(sock), static_cast<const sockaddr*>(addr), addr_len) < 0) {
        return platform_result<void>::failure(
            map_last_error(),
            std::string("绑定套接字失败: ") + error_to_string(errno));
    }
#endif
    return platform_result<void>::success();
}

platform_result<void> listen_socket(socket_handle_type sock, int backlog) {
    if (sock == SOCKET_INVALID) {
        return platform_result<void>::failure(platform_error::invalid_socket, "无效套接字句柄");
    }
#if NETWORK_PLATFORM_WINDOWS
    if (listen(static_cast<SOCKET>(sock), backlog) != 0) {
        return platform_result<void>::failure(
            platform_error::listen_failed,
            std::string("监听套接字失败: ") + error_to_string(WSAGetLastError()));
    }
#else
    if (listen(static_cast<int>(sock), backlog) < 0) {
        return platform_result<void>::failure(
            platform_error::listen_failed,
            std::string("监听套接字失败: ") + error_to_string(errno));
    }
#endif
    return platform_result<void>::success();
}

platform_result<void> connect_socket(socket_handle_type sock, const void* addr, size_t addr_len) {
    if (sock == SOCKET_INVALID) {
        return platform_result<void>::failure(platform_error::invalid_socket, "无效套接字句柄");
    }
#if NETWORK_PLATFORM_WINDOWS
    if (connect(static_cast<SOCKET>(sock), static_cast<const sockaddr*>(addr),
                static_cast<int>(addr_len)) != 0) {
        return platform_result<void>::failure(
            map_last_error(),
            std::string("连接套接字失败: ") + error_to_string(WSAGetLastError()));
    }
#else
    if (connect(static_cast<int>(sock), static_cast<const sockaddr*>(addr), addr_len) < 0) {
        return platform_result<void>::failure(
            map_last_error(),
            std::string("连接套接字失败: ") + error_to_string(errno));
    }
#endif
    return platform_result<void>::success();
}

platform_result<socket_handle_type> accept_socket(socket_handle_type sock, void* addr,
                                                  size_t* addr_len) {
    if (sock == SOCKET_INVALID) {
        return platform_result<socket_handle_type>::failure(platform_error::invalid_socket,
                                                            "无效套接字句柄");
    }
#if NETWORK_PLATFORM_WINDOWS
    int len = static_cast<int>(*addr_len);
    SOCKET client = accept(static_cast<SOCKET>(sock), static_cast<sockaddr*>(addr), &len);
    *addr_len = static_cast<size_t>(len);
    if (client == INVALID_SOCKET) {
        return platform_result<socket_handle_type>::failure(
            map_last_error(),
            std::string("接受连接失败: ") + error_to_string(WSAGetLastError()));
    }
    return platform_result<socket_handle_type>::success(
        static_cast<socket_handle_type>(client));
#else
    int client = accept(static_cast<int>(sock), static_cast<sockaddr*>(addr),
                        static_cast<socklen_t*>(addr_len));
    if (client < 0) {
        return platform_result<socket_handle_type>::failure(
            map_last_error(),
            std::string("接受连接失败: ") + error_to_string(errno));
    }
    return platform_result<socket_handle_type>::success(
        static_cast<socket_handle_type>(client));
#endif
}

int send_socket(socket_handle_type sock, const char* data, size_t length) {
#if NETWORK_PLATFORM_WINDOWS
    return send(static_cast<SOCKET>(sock), data, static_cast<int>(length), 0);
#else
    return send(static_cast<int>(sock), data, length, 0);
#endif
}

int receive_socket(socket_handle_type sock, char* buffer, size_t buffer_size) {
#if NETWORK_PLATFORM_WINDOWS
    return recv(static_cast<SOCKET>(sock), buffer, static_cast<int>(buffer_size), 0);
#else
    return recv(static_cast<int>(sock), buffer, buffer_size, 0);
#endif
}

int send_to_socket(socket_handle_type sock, const void* dest, size_t dest_len,
                   const char* data, size_t length) {
#if NETWORK_PLATFORM_WINDOWS
    return sendto(static_cast<SOCKET>(sock), data, static_cast<int>(length), 0,
                  static_cast<const sockaddr*>(dest), static_cast<int>(dest_len));
#else
    return sendto(static_cast<int>(sock), data, length, 0,
                  static_cast<const sockaddr*>(dest), dest_len);
#endif
}

int receive_from_socket(socket_handle_type sock, void* sender, size_t* sender_len,
                        char* buffer, size_t buffer_size) {
#if NETWORK_PLATFORM_WINDOWS
    int len = static_cast<int>(*sender_len);
    int result = recvfrom(static_cast<SOCKET>(sock), buffer, static_cast<int>(buffer_size), 0,
                          static_cast<sockaddr*>(sender), &len);
    *sender_len = static_cast<size_t>(len);
    return result;
#else
    return recvfrom(static_cast<int>(sock), buffer, buffer_size, 0,
                    static_cast<sockaddr*>(sender), static_cast<socklen_t*>(sender_len));
#endif
}

platform_result<void> shutdown_socket(socket_handle_type sock) {
    if (sock == SOCKET_INVALID) {
        return platform_result<void>::failure(platform_error::invalid_socket, "无效套接字句柄");
    }
#if NETWORK_PLATFORM_WINDOWS
    if (shutdown(static_cast<SOCKET>(sock), SD_BOTH) != 0) {
        return platform_result<void>::failure(
            platform_error::shutdown_failed,
            std::string("关闭套接字读写失败: ") + error_to_string(WSAGetLastError()));
    }
#else
    if (shutdown(static_cast<int>(sock), SHUT_RDWR) < 0) {
        return platform_result<void>::failure(
            platform_error::shutdown_failed,
            std::string("关闭套接字读写失败: ") + error_to_string(errno));
    }
#endif
    return platform_result<void>::success();
}

void socket_handle_deleter::operator()(socket_handle_type sock) const {
    if (sock != SOCKET_INVALID) {
#if NETWORK_PLATFORM_WINDOWS
        closesocket(static_cast<SOCKET>(sock));
#else
        close(static_cast<int>(sock));
#endif
    }
}

platform_result<void> get_last_error() {
#if NETWORK_PLATFORM_WINDOWS
    int err = WSAGetLastError();
    return platform_result<void>::failure(
        map_last_error(err),
        error_to_string(err));
#else
    int err = errno;
    return platform_result<void>::failure(
        map_last_error(err),
        error_to_string(err));
#endif
}

const char* error_to_string(int error_code) {
#if NETWORK_PLATFORM_WINDOWS
    static char buffer[256];
    // 使用英语错误消息避免中文编码问题
    FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                   NULL, error_code, MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US),
                   buffer, sizeof(buffer), NULL);
    // 如果英语消息获取失败，尝试默认语言
    if (buffer[0] == '\0') {
        FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                       NULL, error_code, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                       buffer, sizeof(buffer), NULL);
    }
    // 移除尾部的换行符
    size_t len = strlen(buffer);
    while (len > 0 && (buffer[len-1] == '\r' || buffer[len-1] == '\n')) {
        buffer[--len] = '\0';
    }
    return buffer;
#else
    return strerror(error_code);
#endif
}

}
}

int translate_error_code(int error_code) {
    return error_code;
}

}
