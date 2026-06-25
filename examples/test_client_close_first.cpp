/**
 * @file test_client_close_first.cpp
 * @brief 测试第一个客户端关闭后，第二个客户端连接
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
    print(MES::_inf, "=== 第一个客户端关闭后，第二个客户端连接 ===");

    network::network_init init;

    // 创建服务器
    SOCKET server_sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int optval = 1;
    setsockopt(server_sock, SOL_SOCKET, SO_REUSEADDR, (const char*)&optval, sizeof(optval));

    struct sockaddr_in saddr;
    std::memset(&saddr, 0, sizeof(saddr));
    saddr.sin_family = AF_INET;
    saddr.sin_addr.s_addr = htonl(INADDR_ANY);
    saddr.sin_port = htons(20002);

    ::bind(server_sock, (sockaddr*)&saddr, sizeof(saddr));
    ::listen(server_sock, 5);
    print(MES::_inf, "服务器启动，端口 20002");

    // 服务器线程
    std::thread server_thread([server_sock]() {
        print(MES::_inf, "[服务器] 等待两个连接...");

        for (int i = 0; i < 2; ++i) {
            print(MES::_inf, "[服务器] 等待第 " + std::to_string(i + 1) + " 个连接...");

            fd_set read_fds;
            FD_ZERO(&read_fds);
            FD_SET(server_sock, &read_fds);

            struct timeval tv;
            tv.tv_sec = 10;
            tv.tv_usec = 0;

            int select_result = ::select(0, &read_fds, nullptr, nullptr, &tv);
            print(MES::_inf, "[服务器] select 结果=" + std::to_string(select_result));

            if (select_result > 0 && FD_ISSET(server_sock, &read_fds)) {
                struct sockaddr_in caddr;
                int len = sizeof(caddr);
                SOCKET client = ::accept(server_sock, (sockaddr*)&caddr, &len);
                print(MES::_inf, "[服务器] accept 结果=" + std::to_string(client));

                if (client != INVALID_SOCKET) {
                    print(MES::_inf, "[服务器] 接受连接 " + std::to_string(i + 1) + " 成功");

                    // 接收数据并回显
                    char buf[256];
                    int n = ::recv(client, buf, sizeof(buf), 0);
                    if (n > 0) {
                        print(MES::_inf, "[服务器] 收到: " + std::string(buf, n));
                        ::send(client, buf, n, 0);
                    }

                    closesocket(client);
                    print(MES::_inf, "[服务器] 关闭客户端 socket");
                } else {
                    print(MES::_err, "[服务器] accept 失败");
                    break;
                }
            } else {
                print(MES::_war, "[服务器] select 超时");
                break;
            }
        }

        print(MES::_inf, "[服务器] 线程结束");
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    // 第一个客户端：原始 Winsock API，连接后关闭
    print(MES::_inf, "\n--- 第一个客户端（原始 Winsock API）---");
    SOCKET client1_sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    print(MES::_inf, "客户端1 socket handle=" + std::to_string(client1_sock));

    struct sockaddr_in target1;
    std::memset(&target1, 0, sizeof(target1));
    target1.sin_family = AF_INET;
    target1.sin_port = htons(20002);
    target1.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    int connect_result1 = ::connect(client1_sock, (sockaddr*)&target1, sizeof(target1));
    print(MES::_inf, "客户端1 connect 结果=" + std::to_string(connect_result1));

    if (connect_result1 == 0) {
        print(MES::_inf, "客户端1 连接成功！");

        const char* msg = "Hello from client1!";
        ::send(client1_sock, msg, strlen(msg), 0);
        print(MES::_inf, "客户端1 发送数据完成");

        char buf[256];
        int n = ::recv(client1_sock, buf, sizeof(buf), 0);
        if (n > 0) {
            print(MES::_inf, "客户端1 收到回显: " + std::string(buf, n));
        }

        closesocket(client1_sock);
        print(MES::_inf, "客户端1 关闭 socket");
    } else {
        print(MES::_err, "客户端1 连接失败: " + std::to_string(WSAGetLastError()));
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(1000));

    // 第二个客户端：tcp_client
    print(MES::_inf, "\n--- 第二个客户端（tcp_client）---");
    network::tcp_client client2;
    print(MES::_inf, "客户端2（tcp_client）准备连接...");
    auto r2 = client2.connect("127.0.0.1", 20002);
    print(MES::_inf, "客户端2 connect 结果: " + std::string(r2.success ? "成功" : "失败: " + r2.error_message));

    if (r2.success) {
        print(MES::_inf, "客户端2 连接成功！");

        const char* msg = "Hello from tcp_client!";
        client2.send_data(reinterpret_cast<const uint8_t*>(msg), strlen(msg));
        print(MES::_inf, "客户端2 发送数据完成");

        uint8_t buf[256];
        size_t received = 0;
        client2.receive_data(buf, sizeof(buf), received);
        if (received > 0) {
            print(MES::_inf, "客户端2 收到回显: " + std::string(reinterpret_cast<char*>(buf), received));
        }

        client2.disconnect();
        print(MES::_inf, "客户端2 断开连接");
    }

    server_thread.join();
    closesocket(server_sock);

    print(MES::_inf, "\n=== 测试完成 ===");
    return 0;
}