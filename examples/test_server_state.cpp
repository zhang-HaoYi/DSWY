/**
 * @file test_server_state.cpp
 * @brief 检查服务器 socket 在第一个连接后的状态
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
    print(MES::_inf, "=== 服务器 socket 状态检查 ===");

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
    saddr.sin_port = htons(20003);

    ::bind(server_sock, (sockaddr*)&saddr, sizeof(saddr));
    ::listen(server_sock, 5);
    print(MES::_inf, "服务器启动，端口 20003");

    // 检查服务器 socket 状态
    int so_error = 0;
    int so_error_len = sizeof(so_error);
    getsockopt(server_sock, SOL_SOCKET, SO_ERROR, (char*)&so_error, &so_error_len);
    print(MES::_inf, "服务器 socket SO_ERROR=" + std::to_string(so_error));

    int so_acceptconn = 0;
    int so_acceptconn_len = sizeof(so_acceptconn);
    getsockopt(server_sock, SOL_SOCKET, SO_ACCEPTCONN, (char*)&so_acceptconn, &so_acceptconn_len);
    print(MES::_inf, "服务器 socket SO_ACCEPTCONN=" + std::to_string(so_acceptconn) + " (1=正在监听)");

    // 第一个客户端连接
    print(MES::_inf, "\n--- 第一个客户端连接 ---");
    SOCKET client1_sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in target1;
    std::memset(&target1, 0, sizeof(target1));
    target1.sin_family = AF_INET;
    target1.sin_port = htons(20003);
    target1.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    int connect_result1 = ::connect(client1_sock, (sockaddr*)&target1, sizeof(target1));
    print(MES::_inf, "客户端1 connect 结果=" + std::to_string(connect_result1));

    if (connect_result1 == 0) {
        print(MES::_inf, "客户端1 连接成功！");

        // 发送数据
        const char* msg = "Hello from client1!";
        ::send(client1_sock, msg, strlen(msg), 0);
        print(MES::_inf, "客户端1 发送数据完成");

        // 服务器接受连接
        struct sockaddr_in caddr1;
        int len1 = sizeof(caddr1);
        SOCKET server_client1 = ::accept(server_sock, (sockaddr*)&caddr1, &len1);
        print(MES::_inf, "服务器 accept 结果=" + std::to_string(server_client1));

        if (server_client1 != INVALID_SOCKET) {
            print(MES::_inf, "服务器接受连接 1 成功");

            // 接收数据并回显
            char buf[256];
            int n = ::recv(server_client1, buf, sizeof(buf), 0);
            if (n > 0) {
                print(MES::_inf, "服务器收到: " + std::string(buf, n));
                ::send(server_client1, buf, n, 0);
            }

            // 客户端接收回显
            n = ::recv(client1_sock, buf, sizeof(buf), 0);
            if (n > 0) {
                print(MES::_inf, "客户端1 收到回显: " + std::string(buf, n));
            }

            closesocket(server_client1);
            print(MES::_inf, "服务器关闭客户端 socket 1");
        }

        closesocket(client1_sock);
        print(MES::_inf, "客户端1 关闭 socket");
    }

    // 检查服务器 socket 状态（第一个连接后）
    print(MES::_inf, "\n--- 第一个连接后，服务器 socket 状态 ---");
    getsockopt(server_sock, SOL_SOCKET, SO_ERROR, (char*)&so_error, &so_error_len);
    print(MES::_inf, "服务器 socket SO_ERROR=" + std::to_string(so_error));

    getsockopt(server_sock, SOL_SOCKET, SO_ACCEPTCONN, (char*)&so_acceptconn, &so_acceptconn_len);
    print(MES::_inf, "服务器 socket SO_ACCEPTCONN=" + std::to_string(so_acceptconn) + " (1=正在监听)");

    std::this_thread::sleep_for(std::chrono::milliseconds(1000));

    // 第二个客户端连接（使用原始 Winsock API）
    print(MES::_inf, "\n--- 第二个客户端连接（原始 Winsock API）---");
    SOCKET client2_sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    print(MES::_inf, "客户端2 socket handle=" + std::to_string(client2_sock));

    struct sockaddr_in target2;
    std::memset(&target2, 0, sizeof(target2));
    target2.sin_family = AF_INET;
    target2.sin_port = htons(20003);
    target2.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    print(MES::_inf, "客户端2 准备连接...");

    // 使用 select 检查服务器 socket
    fd_set read_fds;
    FD_ZERO(&read_fds);
    FD_SET(server_sock, &read_fds);

    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = 100000;  // 0.1秒

    print(MES::_inf, "检查服务器 socket 是否可读（有连接等待）...");
    int select_before = ::select(0, &read_fds, nullptr, nullptr, &tv);
    print(MES::_inf, "连接前 select 结果=" + std::to_string(select_before));

    int connect_result2 = ::connect(client2_sock, (sockaddr*)&target2, sizeof(target2));
    print(MES::_inf, "客户端2 connect 结果=" + std::to_string(connect_result2) + " WSAGetLastError=" + std::to_string(WSAGetLastError()));

    if (connect_result2 == 0) {
        print(MES::_inf, "客户端2 连接成功！");

        // 检查服务器 socket 是否可读
        FD_ZERO(&read_fds);
        FD_SET(server_sock, &read_fds);
        tv.tv_sec = 1;
        tv.tv_usec = 0;
        int select_after = ::select(0, &read_fds, nullptr, nullptr, &tv);
        print(MES::_inf, "连接后 select 结果=" + std::to_string(select_after));

        if (select_after > 0 && FD_ISSET(server_sock, &read_fds)) {
            struct sockaddr_in caddr2;
            int len2 = sizeof(caddr2);
            SOCKET server_client2 = ::accept(server_sock, (sockaddr*)&caddr2, &len2);
            print(MES::_inf, "服务器 accept 结果=" + std::to_string(server_client2));

            if (server_client2 != INVALID_SOCKET) {
                print(MES::_inf, "服务器接受连接 2 成功");
                closesocket(server_client2);
            }
        }

        closesocket(client2_sock);
        print(MES::_inf, "客户端2 关闭 socket");
    } else {
        print(MES::_err, "客户端2 连接失败！");
    }

    // 检查服务器 socket 状态（第二个连接后）
    print(MES::_inf, "\n--- 第二个连接后，服务器 socket 状态 ---");
    getsockopt(server_sock, SOL_SOCKET, SO_ERROR, (char*)&so_error, &so_error_len);
    print(MES::_inf, "服务器 socket SO_ERROR=" + std::to_string(so_error));

    getsockopt(server_sock, SOL_SOCKET, SO_ACCEPTCONN, (char*)&so_acceptconn, &so_acceptconn_len);
    print(MES::_inf, "服务器 socket SO_ACCEPTCONN=" + std::to_string(so_acceptconn));

    closesocket(server_sock);
    print(MES::_inf, "\n=== 测试完成 ===");
    return 0;
}