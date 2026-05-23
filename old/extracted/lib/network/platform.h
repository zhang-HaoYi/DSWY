#pragma once

#if defined(_WIN32) || defined(_WIN64)
    #ifndef WINSOCK_LEAN_AND_MEAN
        #define WINSOCK_LEAN_AND_MEAN
    #endif
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
#endif

#include "types.h"

#if defined(_WIN32) || defined(_WIN64)
    #define NETWORK_PLATFORM_WINDOWS 1
#else
    #define NETWORK_PLATFORM_WINDOWS 0
#endif

#include <memory>
#include <string>
#include <cstdint>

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

typedef socket_handle_type handle_type;

struct socket_result {
    bool success;
    int error_code;
    std::string error_message;

    socket_result() : success(true), error_code(0) {}
    socket_result(bool ok, int code, const std::string& msg)
        : success(ok), error_code(code), error_message(msg) {}

    static socket_result ok() { return socket_result(); }
    static socket_result error(int code, const std::string& msg) {
        return socket_result(false, code, msg);
    }
};

namespace platform {

struct network_init_result {
    bool success;
    int error_code;
    std::string message;

    network_init_result() : success(true), error_code(0) {}
    network_init_result(bool ok, int code, const std::string& msg)
        : success(ok), error_code(code), message(msg) {}

    static network_init_result ok() { return network_init_result(); }
    static network_init_result error(int code, const std::string& msg) {
        return network_init_result(false, code, msg);
    }
};

namespace detail {

network_init_result init_network();
void cleanup_network();

socket_handle_type create_socket(int domain, int type, int protocol);
socket_result close_socket(socket_handle_type sock);
socket_result set_non_blocking(socket_handle_type sock, bool enable);
socket_result set_reuse_address(socket_handle_type sock, bool enable);
socket_result set_reuse_port(socket_handle_type sock, bool enable);
socket_result set_keep_alive(socket_handle_type sock, bool enable);
socket_result set_send_timeout(socket_handle_type sock, uint32_t timeout_ms);
socket_result set_recv_timeout(socket_handle_type sock, uint32_t timeout_ms);
socket_result set_send_buffer_size(socket_handle_type sock, uint32_t size);
socket_result set_recv_buffer_size(socket_handle_type sock, uint32_t size);

socket_result bind_socket(socket_handle_type sock, const void* addr, size_t addr_len);
socket_result listen_socket(socket_handle_type sock, int backlog);
socket_result connect_socket(socket_handle_type sock, const void* addr, size_t addr_len);

socket_handle_type accept_socket(socket_handle_type sock, void* addr, size_t* addr_len);

int send_socket(socket_handle_type sock, const char* data, size_t length);
int receive_socket(socket_handle_type sock, char* buffer, size_t buffer_size);

int send_to_socket(socket_handle_type sock, const void* dest, size_t dest_len, const char* data, size_t length);
int receive_from_socket(socket_handle_type sock, void* sender, size_t* sender_len, char* buffer, size_t buffer_size);

socket_result shutdown_socket(socket_handle_type sock);

struct socket_handle_deleter {
    void operator()(socket_handle_type sock) const;
};

using unique_socket = std::unique_ptr<socket_handle_type, socket_handle_deleter>;

socket_result get_last_error();
const char* error_to_string(int error_code);

} // namespace detail

} // namespace platform

int translate_error_code(int error_code);

}
