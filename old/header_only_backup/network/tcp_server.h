#pragma once

#include "socket.h"
#include "platform_impl.h"
#include "../thread/pool.h"
#include <cstring>
#include <vector>
#include <functional>
#include <thread>

namespace network {

class tcp_server {
public:
    tcp_server();
    ~tcp_server();

    tcp_server(const tcp_server&) = delete;
    tcp_server& operator=(const tcp_server&) = delete;
    tcp_server(tcp_server&&) = delete;
    tcp_server& operator=(tcp_server&&) = delete;

    socket_result listen(uint16_t port, const std::string& host = "0.0.0.0", int backlog = 128);
    socket_result stop();

    bool is_running() const;
    uint16_t get_port() const;
    const std::string& get_host() const;

    void set_on_client_connected(std::function<void(handle_type, const address&)> callback);
    void set_on_client_disconnected(std::function<void(handle_type)> callback);
    void set_on_data_received(std::function<void(handle_type, const uint8_t*, size_t)> callback);

    void broadcast(const uint8_t* data, size_t length);
    size_t get_active_connections() const;

private:
    void accept_loop();
    void handle_client(handle_type client_socket, address client_addr);

    socket base_socket_;
    bool running_;
    uint16_t port_;
    std::string host_;
    std::atomic<size_t> active_connections_;
    std::thread accept_thread_;

    std::function<void(handle_type, const address&)> on_client_connected_;
    std::function<void(handle_type)> on_client_disconnected_;
    std::function<void(handle_type, const uint8_t*, size_t)> on_data_received_;
};

inline tcp_server::tcp_server()
    : base_socket_(protocol_type::tcp)
    , running_(false)
    , port_(0)
    , active_connections_(0) {
    print(MES::_log, "<TCP_Server> TCP server created");
}

inline tcp_server::~tcp_server() {
    stop();
}

inline socket_result tcp_server::listen(uint16_t port, const std::string& host, int backlog) {
    if (running_) {
        return socket_result::error(1, "Server is already running");
    }

    port_ = port;
    host_ = host;

    auto open_result = base_socket_.open();
    if (!open_result.success) {
        return open_result;
    }

    ipv4_address bind_addr;
    if (host == "0.0.0.0" || host.empty()) {
        bind_addr = ipv4_address::any(port);
    } else {
        bind_addr = ipv4_address(host, port);
    }

    auto bind_result = base_socket_.bind(bind_addr);
    if (!bind_result.success) {
        return bind_result;
    }

    auto listen_result = platform::detail::listen_socket(base_socket_.get_handle(), backlog);
    if (!listen_result.success) {
        return listen_result;
    }

    running_ = true;
    base_socket_.set_state(socket_state::listening);

    print(MES::_inf, "<TCP_Server> Listening on " + host + ":" + std::to_string(port));

    accept_thread_ = std::thread(&tcp_server::accept_loop, this);

    return socket_result::ok();
}

inline socket_result tcp_server::stop() {
    if (!running_) {
        return socket_result::ok();
    }

    running_ = false;

    if (base_socket_.get_handle() != SOCKET_INVALID) {
        platform::detail::shutdown_socket(base_socket_.get_handle());
        platform::detail::close_socket(base_socket_.get_handle());
        base_socket_.set_state(socket_state::closed);
    }

    if (accept_thread_.joinable()) {
        accept_thread_.join();
    }

    print(MES::_inf, "<TCP_Server> Server stopped");
    return socket_result::ok();
}

inline bool tcp_server::is_running() const {
    return running_;
}

inline uint16_t tcp_server::get_port() const {
    return port_;
}

inline const std::string& tcp_server::get_host() const {
    return host_;
}

inline void tcp_server::set_on_client_connected(std::function<void(handle_type, const address&)> callback) {
    on_client_connected_ = std::move(callback);
}

inline void tcp_server::set_on_client_disconnected(std::function<void(handle_type)> callback) {
    on_client_disconnected_ = std::move(callback);
}

inline void tcp_server::set_on_data_received(std::function<void(handle_type, const uint8_t*, size_t)> callback) {
    on_data_received_ = std::move(callback);
}

inline void tcp_server::broadcast([[maybe_unused]] const uint8_t* data, [[maybe_unused]] size_t length) {
    print(MES::_log, "<TCP_Server> Broadcast to " + std::to_string(active_connections_) + " clients");
}

inline size_t tcp_server::get_active_connections() const {
    return active_connections_;
}

inline void tcp_server::accept_loop() {
    print(MES::_log, "<TCP_Server> Accept loop started");

    while (running_) {
        struct sockaddr_in client_addr;
        std::memset(&client_addr, 0, sizeof(client_addr));
        size_t addr_len = sizeof(client_addr);

        try {
            handle_type client_socket = platform::detail::accept_socket(base_socket_.get_handle(), &client_addr, &addr_len);

            if (client_socket == SOCKET_INVALID) {
                int err = WSAGetLastError();
                if (err == WSAEINTR || err == WSAEWOULDBLOCK) {
                    if (running_) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(10));
                    }
                    continue;
                }
                if (running_) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                continue;
            }

            address addr(ntohl(client_addr.sin_addr.s_addr), ntohs(client_addr.sin_port));
            print(MES::_inf, "<TCP_Server> Client connected from " + addr.to_string());

            ++active_connections_;

            if (on_client_connected_) {
                on_client_connected_(client_socket, addr);
            }

            thread::pool.submit([this, client_socket, addr]() {
                handle_client(client_socket, addr);
            });
        } catch (const std::exception& e) {
            print(MES::_err, "<TCP_Server> Accept exception: " + std::string(e.what()));
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        } catch (...) {
            print(MES::_err, "<TCP_Server> Accept unknown exception");
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }

    print(MES::_log, "<TCP_Server> Accept loop ended");
}

inline void tcp_server::handle_client(handle_type client_socket, address client_addr) {
    constexpr size_t buffer_size = 4096;
    uint8_t buffer[buffer_size];

    while (running_) {
        int received = platform::detail::receive_socket(client_socket, reinterpret_cast<char*>(buffer), buffer_size);

        if (received < 0) {
            break;
        }

        if (received == 0) {
            print(MES::_inf, "<TCP_Server> Client disconnected gracefully");
            break;
        }

        if (on_data_received_) {
            on_data_received_(client_socket, buffer, static_cast<size_t>(received));
        }

        platform::detail::send_socket(client_socket, reinterpret_cast<const char*>(buffer), static_cast<size_t>(received));
    }

    platform::detail::close_socket(client_socket);
    --active_connections_;

    if (on_client_disconnected_) {
        on_client_disconnected_(client_socket);
    }

    print(MES::_log, "<TCP_Server> Client handler ended for " + client_addr.to_string());
}

}
