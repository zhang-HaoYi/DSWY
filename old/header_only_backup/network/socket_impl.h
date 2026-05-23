#pragma once

#include "socket.h"
#include "platform_impl.h"
#include <cstring>

namespace network {

inline socket::socket(protocol_type protocol, const socket_config& config)
    : protocol_(protocol)
    , config_(config)
    , state_(socket_state::closed)
    , owns_handle_(false) {
    handle_ = SOCKET_INVALID;
}

inline socket::~socket() {
    if (owns_handle_ && handle_ != SOCKET_INVALID) {
        platform::detail::close_socket(handle_);
    }
}

inline socket::socket(socket&& other) noexcept
    : handle_(other.handle_)
    , protocol_(other.protocol_)
    , config_(other.config_)
    , state_(other.state_)
    , owns_handle_(other.owns_handle_)
    , on_error_(std::move(other.on_error_))
    , on_close_(std::move(other.on_close_)) {
    other.handle_ = SOCKET_INVALID;
    other.owns_handle_ = false;
    other.state_ = socket_state::closed;
}

inline socket& socket::operator=(socket&& other) noexcept {
    if (this != &other) {
        if (owns_handle_ && handle_ != SOCKET_INVALID) {
            platform::detail::close_socket(handle_);
        }
        handle_ = other.handle_;
        protocol_ = other.protocol_;
        config_ = other.config_;
        state_ = other.state_;
        owns_handle_ = other.owns_handle_;
        on_error_ = std::move(other.on_error_);
        on_close_ = std::move(other.on_close_);
        other.handle_ = SOCKET_INVALID;
        other.owns_handle_ = false;
        other.state_ = socket_state::closed;
    }
    return *this;
}

inline socket_result socket::open() {
    if (state_ != socket_state::closed) {
        return socket_result::error(1, "Socket already opened");
    }

    int domain = AF_INET;
    int type = (protocol_ == protocol_type::tcp) ? SOCK_STREAM : SOCK_DGRAM;
    int protocol = (protocol_ == protocol_type::tcp) ? IPPROTO_TCP : IPPROTO_UDP;

    handle_ = platform::detail::create_socket(domain, type, protocol);
    if (handle_ == SOCKET_INVALID) {
        state_ = socket_state::error;
        return platform::detail::get_last_error();
    }

    owns_handle_ = true;
    state_ = socket_state::opened;

    if (config_.reuse_address) {
        platform::detail::set_reuse_address(handle_, true);
    }
    if (config_.reuse_port) {
        platform::detail::set_reuse_port(handle_, true);
    }
    if (config_.keep_alive) {
        platform::detail::set_keep_alive(handle_, true);
    }
    if (config_.timeout_ms > 0) {
        platform::detail::set_send_timeout(handle_, config_.timeout_ms);
        platform::detail::set_recv_timeout(handle_, config_.timeout_ms);
    }
    if (config_.send_buffer_size > 0) {
        platform::detail::set_send_buffer_size(handle_, config_.send_buffer_size);
    }
    if (config_.recv_buffer_size > 0) {
        platform::detail::set_recv_buffer_size(handle_, config_.recv_buffer_size);
    }

    print(MES::_log, "<Socket> Socket opened successfully, protocol: " +
          std::string(protocol_ == protocol_type::tcp ? "TCP" : "UDP"));
    return socket_result::ok();
}

inline socket_result socket::close() {
    if (state_ == socket_state::closed) {
        return socket_result::ok();
    }

    if (handle_ != SOCKET_INVALID) {
        platform::detail::shutdown_socket(handle_);
        auto result = platform::detail::close_socket(handle_);
        handle_ = SOCKET_INVALID;
        owns_handle_ = false;
        state_ = socket_state::closed;
        print(MES::_log, "<Socket> Socket closed");
        handle_close();
        return result;
    }

    state_ = socket_state::closed;
    return socket_result::ok();
}

inline socket_state socket::get_state() const {
    return state_;
}

inline int socket::send(const uint8_t* data, size_t length) const {
    if (state_ != socket_state::connected && state_ != socket_state::opened) {
        return -1;
    }
    if (handle_ == SOCKET_INVALID) {
        return -1;
    }

    int result = platform::detail::send_socket(handle_, reinterpret_cast<const char*>(data), length);
    if (result < 0) {
        return -1;
    }
    return result;
}

inline int socket::receive(uint8_t* buffer, size_t buffer_size) const {
    if (state_ != socket_state::connected && state_ != socket_state::opened && state_ != socket_state::listening) {
        return -1;
    }
    if (handle_ == SOCKET_INVALID) {
        return -1;
    }

    int result = platform::detail::receive_socket(handle_, reinterpret_cast<char*>(buffer), buffer_size);
    if (result < 0) {
        return -1;
    }
    return result;
}

inline socket_result socket::bind(const address& addr) {
    if (state_ == socket_state::closed) {
        auto open_result = open();
        if (!open_result.success) {
            return open_result;
        }
    }

    struct sockaddr_in sock_addr;
    std::memset(&sock_addr, 0, sizeof(sock_addr));
    sock_addr.sin_family = AF_INET;
    sock_addr.sin_port = htons(addr.port);
    sock_addr.sin_addr.s_addr = htonl(addr.to_uint32());

    char addr_str[32];
    snprintf(addr_str, sizeof(addr_str), "%u.%u.%u.%u:%u",
             addr.octet[0], addr.octet[1], addr.octet[2], addr.octet[3], addr.port);
    print(MES::_log, "<Socket> Attempting to bind to " + std::string(addr_str));

    auto result = platform::detail::bind_socket(handle_, &sock_addr, sizeof(sock_addr));
    if (!result.success) {
        state_ = socket_state::error;
        print(MES::_err, "<Socket> Bind failed: " + result.error_message + " (code=" + std::to_string(result.error_code) + ")");
        handle_error("bind failed: " + result.error_message);
        return result;
    }

    if (config_.non_blocking) {
        auto nb_result = platform::detail::set_non_blocking(handle_, true);
        if (!nb_result.success) {
            print(MES::_war, "<Socket> Failed to set non-blocking mode: " + nb_result.error_message);
        }
    }

    print(MES::_log, "<Socket> Socket bound to " + addr.to_string());
    return socket_result::ok();
}

inline socket_result socket::set_config(const socket_config& config) {
    config_ = config;

    if (handle_ == SOCKET_INVALID) {
        return socket_result::ok();
    }

    if (config.non_blocking) {
        platform::detail::set_non_blocking(handle_, true);
    }
    if (config.keep_alive) {
        platform::detail::set_keep_alive(handle_, true);
    }
    if (config.timeout_ms > 0) {
        platform::detail::set_send_timeout(handle_, config.timeout_ms);
        platform::detail::set_recv_timeout(handle_, config.timeout_ms);
    }
    if (config.send_buffer_size > 0) {
        platform::detail::set_send_buffer_size(handle_, config.send_buffer_size);
    }
    if (config.recv_buffer_size > 0) {
        platform::detail::set_recv_buffer_size(handle_, config.recv_buffer_size);
    }

    return socket_result::ok();
}

inline handle_type socket::get_handle() const {
    return handle_;
}

inline protocol_type socket::get_protocol() const {
    return protocol_;
}

inline const socket_config& socket::get_config() const {
    return config_;
}

inline bool socket::is_open() const {
    return state_ != socket_state::closed && handle_ != SOCKET_INVALID;
}

inline bool socket::is_connected() const {
    return state_ == socket_state::connected;
}

inline void socket::set_on_error(std::function<void(const std::string&)> callback) {
    on_error_ = std::move(callback);
}

inline void socket::set_on_close(std::function<void()> callback) {
    on_close_ = std::move(callback);
}

inline void socket::set_state(socket_state state) {
    state_ = state;
}

inline void socket::set_owns_handle(bool owns) {
    owns_handle_ = owns;
}

inline void socket::set_non_blocking(bool non_blocking) {
    config_.non_blocking = non_blocking;
    if (handle_ != SOCKET_INVALID) {
        platform::detail::set_non_blocking(handle_, non_blocking);
    }
}

inline void socket::handle_error(const std::string& context) {
    if (on_error_) {
        on_error_(context);
    }
}

inline void socket::handle_close() {
    if (on_close_) {
        on_close_();
    }
}

inline socket_result send_data(const socket& sock, const uint8_t* data, size_t length) {
    int sent = sock.send(data, length);
    if (sent < 0) {
        return platform::detail::get_last_error();
    }
    return socket_result::ok();
}

inline socket_result receive_data(const socket& sock, uint8_t* buffer, size_t buffer_size, size_t& bytes_received) {
    int received = sock.receive(buffer, buffer_size);
    if (received < 0) {
        bytes_received = 0;
        return platform::detail::get_last_error();
    }
    bytes_received = static_cast<size_t>(received);
    return socket_result::ok();
}

inline socket_result send_to(const socket& sock, const address& dest, const uint8_t* data, size_t length) {
    if (sock.get_protocol() != protocol_type::udp) {
        return socket_result::error(1, "send_to is only supported for UDP sockets");
    }

    struct sockaddr_in sock_addr;
    std::memset(&sock_addr, 0, sizeof(sock_addr));
    sock_addr.sin_family = AF_INET;
    sock_addr.sin_port = htons(dest.port);
    sock_addr.sin_addr.s_addr = htonl(dest.to_uint32());

    int sent = platform::detail::send_to_socket(sock.get_handle(), &sock_addr, sizeof(sock_addr),
        reinterpret_cast<const char*>(data), length);
    if (sent < 0) {
        return platform::detail::get_last_error();
    }
    return socket_result::ok();
}

inline socket_result receive_from(const socket& sock, address& sender, uint8_t* buffer, size_t buffer_size, size_t& bytes_received) {
    if (sock.get_protocol() != protocol_type::udp) {
        return socket_result::error(1, "receive_from is only supported for UDP sockets");
    }

    struct sockaddr_in sender_addr;
    std::memset(&sender_addr, 0, sizeof(sender_addr));
    size_t addr_len = sizeof(sender_addr);

    int received = platform::detail::receive_from_socket(sock.get_handle(), &sender_addr, &addr_len,
        reinterpret_cast<char*>(buffer), buffer_size);
    if (received < 0) {
        bytes_received = 0;
        return platform::detail::get_last_error();
    }

    sender = ipv4_address(ntohl(sender_addr.sin_addr.s_addr), ntohs(sender_addr.sin_port));
    bytes_received = static_cast<size_t>(received);
    return socket_result::ok();
}

}
