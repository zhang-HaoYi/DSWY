/**
 * @file test_second_client_compare.cpp
 * @brief 对比原始 Winsock API 和 tcp_client 作为第二个客户端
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
    print(MES::_inf, "=== 第二个客户端对比测试 ===");

    network::network_init init;

    // 测试 1: 原始 Winsock API 作为第二个客户端
    print(MES::_inf, "\n--- 测试 1: 原始 Winsock API 作为第二个客户端 ---");
    {
        SOCKET server_sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        int optval = 1;
        setsockopt(server_sock, SOL_SOCKET, SO_REUSEADDR, (const char*)&optval, sizeof(optval));

        struct sockaddr_in saddr;
        std::memset(&saddr, 0, sizeof(saddr));
        saddr.sin_family = AF_INET;
        saddr.sin_addr.s_addr = htonl(INADDR_ANY);
        saddr.sin_port = htons(20004);

        ::bind(server_sock, (sockaddr*)&saddr, sizeof(saddr));
        ::listen(server_sock, 5);
        print(MES::_inf, "服务器启动，端口 20004");

        // 第一个客户端
        SOCKET client1_sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        struct sockaddr_in target1;
        std::memset(&target1, 0, sizeof(target1));
        target1.sin_family = AF_INET;
        target1.sin_port = htons(20004);
        target1.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        int connect_result1 = ::connect(client1_sock, (sockaddr*)&target1, sizeof(target1));
        print(MES::_inf, "客户端1 connect 结果=" + std::to_string(connect_result1));

        if (connect_result1 == 0) {
            // 服务器接受连接
            struct sockaddr_in caddr1;
            int len1 = sizeof(caddr1);
            SOCKET server_client1 = ::accept(server_sock, (sockaddr*)&caddr1, &len1);
            print(MES::_inf, "服务器 accept 1 结果=" + std::to_string(server_client1));

            // 发送数据并回显
            const char* msg = "Hello from client1!";
            ::send(client1_sock, msg, strlen(msg), 0);
            char buf[256];
            int n = ::recv(server_client1, buf, sizeof(buf), 0);
            if (n > 0) {
                ::send(server_client1, buf, n, 0);
            }
            n = ::recv(client1_sock, buf, sizeof(buf), 0);

            closesocket(server_client1);
            closesocket(client1_sock);
            print(MES::_inf, "客户端1 关闭 socket");
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(1000));

        // 第二个客户端（原始 Winsock API）
        print(MES::_inf, "第二个客户端（原始 Winsock API）准备连接...");
        SOCKET client2_sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        print(MES::_inf, "客户端2 socket handle=" + std::to_string(client2_sock));

        struct sockaddr_in target2;
        std::memset(&target2, 0, sizeof(target2));
        target2.sin_family = AF_INET;
        target2.sin_port = htons(20004);
        target2.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        int connect_result2 = ::connect(client2_sock, (sockaddr*)&target2, sizeof(target2));
        print(MES::_inf, "客户端2 connect 结果=" + std::to_string(connect_result2) + " WSAGetLastError=" + std::to_string(WSAGetLastError()));

        if (connect_result2 == 0) {
            print(MES::_inf, "测试 1: 第二个客户端（原始 Winsock API）连接成功！");

            struct sockaddr_in caddr2;
            int len2 = sizeof(caddr2);
            SOCKET server_client2 = ::accept(server_sock, (sockaddr*)&caddr2, &len2);
            closesocket(server_client2);
        } else {
            print(MES::_err, "测试 1: 第二个客户端（原始 Winsock API）连接失败！");
        }

        closesocket(client2_sock);
        closesocket(server_sock);
    }

    // 测试 2: tcp_client 作为第二个客户端
    print(MES::_inf, "\n--- 测试 2: tcp_client 作为第二个客户端 ---");
    {
        SOCKET server_sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        int optval = 1;
        setsockopt(server_sock, SOL_SOCKET, SO_REUSEADDR, (const char*)&optval, sizeof(optval));

        struct sockaddr_in saddr;
        std::memset(&saddr, 0, sizeof(saddr));
        saddr.sin_family = AF_INET;
        saddr.sin_addr.s_addr = htonl(INADDR_ANY);
        saddr.sin_port = htons(20005);

        ::bind(server_sock, (sockaddr*)&saddr, sizeof(saddr));
        ::listen(server_sock, 5);
        print(MES::_inf, "服务器启动，端口 20005");

        // 第一个客户端
        SOCKET client1_sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        struct sockaddr_in target1;
        std::memset(&target1, 0, sizeof(target1));
        target1.sin_family = AF_INET;
        target1.sin_port = htons(20005);
        target1.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        int connect_result1 = ::connect(client1_sock, (sockaddr*)&target1, sizeof(target1));
        print(MES::_inf, "客户端1 connect 结果=" + std::to_string(connect_result1));

        if (connect_result1 == 0) {
            // 服务器接受连接
            struct sockaddr_in caddr1;
            int len1 = sizeof(caddr1);
            SOCKET server_client1 = ::accept(server_sock, (sockaddr*)&caddr1, &len1);
            print(MES::_inf, "服务器 accept 1 结果=" + std::to_string(server_client1));

            // 发送数据并回显
            const char* msg = "Hello from client1!";
            ::send(client1_sock, msg, strlen(msg), 0);
            char buf[256];
            int n = ::recv(server_client1, buf, sizeof(buf), 0);
            if (n > 0) {
                ::send(server_client1, buf, n, 0);
            }
            n = ::recv(client1_sock, buf, sizeof(buf), 0);

            closesocket(server_client1);
            closesocket(client1_sock);
            print(MES::_inf, "客户端1 关闭 socket");
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(1000));

        // 第二个客户端（tcp_client）
        print(MES::_inf, "第二个客户端（tcp_client）准备连接...");
        network::tcp_client client2;
        print(MES::_inf, "tcp_client 构造完成");

        auto r2 = client2.connect("127.0.0.1", 20005);
        print(MES::_inf, "客户端2 connect 结果: " + std::string(r2.success ? "成功" : "失败: " + r2.error_message));

        if (r2.success) {
            print(MES::_inf, "测试 2: 第二个客户端（tcp_client）连接成功！");

            struct sockaddr_in caddr2;
            int len2 = sizeof(caddr2);
            SOCKET server_client2 = ::accept(server_sock, (sockaddr*)&caddr2, &len2);
            closesocket(server_client2);
        } else {
            print(MES::_err, "测试 2: 第二个客户端（tcp_client）连接失败！");
        }

        client2.disconnect();
        closesocket(server_sock);
    }

    print(MES::_inf, "\n=== 测试完成 ===");
    return 0;
}