/**
 * @file test_socket_open_after_first.cpp
 * @brief 在第一个客户端处理后，使用 socket::open() 创建 socket 并连接
 */

#include "network/network.hpp"
#include "message/print.hpp"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <chrono>
#include <cstring>

int main() {
    MES::get_console().set_console_utf8();
    print(MES::_inf, "=== socket::open() 在第一个客户端处理后 ===");

    network::network_init init;

    // 创建服务器
    SOCKET server_sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int optval = 1;
    setsockopt(server_sock, SOL_SOCKET, SO_REUSEADDR, (const char*)&optval, sizeof(optval));

    struct sockaddr_in saddr;
    std::memset(&saddr, 0, sizeof(saddr));
    saddr.sin_family = AF_INET;
    saddr.sin_addr.s_addr = htonl(INADDR_ANY);
    saddr.sin_port = htons(20006);

    ::bind(server_sock, (sockaddr*)&saddr, sizeof(saddr));
    ::listen(server_sock, 5);
    print(MES::_inf, "服务器启动，端口 20006");

    // 第一个客户端（原始 Winsock API）
    print(MES::_inf, "\n--- 第一个客户端 ---");
    SOCKET client1_sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in target1;
    std::memset(&target1, 0, sizeof(target1));
    target1.sin_family = AF_INET;
    target1.sin_port = htons(20006);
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

    // 第二个客户端：使用 socket::open() 创建 socket，然后直接调用 ::connect()
    print(MES::_inf, "\n--- 第二个客户端（socket::open() + ::connect）---");
    network::socket sock2(network::protocol_type::tcp, network::socket_config{false, false, false, false, 0, 0, 0});
    auto open_result = sock2.open();
    print(MES::_inf, "socket::open() 结果: " + std::to_string(open_result.success));
    print(MES::_inf, "socket handle=" + std::to_string(sock2.get_handle()));

    struct sockaddr_in target2;
    std::memset(&target2, 0, sizeof(target2));
    target2.sin_family = AF_INET;
    target2.sin_port = htons(20006);
    target2.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    print(MES::_inf, "准备连接...");
    SOCKET handle2 = static_cast<SOCKET>(sock2.get_handle());
    int connect_result2 = ::connect(handle2, (sockaddr*)&target2, sizeof(target2));
    print(MES::_inf, "connect 结果=" + std::to_string(connect_result2) + " WSAGetLastError=" + std::to_string(WSAGetLastError()));

    if (connect_result2 == 0) {
        print(MES::_inf, "第二个客户端（socket::open() + ::connect）连接成功！");

        struct sockaddr_in caddr2;
        int len2 = sizeof(caddr2);
        SOCKET server_client2 = ::accept(server_sock, (sockaddr*)&caddr2, &len2);
        print(MES::_inf, "服务器 accept 2 结果=" + std::to_string(server_client2));
        closesocket(server_client2);
    } else {
        print(MES::_err, "第二个客户端（socket::open() + ::connect）连接失败！");
    }

    sock2.close();
    closesocket(server_sock);

    print(MES::_inf, "\n=== 测试完成 ===");
    return 0;
}