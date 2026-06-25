/**
 * @file test_server_accept_debug.cpp
 * @brief 详细检查服务器线程的 accept 状态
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
    print(MES::_inf, "=== 服务器 accept 详细调试 ===");

    network::network_init init;

    // 创建服务器
    auto server_sock = network::platform::detail::create_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int optval = 1;
    setsockopt(static_cast<SOCKET>(server_sock), SOL_SOCKET, SO_REUSEADDR, (const char*)&optval, sizeof(optval));

    struct sockaddr_in saddr;
    std::memset(&saddr, 0, sizeof(saddr));
    saddr.sin_family = AF_INET;
    saddr.sin_addr.s_addr = htonl(INADDR_ANY);
    saddr.sin_port = htons(19999);

    network::platform::detail::bind_socket(server_sock, &saddr, sizeof(saddr));
    network::platform::detail::listen_socket(server_sock, 5);
    print(MES::_inf, "服务器启动，端口 19999，handle=" + std::to_string(server_sock));

    // 服务器线程
    std::thread server_thread([server_sock]() {
        print(MES::_inf, "[服务器线程] 启动");

        for (int i = 0; i < 2; ++i) {
            print(MES::_inf, "[服务器线程] 等待第 " + std::to_string(i + 1) + " 个连接...");

            // 使用 select 检查是否有连接
            fd_set read_fds;
            FD_ZERO(&read_fds);
            FD_SET(static_cast<SOCKET>(server_sock), &read_fds);

            struct timeval tv;
            tv.tv_sec = 10;  // 10秒超时
            tv.tv_usec = 0;

            print(MES::_inf, "[服务器线程] 调用 select...");
            int select_result = ::select(0, &read_fds, nullptr, nullptr, &tv);
            print(MES::_inf, "[服务器线程] select 结果=" + std::to_string(select_result));

            if (select_result > 0 && FD_ISSET(static_cast<SOCKET>(server_sock), &read_fds)) {
                print(MES::_inf, "[服务器线程] 服务器 socket 可读，准备 accept...");

                struct sockaddr_in caddr;
                size_t len = sizeof(caddr);
                auto c = network::platform::detail::accept_socket(server_sock, &caddr, &len);
                print(MES::_inf, "[服务器线程] accept 结果=" + std::to_string(c));

                if (c != SOCKET_INVALID) {
                    print(MES::_inf, "[服务器线程] 接受连接 " + std::to_string(i + 1) + " 成功");

                    // 接收数据
                    char buf[256];
                    int n = network::platform::detail::receive_socket(c, buf, sizeof(buf));
                    print(MES::_inf, "[服务器线程] receive 结果=" + std::to_string(n));

                    if (n > 0) {
                        print(MES::_inf, "[服务器线程] 收到: " + std::string(buf, n));
                        network::platform::detail::send_socket(c, buf, n);
                        print(MES::_inf, "[服务器线程] 发送回显完成");
                    }

                    // 关闭客户端 socket
                    network::platform::detail::close_socket(c);
                    print(MES::_inf, "[服务器线程] 关闭客户端 socket");
                } else {
                    print(MES::_err, "[服务器线程] accept 失败，错误码=" + std::to_string(WSAGetLastError()));
                    break;
                }
            } else if (select_result == 0) {
                print(MES::_war, "[服务器线程] select 超时，没有连接到达");
                break;
            } else {
                print(MES::_err, "[服务器线程] select 错误，错误码=" + std::to_string(WSAGetLastError()));
                break;
            }

            print(MES::_inf, "[服务器线程] 第 " + std::to_string(i + 1) + " 个连接处理完成，继续循环...");
        }

        print(MES::_inf, "[服务器线程] 循环结束，线程退出");
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    // 第一个客户端：原始 Winsock API
    print(MES::_inf, "\n--- 第一个客户端（原始 Winsock API）---");
    {
        auto raw_client_sock = network::platform::detail::create_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        print(MES::_inf, "客户端1 socket handle=" + std::to_string(raw_client_sock));

        struct sockaddr_in raw_target;
        std::memset(&raw_target, 0, sizeof(raw_target));
        raw_target.sin_family = AF_INET;
        raw_target.sin_port = htons(19999);
        raw_target.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        print(MES::_inf, "客户端1 准备连接...");
        auto raw_r = network::platform::detail::connect_socket(raw_client_sock, &raw_target, sizeof(raw_target));
        print(MES::_inf, "客户端1 connect 结果: " + std::to_string(raw_r.success));

        if (raw_r.success) {
            print(MES::_inf, "客户端1 连接成功！");
            const char* msg = "Hello from client1!";
            network::platform::detail::send_socket(raw_client_sock, msg, strlen(msg));
            print(MES::_inf, "客户端1 发送数据完成");

            char buf[256];
            int n = network::platform::detail::receive_socket(raw_client_sock, buf, sizeof(buf));
            if (n > 0) {
                print(MES::_inf, "客户端1 收到回显: " + std::string(buf, n));
            }

            network::platform::detail::close_socket(raw_client_sock);
            print(MES::_inf, "客户端1 关闭 socket");
        } else {
            print(MES::_err, "客户端1 连接失败: " + raw_r.error_message);
        }
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(1000));

    // 第二个客户端：tcp_client
    print(MES::_inf, "\n--- 第二个客户端（tcp_client）---");
    {
        network::tcp_client client;
        print(MES::_inf, "客户端2（tcp_client）准备连接...");
        auto r = client.connect("127.0.0.1", 19999);
        print(MES::_inf, "客户端2 connect 结果: " + std::string(r.success ? "成功" : "失败: " + r.error_message));

        if (r.success) {
            const char* msg = "Hello from tcp_client!";
            client.send_data(reinterpret_cast<const uint8_t*>(msg), strlen(msg));
            print(MES::_inf, "客户端2 发送数据完成");

            uint8_t buf[256];
            size_t received = 0;
            client.receive_data(buf, sizeof(buf), received);
            if (received > 0) {
                print(MES::_inf, "客户端2 收到回显: " + std::string(reinterpret_cast<char*>(buf), received));
            }

            client.disconnect();
            print(MES::_inf, "客户端2 断开连接");
        }
    }

    print(MES::_inf, "\n等待服务器线程结束...");
    server_thread.join();

    network::platform::detail::close_socket(server_sock);
    print(MES::_inf, "\n=== 测试完成 ===");
    return 0;
}