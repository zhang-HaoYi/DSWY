/**
 * @file test_network_timeout_split.cpp
 * @brief socket 收发超时拆分：独立生效、旧语义兼容、错误码映射
 */

#include "network/tcp_client.hpp"
#include "network/api/http_client.hpp"
#include "network/network.hpp"
#include "network/platform.hpp"
#include "network/core/http_exception.hpp"
#include <debug/test.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>
#include <thread>

namespace {

constexpr uint16_t kTimeoutPort = 24721;

struct silent_server {
    network::handle_type listener = SOCKET_INVALID;
    network::handle_type accepted = SOCKET_INVALID;
    std::thread worker;
    std::atomic<bool> accepted_ready{ false };

    bool start() {
        auto created = network::platform::detail::create_socket(AF_INET, SOCK_STREAM, 0);
        if (!created.ok()) {
            return false;
        }
        listener = created.value();
        network::platform::detail::set_reuse_address(listener, true);

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(kTimeoutPort);
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (!network::platform::detail::bind_socket(listener, &addr, sizeof(addr)).ok() ||
            !network::platform::detail::listen_socket(listener, 4).ok()) {
            network::platform::detail::close_socket(listener);
            listener = SOCKET_INVALID;
            return false;
        }

        worker = std::thread([this]() {
            sockaddr_in client_addr{};
            size_t addr_len = sizeof(client_addr);
            auto result = network::platform::detail::accept_socket(listener, &client_addr, &addr_len);
            if (!result.ok()) {
                return;
            }
            accepted = result.value();
            accepted_ready.store(true);
            // 不回包，保持连接直到测试结束
            while (accepted_ready.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        });
        return true;
    }

    void stop() {
        accepted_ready.store(false);
        if (accepted != SOCKET_INVALID) {
            network::platform::detail::close_socket(accepted);
            accepted = SOCKET_INVALID;
        }
        if (listener != SOCKET_INVALID) {
            network::platform::detail::close_socket(listener);
            listener = SOCKET_INVALID;
        }
        if (worker.joinable()) {
            worker.join();
        }
    }
};

} // namespace

DEBUG_TEST(network_timeout_split, recv_timeout_independent) {
    silent_server server;
    if (!server.start()) {
        DEBUG_EXPECT_TRUE(false);
        return;
    }

    network::socket_config config;
    config.recv_timeout_ms = 800;
    config.send_timeout_ms = 0;
    network::tcp_client client(config);
    auto connect_result = client.connect("127.0.0.1", kTimeoutPort);
    if (!connect_result.ok()) {
        DEBUG_EXPECT_TRUE(false);
        server.stop();
        return;
    }

    const auto begin = std::chrono::steady_clock::now();
    uint8_t buffer[64] = {};
    size_t received = 123;
    auto result = client.receive_data(buffer, sizeof(buffer), received);
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - begin).count();

    DEBUG_EXPECT_EQ(static_cast<int>(result.error()),
                    static_cast<int>(network::platform_error::connection_timeout));
    DEBUG_EXPECT_EQ(received, 0U);
    DEBUG_EXPECT_TRUE(elapsed >= 500);
    DEBUG_EXPECT_TRUE(elapsed < 3000);
    DEBUG_EXPECT_TRUE(result.error_string().find("超时") != std::string::npos);

    client.disconnect();
    server.stop();
}

DEBUG_TEST(network_timeout_split, send_recv_timeout_separable) {
    network::socket_config config;
    config.recv_timeout_ms = 411;
    config.send_timeout_ms = 822;
    config.timeout_ms = 0;

    network::tcp_client client(config);
    const auto& stored = client.get_config();
    DEBUG_EXPECT_EQ(stored.recv_timeout_ms, 411U);
    DEBUG_EXPECT_EQ(stored.send_timeout_ms, 822U);
    DEBUG_EXPECT_EQ(stored.timeout_ms, 0U);

    DEBUG_EXPECT_EQ(stored.recv_timeout_ms, 411U);
}

DEBUG_TEST(network_timeout_split, timeout_legacy_semantics) {
    network::socket_config legacy;
    legacy.timeout_ms = 333;
    network::tcp_client legacy_client(legacy);
    DEBUG_EXPECT_EQ(legacy_client.get_config().recv_timeout_ms, 0U);
    DEBUG_EXPECT_EQ(legacy_client.get_config().send_timeout_ms, 0U);
    DEBUG_EXPECT_EQ(legacy_client.get_config().timeout_ms, 333U);

    network::socket_config defaults;
    DEBUG_EXPECT_EQ(defaults.timeout_ms, 0U);
    DEBUG_EXPECT_EQ(defaults.recv_timeout_ms, 0U);
    DEBUG_EXPECT_EQ(defaults.send_timeout_ms, 0U);
}

DEBUG_TEST(network_timeout_split, http_client_read_timeout_effective) {
    silent_server server;
    if (!server.start()) {
        DEBUG_EXPECT_TRUE(false);
        return;
    }

    network::api::http_client_config config;
    config.base_url = "http://127.0.0.1:" + std::to_string(kTimeoutPort);
    config.connect_timeout_ms = 1000;
    config.read_timeout_ms = 600;
    config.write_timeout_ms = 1000;
    config.keep_alive = false;

    network::api::http_client client(config);
    const auto begin = std::chrono::steady_clock::now();
    bool threw = false;
    try {
        (void)client.get("/");
    } catch (const network::http::http_exception&) {
        threw = true;
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - begin).count();

    DEBUG_EXPECT_TRUE(threw);
    DEBUG_EXPECT_TRUE(elapsed >= 300);
    DEBUG_EXPECT_TRUE(elapsed < 4000);

    server.stop();
}

int main(int argc, char** argv) {
    network::network_init net_init;
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
