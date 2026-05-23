#pragma once

#include "socket.h"
#include "platform_impl.h"
#include <cstring>

namespace network {

class tcp_client : public socket {
public:
    tcp_client();
    explicit tcp_client(handle_type existing_socket, const address& remote_address);
    ~tcp_client() override;

    tcp_client(const tcp_client&) = delete;
    tcp_client& operator=(const tcp_client&) = delete;
    tcp_client(tcp_client&& other) noexcept;
    tcp_client& operator=(tcp_client&& other) noexcept;

    socket_result connect(const std::string& host, uint16_t port);
    socket_result connect(const address& addr);
    socket_result disconnect();

    socket_result send_data(const uint8_t* data, size_t length);
    socket_result receive_data(uint8_t* buffer, size_t buffer_size, size_t& bytes_received) const;
    socket_result receive_all(uint8_t* buffer, size_t buffer_size, size_t& bytes_received, uint32_t timeout_ms = 3000) const;

    template<size_t N>
    socket_result receive_packet(uint8_t (&buffer)[N], size_t& bytes_received) const {
        return receive_data(buffer, N, bytes_received);
    }

    bool is_connected() const;
    const address& get_remote_address() const;

    void set_on_connected(std::function<void()> callback);
    void set_on_disconnected(std::function<void()> callback);

private:
    address remote_address_;
    std::function<void()> on_connected_;
    std::function<void()> on_disconnected_;
};

inline tcp_client::tcp_client() : socket(protocol_type::tcp) {
    print(MES::_log, "<TCP_Client> TCP client created");
}

inline tcp_client::tcp_client(handle_type existing_socket, const address& remote_address)
    : socket(protocol_type::tcp), remote_address_(remote_address) {
    handle_ = existing_socket;
    set_owns_handle(true);
    set_state(socket_state::connected);
    print(MES::_log, "<TCP_Client> TCP client attached to " + remote_address.to_string());
}

inline tcp_client::~tcp_client() {
    disconnect();
}

inline tcp_client::tcp_client(tcp_client&& other) noexcept
    : socket(std::move(other))
    , remote_address_(other.remote_address_)
    , on_connected_(std::move(other.on_connected_))
    , on_disconnected_(std::move(other.on_disconnected_)) {
    other.remote_address_ = address();
}

inline tcp_client& tcp_client::operator=(tcp_client&& other) noexcept {
    if (this != &other) {
        disconnect();
        socket::operator=(std::move(other));
        remote_address_ = other.remote_address_;
        on_connected_ = std::move(other.on_connected_);
        on_disconnected_ = std::move(other.on_disconnected_);
        other.remote_address_ = address();
    }
    return *this;
}

inline socket_result tcp_client::connect(const std::string& host, uint16_t port) {
    ipv4_address addr(host, port);
    return connect(addr);
}

inline socket_result tcp_client::connect(const address& addr) {
    if (get_state() == socket_state::connected) {
        return socket_result::error(1, "Already connected");
    }

    if (get_state() == socket_state::closed) {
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

    bool was_non_blocking = config_.non_blocking;
    if (was_non_blocking) {
        platform::detail::set_non_blocking(get_handle(), false);
    }

    auto result = platform::detail::connect_socket(get_handle(), &sock_addr, sizeof(sock_addr));

    if (was_non_blocking) {
        platform::detail::set_non_blocking(get_handle(), true);
    }

    if (!result.success) {
        set_state(socket_state::error);
        print(MES::_err, "<TCP_Client> Connection failed: " + result.error_message);
        return result;
    }

    set_state(socket_state::connected);
    remote_address_ = addr;
    print(MES::_inf, "<TCP_Client> Connected to " + addr.to_string());

    if (on_connected_) {
        on_connected_();
    }

    return socket_result::ok();
}

inline socket_result tcp_client::disconnect() {
    if (get_state() != socket_state::connected && get_state() != socket_state::error) {
        return socket_result::ok();
    }

    if (on_disconnected_) {
        on_disconnected_();
    }

    auto result = close();
    remote_address_ = address();
    print(MES::_inf, "<TCP_Client> Disconnected");
    return result;
}

inline socket_result tcp_client::send_data(const uint8_t* data, size_t length) {
    if (get_state() != socket_state::connected) {
        return socket_result::error(1, "Not connected");
    }

    int sent = platform::detail::send_socket(get_handle(), reinterpret_cast<const char*>(data), length);
    if (sent < 0) {
        return platform::detail::get_last_error();
    }

    return socket_result::ok();
}

inline socket_result tcp_client::receive_data(uint8_t* buffer, size_t buffer_size, size_t& bytes_received) const {
    if (get_state() != socket_state::connected) {
        bytes_received = 0;
        return socket_result::error(1, "Not connected");
    }

    int received = platform::detail::receive_socket(get_handle(), reinterpret_cast<char*>(buffer), buffer_size);
    if (received < 0) {
        bytes_received = 0;
        return platform::detail::get_last_error();
    }

    bytes_received = static_cast<size_t>(received);
    return socket_result::ok();
}

inline socket_result tcp_client::receive_all(uint8_t* buffer, size_t buffer_size, size_t& bytes_received, uint32_t timeout_ms) const {
    if (get_state() != socket_state::connected) {
        bytes_received = 0;
        return socket_result::error(1, "Not connected");
    }

    size_t total_received = 0;
    auto start_time = std::chrono::steady_clock::now();

    while (total_received < buffer_size) {
        auto now = std::chrono::steady_clock::now();
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - start_time).count();
        if (timeout_ms > 0 && elapsed > timeout_ms) {
            bytes_received = total_received;
            return socket_result::error(1, "Receive timeout");
        }

        int received = platform::detail::receive_socket(get_handle(),
            reinterpret_cast<char*>(buffer) + total_received,
            buffer_size - total_received);

        if (received < 0) {
            bytes_received = total_received;
            return platform::detail::get_last_error();
        }

        if (received == 0) {
            bytes_received = total_received;
            return socket_result::ok();
        }

        total_received += static_cast<size_t>(received);
    }

    bytes_received = total_received;
    return socket_result::ok();
}

inline bool tcp_client::is_connected() const {
    return get_state() == socket_state::connected;
}

inline const address& tcp_client::get_remote_address() const {
    return remote_address_;
}

inline void tcp_client::set_on_connected(std::function<void()> callback) {
    on_connected_ = std::move(callback);
}

inline void tcp_client::set_on_disconnected(std::function<void()> callback) {
    on_disconnected_ = std::move(callback);
}

}
