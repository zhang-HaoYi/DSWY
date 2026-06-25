/**
 * @file test_server_debug.cpp
 * @brief 测试服务器是否正常工作
 */

#include "network/network.hpp"
#include "message/print.hpp"
#include <thread>
#include <chrono>
#include <cstring>

int main() {
    MES::get_console().set_console_utf8();
    print(MES::_inf, "=== 服务器调试测试 ===");
    network::network_init init;

    // 创建服务器
    auto server_sock = network::platform::detail::create_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    print(MES::_inf, "服务器 socket handle=" + std::to_string(server_sock));

    int opt = 1;
    setsockopt(static_cast<SOCKET>(server_sock), SOL_SOCKET, SO_REUSEADDR, (const char*)&opt, sizeof(opt));

    struct sockaddr_in saddr;
    std::memset(&saddr, 0, sizeof(saddr));
    saddr.sin_family = AF_INET;
    saddr.sin_addr.s_addr = htonl(INADDR_ANY);
    saddr.sin_port = htons(19993);

    auto bind_result = network::platform::detail::bind_socket(server_sock, &saddr, sizeof(saddr));
    print(MES::_inf, "bind 结果: " + std::to_string(bind_result.success));

    auto listen_result = network::platform::detail::listen_socket(server_sock, 5);
    print(MES::_inf, "listen 结果: " + std::to_string(listen_result.success));

    print(MES::_inf, "服务器启动，端口 19993");

    std::thread server_thread([server_sock]() {
        print(MES::_inf, "服务器线程启动，等待 accept...");
        struct sockaddr_in caddr;
        size_t len = sizeof(caddr);
        auto c = network::platform::detail::accept_socket(server_sock, &caddr, &len);
        if (c != SOCKET_INVALID) {
            print(MES::_inf, "服务器 accept 成功，handle=" + std::to_string(c));
            char buf[256];
            int n = network::platform::detail::receive_socket(c, buf, sizeof(buf));
            if (n > 0) {
                print(MES::_inf, "服务器收到: " + std::string(buf, n));
                network::platform::detail::send_socket(c, buf, n);
            }
            network::platform::detail::close_socket(c);
        } else {
            print(MES::_err, "服务器 accept 失败");
        }
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    // 使用原始 Winsock API 连接
    print(MES::_inf, "\n--- 使用原始 Winsock API 连接 ---");
    auto client_sock = network::platform::detail::create_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    print(MES::_inf, "客户端 socket handle=" + std::to_string(client_sock));

    struct sockaddr_in target;
    std::memset(&target, 0, sizeof(target));
    target.sin_family = AF_INET;
    target.sin_port = htons(19993);
    target.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    print(MES::_inf, "发起连接...");
    auto connect_result = network::platform::detail::connect_socket(client_sock, &target, sizeof(target));
    print(MES::_inf, "connect 结果: success=" + std::to_string(connect_result.success) +
          " error_code=" + std::to_string(connect_result.error_code));

    if (connect_result.success) {
        print(MES::_inf, "连接成功！");
        const char* msg = "Hello!";
        network::platform::detail::send_socket(client_sock, msg, strlen(msg));
        char buf[256];
        int n = network::platform::detail::receive_socket(client_sock, buf, sizeof(buf));
        if (n > 0) print(MES::_inf, "收到回显: " + std::string(buf, n));
    } else {
        print(MES::_err, "连接失败: " + connect_result.error_message);
    }

    network::platform::detail::close_socket(client_sock);
    server_thread.join();
    network::platform::detail::close_socket(server_sock);

    print(MES::_inf, "\n=== 测试完成 ===");
    return 0;
}