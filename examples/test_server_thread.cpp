/**
 * @file test_server_thread.cpp
 * @brief 检查服务器线程是否正常工作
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
    print(MES::_inf, "=== 服务器线程测试 ===");

    network::network_init init;

    // 创建服务器
    SOCKET server_sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    print(MES::_inf, "服务器 socket handle=" + std::to_string(server_sock));

    int optval = 1;
    setsockopt(server_sock, SOL_SOCKET, SO_REUSEADDR, (const char*)&optval, sizeof(optval));

    struct sockaddr_in saddr;
    std::memset(&saddr, 0, sizeof(saddr));
    saddr.sin_family = AF_INET;
    saddr.sin_addr.s_addr = htonl(INADDR_ANY);
    saddr.sin_port = htons(19996);

    int bind_result = ::bind(server_sock, (sockaddr*)&saddr, sizeof(saddr));
    print(MES::_inf, "bind 结果=" + std::to_string(bind_result) + " WSAGetLastError=" + std::to_string(WSAGetLastError()));

    int listen_result = ::listen(server_sock, 5);
    print(MES::_inf, "listen 结果=" + std::to_string(listen_result) + " WSAGetLastError=" + std::to_string(WSAGetLastError()));

    print(MES::_inf, "服务器启动，端口 19996");

    // 服务器线程
    std::thread server_thread([server_sock]() {
        print(MES::_inf, "服务器线程启动，等待 accept...");

        // 设置 accept 超时（5秒）
        struct timeval tv;
        tv.tv_sec = 5;
        tv.tv_usec = 0;
        fd_set read_fds;
        FD_ZERO(&read_fds);
        FD_SET(server_sock, &read_fds);

        int select_result = ::select(0, &read_fds, nullptr, nullptr, &tv);
        print(MES::_inf, "select 结果=" + std::to_string(select_result) + " WSAGetLastError=" + std::to_string(WSAGetLastError()));

        if (select_result > 0 && FD_ISSET(server_sock, &read_fds)) {
            print(MES::_inf, "服务器 socket 可读，准备 accept...");

            struct sockaddr_in caddr;
            int len = sizeof(caddr);
            SOCKET client = ::accept(server_sock, (sockaddr*)&caddr, &len);
            print(MES::_inf, "accept 结果=" + std::to_string(client) + " WSAGetLastError=" + std::to_string(WSAGetLastError()));

            if (client != INVALID_SOCKET) {
                print(MES::_inf, "服务器接受连接成功！");
                closesocket(client);
            } else {
                print(MES::_err, "服务器 accept 失败！");
            }
        } else if (select_result == 0) {
            print(MES::_war, "select 超时，没有连接到达");
        } else {
            print(MES::_err, "select 错误！");
        }

        print(MES::_inf, "服务器线程结束");
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    // 客户端连接
    print(MES::_inf, "\n--- 客户端连接测试 ---");
    SOCKET client_sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    print(MES::_inf, "客户端 socket handle=" + std::to_string(client_sock));

    struct sockaddr_in target;
    std::memset(&target, 0, sizeof(target));
    target.sin_family = AF_INET;
    target.sin_port = htons(19996);
    target.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    print(MES::_inf, "客户端准备连接...");
    int connect_result = ::connect(client_sock, (sockaddr*)&target, sizeof(target));
    print(MES::_inf, "connect 结果=" + std::to_string(connect_result) + " WSAGetLastError=" + std::to_string(WSAGetLastError()));

    if (connect_result == 0) {
        print(MES::_inf, "客户端连接成功！");
    } else {
        print(MES::_err, "客户端连接失败！");
    }

    server_thread.join();

    closesocket(client_sock);
    closesocket(server_sock);

    print(MES::_inf, "\n=== 测试完成 ===");
    return 0;
}