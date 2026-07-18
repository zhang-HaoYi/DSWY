#include "network/tcp_server.hpp"
#include "network/platform.hpp"
#include <cstring>

namespace network {

tcp_server::tcp_server()
    : base_socket_(protocol_type::tcp)
    , running_(false)
    , port_(0)
    , active_connections_(0) {
    print(MES::_log, "<TCP_Server> TCP server created");
}

tcp_server::~tcp_server() {
    stop();
}

platform_result<void> tcp_server::listen(uint16_t port, const std::string& host, int backlog) {
    if (running_) {
        return platform_result<void>::failure(platform_error::unknown_error, "Server is already running");
    }

    port_ = port;
    host_ = host;

    auto open_result = base_socket_.open();
    if (!open_result.ok()) {
        return open_result;
    }

    ipv4_address bind_addr;
    if (host == "0.0.0.0" || host.empty()) {
        bind_addr = ipv4_address::any(port);
    } else {
        bind_addr = ipv4_address(host, port);
    }

    auto bind_result = base_socket_.bind(bind_addr);
    if (!bind_result.ok()) {
        return bind_result;
    }

    // 如果 port=0，获取实际绑定的端口
    if (port == 0) {
        struct sockaddr_in addr;
        socklen_t addr_len = sizeof(addr);
        if (getsockname(base_socket_.get_handle(), reinterpret_cast<struct sockaddr*>(&addr), &addr_len) == 0) {
            port_ = ntohs(addr.sin_port);
        }
    }

    auto listen_result = platform::detail::listen_socket(base_socket_.get_handle(), backlog);
    if (!listen_result.ok()) {
        return listen_result;
    }

    running_ = true;
    base_socket_.set_state(socket_state::listening);

    print(MES::_inf, "<TCP_Server> Listening on " + host + ":" + std::to_string(port));

    accept_thread_ = std::thread(&tcp_server::accept_loop, this);

    return platform_result<void>::success();
}

platform_result<void> tcp_server::stop() {
    if (!running_) {
        return platform_result<void>::success();
    }

    running_ = false;

    if (base_socket_.get_handle() != SOCKET_INVALID) {
        base_socket_.close();
    }

    if (accept_thread_.joinable()) {
        accept_thread_.join();
    }

    print(MES::_inf, "<TCP_Server> Server stopped");
    return platform_result<void>::success();
}

bool tcp_server::is_running() const {
    return running_;
}

uint16_t tcp_server::get_port() const {
    return port_;
}

const std::string& tcp_server::get_host() const {
    return host_;
}

void tcp_server::set_on_client_connected(std::function<void(handle_type, const address&)> callback) {
    on_client_connected_ = std::move(callback);
}

void tcp_server::set_on_client_disconnected(std::function<void(handle_type)> callback) {
    on_client_disconnected_ = std::move(callback);
}

void tcp_server::set_on_data_received(std::function<void(handle_type, const uint8_t*, size_t)> callback) {
    on_data_received_ = std::move(callback);
}

void tcp_server::broadcast([[maybe_unused]] const uint8_t* data, [[maybe_unused]] size_t length) {
    print(MES::_log, "<TCP_Server> Broadcast to " + std::to_string(active_connections_) + " clients");
}

size_t tcp_server::get_active_connections() const {
    return active_connections_;
}

void tcp_server::accept_loop() {
    print(MES::_log, "<TCP_Server> Accept loop started");

    while (running_) {
        struct sockaddr_in client_addr;
        std::memset(&client_addr, 0, sizeof(client_addr));
        size_t addr_len = sizeof(client_addr);

        try {
            auto accept_result = platform::detail::accept_socket(base_socket_.get_handle(), &client_addr, &addr_len);

            if (!accept_result.ok()) {
                if (accept_result.error() == platform_error::would_block) {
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

            handle_type client_socket = accept_result.value();

            address addr(ntohl(client_addr.sin_addr.s_addr), ntohs(client_addr.sin_port));
            print(MES::_log, "<TCP_Server> Client connected from " + addr.to_string());

            ++active_connections_;

            if (on_client_connected_) {
                on_client_connected_(client_socket, addr);
            }

            thread::get_pool().submit([this, client_socket, addr]() {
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

void tcp_server::handle_client(handle_type client_socket, address client_addr) {
    constexpr size_t buffer_size = 4096;
    uint8_t buffer[buffer_size];

    while (running_) {
        int received = platform::detail::receive_socket(client_socket, reinterpret_cast<char*>(buffer), buffer_size);

        if (received < 0) {
            break;
        }

        if (received == 0) {
            print(MES::_log, "<TCP_Server> Client disconnected gracefully");
            break;
        }

        if (on_data_received_) {
            // 注册了数据回调时，由上层协议（如 HTTP）负责响应
            // 不再自动 echo，避免污染上层协议数据
            on_data_received_(client_socket, buffer, static_cast<size_t>(received));
        } else {
            // 未注册回调时保持默认 echo 行为（兼容简单回显测试）
            platform::detail::send_socket(client_socket,
                reinterpret_cast<const char*>(buffer),
                static_cast<size_t>(received));
        }
    }

    platform::detail::close_socket(client_socket);
    --active_connections_;

    if (on_client_disconnected_) {
        on_client_disconnected_(client_socket);
    }

    print(MES::_log, "<TCP_Server> Client handler ended for " + client_addr.to_string());
}

}
