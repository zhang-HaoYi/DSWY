#include "network/udp_socket.hpp"
#include "network/platform.hpp"
#include <cstring>

namespace network {

udp_socket::udp_socket()
    : socket(protocol_type::udp)
    , bound_(false)
    , bound_port_(0) {
    print(MES::_log, "<UDP_Socket> UDP socket created");
}

udp_socket::udp_socket(uint16_t port)
    : socket(protocol_type::udp)
    , bound_(false)
    , bound_port_(0) {
    print(MES::_log, "<UDP_Socket> UDP socket created for port " + std::to_string(port));
    bind(port);
}

udp_socket::~udp_socket() {
    unbind();
}

udp_socket::udp_socket(udp_socket&& other) noexcept
    : socket(std::move(other))
    , bound_(other.bound_)
    , bound_port_(other.bound_port_)
    , on_data_received_(std::move(other.on_data_received_)) {
    other.bound_ = false;
    other.bound_port_ = 0;
}

udp_socket& udp_socket::operator=(udp_socket&& other) noexcept {
    if (this != &other) {
        unbind();
        socket::operator=(std::move(other));
        bound_ = other.bound_;
        bound_port_ = other.bound_port_;
        on_data_received_ = std::move(other.on_data_received_);
        other.bound_ = false;
        other.bound_port_ = 0;
    }
    return *this;
}

platform_result<void> udp_socket::bind(uint16_t port, const std::string& host) {
    if (bound_) {
        return platform_result<void>::failure(platform_error::unknown_error, "Socket already bound");
    }

    if (state_ == socket_state::closed) {
        auto open_result = open();
        if (!open_result.ok()) {
            return open_result;
        }
    }

    // 设置端口复用（允许多个进程绑定同一端口）
    platform::detail::set_reuse_address(handle_, true);

    ipv4_address bind_addr(host, port);
    auto bind_result = socket::bind(bind_addr);
    if (!bind_result.ok()) {
        return bind_result;
    }

    // 如果 port=0，获取实际绑定的端口
    if (port == 0) {
        struct sockaddr_in addr;
        socklen_t addr_len = sizeof(addr);
        if (getsockname(handle_, reinterpret_cast<struct sockaddr*>(&addr), &addr_len) == 0) {
            bound_port_ = ntohs(addr.sin_port);
        } else {
            bound_port_ = port;
        }
    } else {
        bound_port_ = port;
    }

    bound_ = true;
    print(MES::_inf, "<UDP_Socket> Bound to " + host + ":" + std::to_string(bound_port_));

    return platform_result<void>::success();
}

platform_result<void> udp_socket::unbind() {
    if (!bound_) {
        return platform_result<void>::success();
    }

    bound_ = false;
    bound_port_ = 0;
    print(MES::_inf, "<UDP_Socket> Unbound");

    return close();
}

platform_result<void> udp_socket::send_to(const address& dest, const uint8_t* data, size_t length) {
    if (handle_ == SOCKET_INVALID) {
        auto open_result = open();
        if (!open_result.ok()) {
            return open_result;
        }
    }

    struct sockaddr_in sock_addr;
    std::memset(&sock_addr, 0, sizeof(sock_addr));
    sock_addr.sin_family = AF_INET;
    sock_addr.sin_port = htons(dest.port);
    sock_addr.sin_addr.s_addr = htonl(dest.to_uint32());

    int sent = platform::detail::send_to_socket(handle_, &sock_addr, sizeof(sock_addr),
        reinterpret_cast<const char*>(data), length);

    if (sent < 0) {
        return platform::detail::get_last_error();
    }

    return platform_result<void>::success();
}

platform_result<void> udp_socket::receive_from(address& sender, uint8_t* buffer, size_t buffer_size, size_t& bytes_received) {
    if (handle_ == SOCKET_INVALID) {
        bytes_received = 0;
        return platform_result<void>::failure(platform_error::invalid_socket, "Socket not open");
    }

    struct sockaddr_in sender_addr;
    std::memset(&sender_addr, 0, sizeof(sender_addr));
    size_t addr_len = sizeof(sender_addr);

    int received = platform::detail::receive_from_socket(handle_, &sender_addr, &addr_len,
        reinterpret_cast<char*>(buffer), buffer_size);

    if (received < 0) {
        bytes_received = 0;
        return platform::detail::get_last_error();
    }

    sender = ipv4_address(ntohl(sender_addr.sin_addr.s_addr), ntohs(sender_addr.sin_port));
    bytes_received = static_cast<size_t>(received);

    if (on_data_received_) {
        on_data_received_(sender, buffer, bytes_received);
    }

    return platform_result<void>::success();
}

platform_result<void> udp_socket::send_data([[maybe_unused]] const uint8_t* data, [[maybe_unused]] size_t length) {
    if (!bound_) {
        return platform_result<void>::failure(platform_error::unknown_error, "Socket not bound");
    }
    return platform_result<void>::success();
}

platform_result<void> udp_socket::receive_data([[maybe_unused]] uint8_t* buffer, [[maybe_unused]] size_t buffer_size, size_t& bytes_received) {
    if (!bound_) {
        bytes_received = 0;
        return platform_result<void>::failure(platform_error::unknown_error, "Socket not bound");
    }
    return platform_result<void>::success();
}

bool udp_socket::is_bound() const {
    return bound_;
}

uint16_t udp_socket::get_bound_port() const {
    return bound_port_;
}

void udp_socket::set_on_data_received(std::function<void(const address&, const uint8_t*, size_t)> callback) {
    on_data_received_ = std::move(callback);
}

void udp_socket::set_timeout(uint32_t timeout_ms) {
    if (handle_ != SOCKET_INVALID) {
        platform::detail::set_send_timeout(handle_, timeout_ms);
        platform::detail::set_recv_timeout(handle_, timeout_ms);
    }
}

}
