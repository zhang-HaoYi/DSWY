/**
 * @file test_socket_creation.cpp
 * @brief 对比 socket::open() 和原始 Winsock API 创建的 socket
 */

#include "network/network.hpp"
#include "message/print.hpp"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <cstring>

int main() {
    MES::get_console().set_console_utf8();
    print(MES::_inf, "=== Socket 创建对比测试 ===");

    network::network_init init;

    // 创建服务器
    auto server_sock = network::platform::detail::create_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int optval = 1;
    setsockopt(static_cast<SOCKET>(server_sock), SOL_SOCKET, SO_REUSEADDR, (const char*)&optval, sizeof(optval));

    struct sockaddr_in saddr;
    std::memset(&saddr, 0, sizeof(saddr));
    saddr.sin_family = AF_INET;
    saddr.sin_addr.s_addr = htonl(INADDR_ANY);
    saddr.sin_port = htons(19994);

    network::platform::detail::bind_socket(server_sock, &saddr, sizeof(saddr));
    network::platform::detail::listen_socket(server_sock, 5);
    print(MES::_inf, "服务器启动，端口 19994");

    // 测试 1: 原始 Winsock API 创建 socket
    print(MES::_inf, "\n--- 测试 1: 原始 Winsock API ---");
    SOCKET raw_sock1 = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    print(MES::_inf, "raw_sock1 handle=" + std::to_string(raw_sock1));

    // 检查 socket 状态
    int raw_error = 0;
    int raw_error_len = sizeof(raw_error);
    getsockopt(raw_sock1, SOL_SOCKET, SO_ERROR, (char*)&raw_error, &raw_error_len);
    print(MES::_inf, "raw_sock1 SO_ERROR=" + std::to_string(raw_error));

    // 检查是否非阻塞
    u_long raw_mode = 0;
    ioctlsocket(raw_sock1, FIONBIO, &raw_mode);
    print(MES::_inf, "raw_sock1 非阻塞模式=" + std::to_string(raw_mode) + " (0=阻塞)");

    // 连接测试
    struct sockaddr_in target1;
    std::memset(&target1, 0, sizeof(target1));
    target1.sin_family = AF_INET;
    target1.sin_port = htons(19994);
    target1.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    int connect_result1 = ::connect(raw_sock1, (sockaddr*)&target1, sizeof(target1));
    print(MES::_inf, "raw_sock1 connect 结果=" + std::to_string(connect_result1) +
          " WSAGetLastError=" + std::to_string(WSAGetLastError()));

    if (connect_result1 == 0) {
        print(MES::_inf, "raw_sock1 连接成功！");
        closesocket(raw_sock1);
    } else {
        print(MES::_err, "raw_sock1 连接失败！");
    }

    // 接受连接
    struct sockaddr_in caddr1;
    int len1 = sizeof(caddr1);
    SOCKET client1 = ::accept(static_cast<SOCKET>(server_sock), (sockaddr*)&caddr1, &len1);
    if (client1 != INVALID_SOCKET) {
        print(MES::_inf, "服务器接受了连接 1");
        closesocket(client1);
    }

    // 测试 2: socket::open() 创建 socket
    print(MES::_inf, "\n--- 测试 2: socket::open() ---");
    network::socket sock2(network::protocol_type::tcp, network::socket_config{false, false, false, false, 0, 0, 0});
    auto open_result = sock2.open();
    print(MES::_inf, "sock2 open 结果: " + std::to_string(open_result.success));
    print(MES::_inf, "sock2 handle=" + std::to_string(sock2.get_handle()));

    // 检查 socket 状态
    SOCKET sock2_handle = static_cast<SOCKET>(sock2.get_handle());
    int sock2_error = 0;
    int sock2_error_len = sizeof(sock2_error);
    getsockopt(sock2_handle, SOL_SOCKET, SO_ERROR, (char*)&sock2_error, &sock2_error_len);
    print(MES::_inf, "sock2 SO_ERROR=" + std::to_string(sock2_error));

    // 检查是否非阻塞
    u_long sock2_mode = 0;
    ioctlsocket(sock2_handle, FIONBIO, &sock2_mode);
    print(MES::_inf, "sock2 非阻塞模式=" + std::to_string(sock2_mode) + " (0=阻塞)");

    // 连接测试
    struct sockaddr_in target2;
    std::memset(&target2, 0, sizeof(target2));
    target2.sin_family = AF_INET;
    target2.sin_port = htons(19994);
    target2.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    int connect_result2 = ::connect(sock2_handle, (sockaddr*)&target2, sizeof(target2));
    print(MES::_inf, "sock2 connect 结果=" + std::to_string(connect_result2) +
          " WSAGetLastError=" + std::to_string(WSAGetLastError()));

    if (connect_result2 == 0) {
        print(MES::_inf, "sock2 连接成功！");
    } else {
        print(MES::_err, "sock2 连接失败！");
    }

    // 接受连接
    struct sockaddr_in caddr2;
    int len2 = sizeof(caddr2);
    SOCKET client2 = ::accept(static_cast<SOCKET>(server_sock), (sockaddr*)&caddr2, &len2);
    if (client2 != INVALID_SOCKET) {
        print(MES::_inf, "服务器接受了连接 2");
        closesocket(client2);
    }

    // 测试 3: 直接用 platform::detail::create_socket
    print(MES::_inf, "\n--- 测试 3: platform::detail::create_socket ---");
    auto sock3 = network::platform::detail::create_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    print(MES::_inf, "sock3 handle=" + std::to_string(sock3));

    // 检查 socket 状态
    SOCKET sock3_handle = static_cast<SOCKET>(sock3);
    int sock3_error = 0;
    int sock3_error_len = sizeof(sock3_error);
    getsockopt(sock3_handle, SOL_SOCKET, SO_ERROR, (char*)&sock3_error, &sock3_error_len);
    print(MES::_inf, "sock3 SO_ERROR=" + std::to_string(sock3_error));

    // 检查是否非阻塞
    u_long sock3_mode = 0;
    ioctlsocket(sock3_handle, FIONBIO, &sock3_mode);
    print(MES::_inf, "sock3 非阻塞模式=" + std::to_string(sock3_mode) + " (0=阻塞)");

    // 连接测试
    struct sockaddr_in target3;
    std::memset(&target3, 0, sizeof(target3));
    target3.sin_family = AF_INET;
    target3.sin_port = htons(19994);
    target3.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    int connect_result3 = ::connect(sock3_handle, (sockaddr*)&target3, sizeof(target3));
    print(MES::_inf, "sock3 connect 结果=" + std::to_string(connect_result3) +
          " WSAGetLastError=" + std::to_string(WSAGetLastError()));

    if (connect_result3 == 0) {
        print(MES::_inf, "sock3 连接成功！");
        network::platform::detail::close_socket(sock3);
    } else {
        print(MES::_err, "sock3 连接失败！");
    }

    // 接受连接
    struct sockaddr_in caddr3;
    int len3 = sizeof(caddr3);
    SOCKET client3 = ::accept(static_cast<SOCKET>(server_sock), (sockaddr*)&caddr3, &len3);
    if (client3 != INVALID_SOCKET) {
        print(MES::_inf, "服务器接受了连接 3");
        closesocket(client3);
    }

    closesocket(static_cast<SOCKET>(server_sock));
    print(MES::_inf, "\n=== 测试完成 ===");
    return 0;
}