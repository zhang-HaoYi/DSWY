/**
 * @file test_tcpclient_nothreadpool.cpp
 * @brief tcp_client 连接不使用线程池的服务器
 */

#include "network/network.hpp"
#include "message/print.hpp"
#include <thread>
#include <chrono>
#include <cstring>

int main() {
    MES::get_console().set_console_utf8();
    print(MES::_inf, "=== tcp_client 连接 raw 服务器 ===");

    network::network_init init;

    // 用 raw API 创建服务器，不使用线程池
    auto server_sock = network::platform::detail::create_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int optval = 1;
    setsockopt(static_cast<SOCKET>(server_sock), SOL_SOCKET, SO_REUSEADDR, (const char*)&optval, sizeof(optval));

    struct sockaddr_in saddr;
    std::memset(&saddr, 0, sizeof(saddr));
    saddr.sin_family = AF_INET;
    saddr.sin_addr.s_addr = htonl(INADDR_ANY);
    saddr.sin_port = htons(19993);

    network::platform::detail::bind_socket(server_sock, &saddr, sizeof(saddr));
    network::platform::detail::listen_socket(server_sock, 5);
    print(MES::_inf, "raw 服务器启动，端口 19993");

    std::thread server_thread([server_sock]() {
        print(MES::_inf, "服务器线程启动，等待 accept...");
        // 接受两个连接
        for (int i = 0; i < 2; ++i) {
            struct sockaddr_in caddr;
            size_t len = sizeof(caddr);
            auto c = network::platform::detail::accept_socket(server_sock, &caddr, &len);
            if (c != SOCKET_INVALID) {
                print(MES::_inf, "raw accept 成功 (连接 " + std::to_string(i + 1) + ")");
                char buf[256];
                int n = network::platform::detail::receive_socket(c, buf, sizeof(buf));
                if (n > 0) {
                    print(MES::_inf, "收到: " + std::string(buf, n));
                    network::platform::detail::send_socket(c, buf, n);
                }
                network::platform::detail::close_socket(c);
            } else {
                print(MES::_err, "raw accept 失败");
            }
        }
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    // 先用原始 Winsock API 测试
    print(MES::_inf, "\n--- 原始 Winsock API 测试 ---");
    {
        auto raw_client_sock = network::platform::detail::create_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        print(MES::_inf, "原始客户端 socket handle=" + std::to_string(raw_client_sock));

        struct sockaddr_in raw_target;
        std::memset(&raw_target, 0, sizeof(raw_target));
        raw_target.sin_family = AF_INET;
        raw_target.sin_port = htons(19993);
        raw_target.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        print(MES::_inf, "原始 Winsock API 连接...");
        auto raw_r = network::platform::detail::connect_socket(raw_client_sock, &raw_target, sizeof(raw_target));
        print(MES::_inf, "原始 connect 结果: " + std::to_string(raw_r.success));

        if (raw_r.success) {
            print(MES::_inf, "原始 Winsock API 连接成功！");
            const char* msg = "Hello raw!";
            network::platform::detail::send_socket(raw_client_sock, msg, strlen(msg));
            char buf[256];
            int n = network::platform::detail::receive_socket(raw_client_sock, buf, sizeof(buf));
            if (n > 0) print(MES::_inf, "原始收到回显: " + std::string(buf, n));
        } else {
            print(MES::_err, "原始 Winsock API 连接失败: " + raw_r.error_message);
        }

        network::platform::detail::close_socket(raw_client_sock);
    }

    // 用 tcp_client 连接
    print(MES::_inf, "\n--- tcp_client 测试 ---");
    network::tcp_client client;
    print(MES::_inf, "tcp_client 连接 127.0.0.1:19993...");
    auto r = client.connect("127.0.0.1", 19993);
    print(MES::_inf, "connect 结果: " + std::string(r.success ? "成功" : "失败: " + r.error_message));

    if (r.success) {
        const char* msg = "Hello from tcp_client!";
        client.send_data(reinterpret_cast<const uint8_t*>(msg), strlen(msg));
        uint8_t buf[256];
        size_t received = 0;
        client.receive_data(buf, sizeof(buf), received);
        if (received > 0) {
            print(MES::_inf, "收到回显: " + std::string(reinterpret_cast<char*>(buf), received));
        }
        client.disconnect();
    }

    server_thread.join();
    network::platform::detail::close_socket(server_sock);

    print(MES::_inf, "=== 测试完成 ===");
    return 0;
}
