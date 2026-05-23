#include "mylib/network/platform.hpp"
#include <cstring>

namespace network {

socket_result::socket_result() : success(true), error_code(0) {}

socket_result::socket_result(bool ok, int code, const std::string& msg)
    : success(ok), error_code(code), error_message(msg) {}

socket_result socket_result::ok() { return socket_result(); }

socket_result socket_result::error(int code, const std::string& msg) {
    return socket_result(false, code, msg);
}

namespace platform {

network_init_result::network_init_result() : success(true), error_code(0) {}

network_init_result::network_init_result(bool ok, int code, const std::string& msg)
    : success(ok), error_code(code), message(msg) {}

network_init_result network_init_result::ok() { return network_init_result(); }

network_init_result network_init_result::error(int code, const std::string& msg) {
    return network_init_result(false, code, msg);
}

namespace detail {

network_init_result init_network() {
#if NETWORK_PLATFORM_WINDOWS
    WSADATA wsa_data;
    int result = WSAStartup(MAKEWORD(2, 2), &wsa_data);
    if (result != 0) {
        return network_init_result::error(result, "WSAStartup failed");
    }
    if (LOBYTE(wsa_data.wVersion) != 2 || HIBYTE(wsa_data.wVersion) != 2) {
        WSACleanup();
        return network_init_result::error(1, "Version 2.2 of Winsock is not available");
    }
    return network_init_result::ok();
#else
    return network_init_result::ok();
#endif
}

void cleanup_network() {
#if NETWORK_PLATFORM_WINDOWS
    WSACleanup();
#endif
}

socket_handle_type create_socket(int domain, int type, int protocol) {
#if NETWORK_PLATFORM_WINDOWS
    SOCKET sock = ::socket(domain, type, protocol);
    if (sock == INVALID_SOCKET) {
        return SOCKET_INVALID;
    }
    return static_cast<socket_handle_type>(sock);
#else
    int sock = ::socket(domain, type, protocol);
    if (sock < 0) {
        return SOCKET_INVALID;
    }
    return static_cast<socket_handle_type>(sock);
#endif
}

socket_result close_socket(socket_handle_type sock) {
    if (sock == SOCKET_INVALID) {
        return socket_result::ok();
    }
#if NETWORK_PLATFORM_WINDOWS
    int result = closesocket(static_cast<SOCKET>(sock));
#else
    int result = close(static_cast<int>(sock));
#endif
    if (result != 0) {
        return socket_result::error(errno, "Failed to close socket");
    }
    return socket_result::ok();
}

socket_result set_non_blocking(socket_handle_type sock, bool enable) {
#if NETWORK_PLATFORM_WINDOWS
    u_long mode = enable ? 1 : 0;
    if (ioctlsocket(static_cast<SOCKET>(sock), FIONBIO, &mode) != 0) {
        return socket_result::error(WSAGetLastError(), "Failed to set non-blocking mode");
    }
#else
    int flags = fcntl(static_cast<int>(sock), F_GETFL, 0);
    if (flags < 0) {
        return socket_result::error(errno, "Failed to get socket flags");
    }
    if (enable) {
        flags |= O_NONBLOCK;
    } else {
        flags &= ~O_NONBLOCK;
    }
    if (fcntl(static_cast<int>(sock), F_SETFL, flags) < 0) {
        return socket_result::error(errno, "Failed to set socket flags");
    }
#endif
    return socket_result::ok();
}

socket_result set_reuse_address(socket_handle_type sock, bool enable) {
    int optval = enable ? 1 : 0;
#if NETWORK_PLATFORM_WINDOWS
    if (setsockopt(static_cast<SOCKET>(sock), SOL_SOCKET, SO_REUSEADDR, (const char*)&optval, sizeof(optval)) != 0) {
        return socket_result::error(WSAGetLastError(), "Failed to set SO_REUSEADDR");
    }
#else
    if (setsockopt(static_cast<int>(sock), SOL_SOCKET, SO_REUSEADDR, &optval, sizeof(optval)) < 0) {
        return socket_result::error(errno, "Failed to set SO_REUSEADDR");
    }
#endif
    return socket_result::ok();
}

socket_result set_reuse_port([[maybe_unused]] socket_handle_type sock, [[maybe_unused]] bool enable) {
#if NETWORK_PLATFORM_WINDOWS
    return socket_result::ok();
#else
    int optval = enable ? 1 : 0;
    if (setsockopt(static_cast<int>(sock), SOL_SOCKET, SO_REUSEPORT, &optval, sizeof(optval)) < 0) {
        return socket_result::error(errno, "Failed to set SO_REUSEPORT");
    }
    return socket_result::ok();
#endif
}

socket_result set_keep_alive(socket_handle_type sock, bool enable) {
    int optval = enable ? 1 : 0;
#if NETWORK_PLATFORM_WINDOWS
    if (setsockopt(static_cast<SOCKET>(sock), SOL_SOCKET, SO_KEEPALIVE, (const char*)&optval, sizeof(optval)) != 0) {
        return socket_result::error(WSAGetLastError(), "Failed to set SO_KEEPALIVE");
    }
#else
    if (setsockopt(static_cast<int>(sock), SOL_SOCKET, SO_KEEPALIVE, &optval, sizeof(optval)) < 0) {
        return socket_result::error(errno, "Failed to set SO_KEEPALIVE");
    }
#endif
    return socket_result::ok();
}

socket_result set_send_timeout(socket_handle_type sock, uint32_t timeout_ms) {
#if NETWORK_PLATFORM_WINDOWS
    if (setsockopt(static_cast<SOCKET>(sock), SOL_SOCKET, SO_SNDTIMEO, (const char*)&timeout_ms, sizeof(timeout_ms)) != 0) {
        return socket_result::error(WSAGetLastError(), "Failed to set send timeout");
    }
#else
    struct timeval tv;
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    if (setsockopt(static_cast<int>(sock), SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) < 0) {
        return socket_result::error(errno, "Failed to set send timeout");
    }
#endif
    return socket_result::ok();
}

socket_result set_recv_timeout(socket_handle_type sock, uint32_t timeout_ms) {
#if NETWORK_PLATFORM_WINDOWS
    if (setsockopt(static_cast<SOCKET>(sock), SOL_SOCKET, SO_RCVTIMEO, (const char*)&timeout_ms, sizeof(timeout_ms)) != 0) {
        return socket_result::error(WSAGetLastError(), "Failed to set receive timeout");
    }
#else
    struct timeval tv;
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    if (setsockopt(static_cast<int>(sock), SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) < 0) {
        return socket_result::error(errno, "Failed to set receive timeout");
    }
#endif
    return socket_result::ok();
}

socket_result set_send_buffer_size(socket_handle_type sock, uint32_t size) {
#if NETWORK_PLATFORM_WINDOWS
    if (setsockopt(static_cast<SOCKET>(sock), SOL_SOCKET, SO_SNDBUF, (const char*)&size, sizeof(size)) != 0) {
        return socket_result::error(WSAGetLastError(), "Failed to set send buffer size");
    }
#else
    if (setsockopt(static_cast<int>(sock), SOL_SOCKET, SO_SNDBUF, &size, sizeof(size)) < 0) {
        return socket_result::error(errno, "Failed to set send buffer size");
    }
#endif
    return socket_result::ok();
}

socket_result set_recv_buffer_size(socket_handle_type sock, uint32_t size) {
#if NETWORK_PLATFORM_WINDOWS
    if (setsockopt(static_cast<SOCKET>(sock), SOL_SOCKET, SO_RCVBUF, (const char*)&size, sizeof(size)) != 0) {
        return socket_result::error(WSAGetLastError(), "Failed to set receive buffer size");
    }
#else
    if (setsockopt(static_cast<int>(sock), SOL_SOCKET, SO_RCVBUF, &size, sizeof(size)) < 0) {
        return socket_result::error(errno, "Failed to set receive buffer size");
    }
#endif
    return socket_result::ok();
}

socket_result bind_socket(socket_handle_type sock, const void* addr, size_t addr_len) {
#if NETWORK_PLATFORM_WINDOWS
    if (bind(static_cast<SOCKET>(sock), static_cast<const sockaddr*>(addr), static_cast<int>(addr_len)) != 0) {
        return socket_result::error(WSAGetLastError(), "Failed to bind socket");
    }
#else
    if (bind(static_cast<int>(sock), static_cast<const sockaddr*>(addr), addr_len) < 0) {
        return socket_result::error(errno, "Failed to bind socket");
    }
#endif
    return socket_result::ok();
}

socket_result listen_socket(socket_handle_type sock, int backlog) {
#if NETWORK_PLATFORM_WINDOWS
    if (listen(static_cast<SOCKET>(sock), backlog) != 0) {
        return socket_result::error(WSAGetLastError(), "Failed to listen on socket");
    }
#else
    if (listen(static_cast<int>(sock), backlog) < 0) {
        return socket_result::error(errno, "Failed to listen on socket");
    }
#endif
    return socket_result::ok();
}

socket_result connect_socket(socket_handle_type sock, const void* addr, size_t addr_len) {
#if NETWORK_PLATFORM_WINDOWS
    if (connect(static_cast<SOCKET>(sock), static_cast<const sockaddr*>(addr), static_cast<int>(addr_len)) != 0) {
        return socket_result::error(WSAGetLastError(), "Failed to connect socket");
    }
#else
    if (connect(static_cast<int>(sock), static_cast<const sockaddr*>(addr), addr_len) < 0) {
        return socket_result::error(errno, "Failed to connect socket");
    }
#endif
    return socket_result::ok();
}

socket_handle_type accept_socket(socket_handle_type sock, void* addr, size_t* addr_len) {
#if NETWORK_PLATFORM_WINDOWS
    int len = static_cast<int>(*addr_len);
    SOCKET client = accept(static_cast<SOCKET>(sock), static_cast<sockaddr*>(addr), &len);
    *addr_len = static_cast<size_t>(len);
    if (client == INVALID_SOCKET) {
        return SOCKET_INVALID;
    }
    return static_cast<socket_handle_type>(client);
#else
    int client = accept(static_cast<int>(sock), static_cast<sockaddr*>(addr), static_cast<socklen_t*>(addr_len));
    if (client < 0) {
        return SOCKET_INVALID;
    }
    return static_cast<socket_handle_type>(client);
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

int send_to_socket(socket_handle_type sock, const void* dest, size_t dest_len, const char* data, size_t length) {
#if NETWORK_PLATFORM_WINDOWS
    return sendto(static_cast<SOCKET>(sock), data, static_cast<int>(length), 0,
                  static_cast<const sockaddr*>(dest), static_cast<int>(dest_len));
#else
    return sendto(static_cast<int>(sock), data, length, 0,
                  static_cast<const sockaddr*>(dest), dest_len);
#endif
}

int receive_from_socket(socket_handle_type sock, void* sender, size_t* sender_len, char* buffer, size_t buffer_size) {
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

socket_result shutdown_socket(socket_handle_type sock) {
#if NETWORK_PLATFORM_WINDOWS
    if (shutdown(static_cast<SOCKET>(sock), SD_BOTH) != 0) {
        return socket_result::error(WSAGetLastError(), "Failed to shutdown socket");
    }
#else
    if (shutdown(static_cast<int>(sock), SHUT_RDWR) < 0) {
        return socket_result::error(errno, "Failed to shutdown socket");
    }
#endif
    return socket_result::ok();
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

socket_result get_last_error() {
#if NETWORK_PLATFORM_WINDOWS
    return socket_result::error(WSAGetLastError(), error_to_string(WSAGetLastError()));
#else
    return socket_result::error(errno, error_to_string(errno));
#endif
}

const char* error_to_string(int error_code) {
#if NETWORK_PLATFORM_WINDOWS
    static char buffer[256];
    FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                   NULL, error_code, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                   buffer, sizeof(buffer), NULL);
    return buffer;
#else
    return strerror(error_code);
#endif
}

}

int translate_error_code(int error_code) {
    return error_code;
}

}
}
