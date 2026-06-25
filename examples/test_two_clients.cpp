/**
 * @file test_two_clients.cpp
 * @brief 测试两个客户端同时连接（不关闭第一个）
 */

#include "network/network.hpp"
#include "message/print.hpp"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <thread>
#include <chrono>
#include <cstring>

int main() {
    MES::get_console().set_console_utf8();
    print(MES::_inf, "=== 两个客户端同时连接测试 ===");

    network::network_init init;

    // 创建服务器
    auto server_sock = network::platform::detail::create_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int optval = 1;
    setsockopt(static_cast<SOCKET>(server_sock), SOL_SOCKET, SO_REUSEADDR, (const char*)&optval, sizeof(optval));

    struct sockaddr_in saddr;
    std::memset(&saddr, 0, sizeof(saddr));
    saddr.sin_family = AF_INET;
    saddr.sin_addr.s_addr = htonl(INADDR_ANY);
    saddr.sin_port = htons(20000);

    network::platform::detail::bind_socket(server_sock, &saddr, sizeof(saddr));
    network::platform::detail::listen_socket(server_sock, 5);
    print(MES::_inf, "服务器启动，端口 20000");

    // 服务器线程
    std::thread server_thread([server_sock]() {
        print(MES::_inf, "[服务器] 启动，等待两个连接...");

        for (int i = 0; i < 2; ++i) {
            print(MES::_inf, "[服务器] 等待第 " + std::to_string(i + 1) + " 个连接...");

            fd_set read_fds;
            FD_ZERO(&read_fds);
            FD_SET(static_cast<SOCKET>(server_sock), &read_fds);

            struct timeval tv;
            tv.tv_sec = 10;
            tv.tv_usec = 0;

            int select_result = ::select(0, &read_fds, nullptr, nullptr, &tv);
            print(MES::_inf, "[服务器] select 结果=" + std::to_string(select_result));

            if (select_result > 0 && FD_ISSET(static_cast<SOCKET>(server_sock), &read_fds)) {
                struct sockaddr_in caddr;
                size_t len = sizeof(caddr);
                auto c = network::platform::detail::accept_socket(server_sock, &caddr, &len);
                print(MES::_inf, "[服务器] accept 结果=" + std::to_string(c));

                if (c != SOCKET_INVALID) {
                    print(MES::_inf, "[服务器] 接受连接 " + std::to_string(i + 1) + " 成功");

                    // 不立即接收数据，只保持连接
                    print(MES::_inf, "[服务器] 连接 " + std::to_string(i + 1) + " 保持打开");
                } else {
                    print(MES::_err, "[服务器] accept 失败");
                    break;
                }
            } else {
                print(MES::_war, "[服务器] select 超时或错误");
                break;
            }
        }

        print(MES::_inf, "[服务器] 两个连接都已接受，等待 5 秒后关闭...");
        std::this_thread::sleep_for(std::chrono::milliseconds(5000));
        print(MES::_inf, "[服务器] 线程结束");
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    // 创建第一个客户端（原始 Winsock API），但不关闭
    print(MES::_inf, "\n--- 第一个客户端（原始 Winsock API）---");
    auto client1_sock = network::platform::detail::create_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    print(MES::_inf, "客户端1 socket handle=" + std::to_string(client1_sock));

    struct sockaddr_in target1;
    std::memset(&target1, 0, sizeof(target1));
    target1.sin_family = AF_INET;
    target1.sin_port = htons(20000);
    target1.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    auto r1 = network::platform::detail::connect_socket(client1_sock, &target1, sizeof(target1));
    print(MES::_inf, "客户端1 connect 结果: " + std::to_string(r1.success));
    if (r1.success) {
        print(MES::_inf, "客户端1 连接成功！保持打开...");
    } else {
        print(MES::_err, "客户端1 连接失败: " + r1.error_message);
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(1000));

    // 创建第二个客户端（tcp_client）
    print(MES::_inf, "\n--- 第二个客户端（tcp_client）---");
    network::tcp_client client2;
    print(MES::_inf, "客户端2（tcp_client）准备连接...");
    auto r2 = client2.connect("127.0.0.1", 20000);
    print(MES::_inf, "客户端2 connect 结果: " + std::string(r2.success ? "成功" : "失败: " + r2.error_message));

    if (r2.success) {
        print(MES::_inf, "客户端2 连接成功！");
    }

    server_thread.join();

    // 关闭所有 socket
    network::platform::detail::close_socket(client1_sock);
    if (r2.success) {
        client2.disconnect();
    }
    network::platform::detail::close_socket(server_sock);

    print(MES::_inf, "\n=== 测试完成 ===");
    print(MES::_inf, "结果: 客户端1=" + std::string(r1.success ? "成功" : "失败") +
          ", 客户端2=" + std::string(r2.success ? "成功" : "失败"));

    return 0;
}