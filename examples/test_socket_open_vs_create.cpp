/**
 * @file test_socket_open_vs_create.cpp
 * @brief 直接对比 socket::open() 和 platform::detail::create_socket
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
    print(MES::_inf, "=== socket::open() vs platform::detail::create_socket ===");

    network::network_init init;

    // 创建服务器
    SOCKET server_sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int optval = 1;
    setsockopt(server_sock, SOL_SOCKET, SO_REUSEADDR, (const char*)&optval, sizeof(optval));

    struct sockaddr_in saddr;
    std::memset(&saddr, 0, sizeof(saddr));
    saddr.sin_family = AF_INET;
    saddr.sin_addr.s_addr = htonl(INADDR_ANY);
    saddr.sin_port = htons(20001);

    ::bind(server_sock, (sockaddr*)&saddr, sizeof(saddr));
    ::listen(server_sock, 5);
    print(MES::_inf, "服务器启动，端口 20001");

    // 服务器线程
    std::thread server_thread([server_sock]() {
        print(MES::_inf, "[服务器] 等待连接...");

        fd_set read_fds;
        FD_ZERO(&read_fds);
        FD_SET(server_sock, &read_fds);

        struct timeval tv;
        tv.tv_sec = 5;
        tv.tv_usec = 0;

        int select_result = ::select(0, &read_fds, nullptr, nullptr, &tv);
        print(MES::_inf, "[服务器] select 结果=" + std::to_string(select_result));

        if (select_result > 0 && FD_ISSET(server_sock, &read_fds)) {
            struct sockaddr_in caddr;
            int len = sizeof(caddr);
            SOCKET client = ::accept(server_sock, (sockaddr*)&caddr, &len);
            print(MES::_inf, "[服务器] accept 结果=" + std::to_string(client));
            if (client != INVALID_SOCKET) {
                closesocket(client);
            }
        } else {
            print(MES::_war, "[服务器] select 超时，没有连接到达");
        }

        print(MES::_inf, "[服务器] 线程结束");
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    // 测试：使用 socket::open() 创建 socket
    print(MES::_inf, "\n--- 使用 socket::open() ---");
    network::socket sock(network::protocol_type::tcp, network::socket_config{false, false, false, false, 0, 0, 0});
    auto open_result = sock.open();
    print(MES::_inf, "socket::open() 结果: " + std::to_string(open_result.success));
    print(MES::_inf, "socket handle=" + std::to_string(sock.get_handle()));

    // 检查 socket 状态
    SOCKET handle = static_cast<SOCKET>(sock.get_handle());
    int so_error = 0;
    int so_error_len = sizeof(so_error);
    getsockopt(handle, SOL_SOCKET, SO_ERROR, (char*)&so_error, &so_error_len);
    print(MES::_inf, "SO_ERROR=" + std::to_string(so_error));

    int so_type = 0;
    int so_type_len = sizeof(so_type);
    getsockopt(handle, SOL_SOCKET, SO_TYPE, (char*)&so_type, &so_type_len);
    print(MES::_inf, "SO_TYPE=" + std::to_string(so_type) + " (1=SOCK_STREAM)");

    int so_protocol = 0;
    int so_protocol_len = sizeof(so_protocol);
    getsockopt(handle, SOL_SOCKET, SO_PROTOCOL_INFO, (char*)&so_protocol, &so_protocol_len);
    print(MES::_inf, "SO_PROTOCOL 检查完成");

    // 检查是否非阻塞
    u_long mode = 0;
    ioctlsocket(handle, FIONBIO, &mode);
    print(MES::_inf, "非阻塞模式=" + std::to_string(mode) + " (0=阻塞)");

    // 连接
    struct sockaddr_in target;
    std::memset(&target, 0, sizeof(target));
    target.sin_family = AF_INET;
    target.sin_port = htons(20001);
    target.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    print(MES::_inf, "准备连接...");
    int connect_result = ::connect(handle, (sockaddr*)&target, sizeof(target));
    print(MES::_inf, "connect 结果=" + std::to_string(connect_result) + " WSAGetLastError=" + std::to_string(WSAGetLastError()));

    if (connect_result == 0) {
        print(MES::_inf, "连接成功！");
    } else {
        print(MES::_err, "连接失败！");
    }

    server_thread.join();

    sock.close();
    closesocket(server_sock);

    print(MES::_inf, "\n=== 测试完成 ===");
    return 0;
}