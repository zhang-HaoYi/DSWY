/**
 * @file test_platform_socket.cpp
 * @brief 对比 platform::detail::create_socket 和原始 Winsock API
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
    print(MES::_inf, "=== platform socket 对比测试 ===");

    network::network_init init;

    // 测试 1: 使用原始 Winsock API 创建服务器
    print(MES::_inf, "\n--- 测试 1: 原始 Winsock API 服务器 ---");
    {
        SOCKET server_sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        print(MES::_inf, "原始服务器 socket handle=" + std::to_string(server_sock));

        int optval = 1;
        setsockopt(server_sock, SOL_SOCKET, SO_REUSEADDR, (const char*)&optval, sizeof(optval));

        struct sockaddr_in saddr;
        std::memset(&saddr, 0, sizeof(saddr));
        saddr.sin_family = AF_INET;
        saddr.sin_addr.s_addr = htonl(INADDR_ANY);
        saddr.sin_port = htons(19997);

        int bind_result = ::bind(server_sock, (sockaddr*)&saddr, sizeof(saddr));
        print(MES::_inf, "原始 bind 结果=" + std::to_string(bind_result));

        int listen_result = ::listen(server_sock, 5);
        print(MES::_inf, "原始 listen 结果=" + std::to_string(listen_result));

        std::thread server_thread([server_sock]() {
            print(MES::_inf, "原始服务器线程启动");
            struct sockaddr_in caddr;
            int len = sizeof(caddr);
            SOCKET client = ::accept(server_sock, (sockaddr*)&caddr, &len);
            print(MES::_inf, "原始 accept 结果=" + std::to_string(client));
            if (client != INVALID_SOCKET) {
                closesocket(client);
            }
            print(MES::_inf, "原始服务器线程结束");
        });

        std::this_thread::sleep_for(std::chrono::milliseconds(500));

        SOCKET client_sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        struct sockaddr_in target;
        std::memset(&target, 0, sizeof(target));
        target.sin_family = AF_INET;
        target.sin_port = htons(19997);
        target.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        int connect_result = ::connect(client_sock, (sockaddr*)&target, sizeof(target));
        print(MES::_inf, "原始 connect 结果=" + std::to_string(connect_result) + " error=" + std::to_string(WSAGetLastError()));

        server_thread.join();
        closesocket(client_sock);
        closesocket(server_sock);
    }

    // 测试 2: 使用 platform::detail::create_socket 创建服务器
    print(MES::_inf, "\n--- 测试 2: platform::detail::create_socket 服务器 ---");
    {
        auto server_sock = network::platform::detail::create_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        print(MES::_inf, "platform 服务器 socket handle=" + std::to_string(server_sock));
        print(MES::_inf, "platform socket 是否有效: " + std::string(server_sock == SOCKET_INVALID ? "无效" : "有效"));

        // 检查 socket 类型
        SOCKET raw_handle = static_cast<SOCKET>(server_sock);
        int socket_type = 0;
        int type_len = sizeof(socket_type);
        getsockopt(raw_handle, SOL_SOCKET, SO_TYPE, (char*)&socket_type, &type_len);
        print(MES::_inf, "platform socket SO_TYPE=" + std::to_string(socket_type) + " (1=SOCK_STREAM)");

        int optval = 1;
        setsockopt(raw_handle, SOL_SOCKET, SO_REUSEADDR, (const char*)&optval, sizeof(optval));

        struct sockaddr_in saddr;
        std::memset(&saddr, 0, sizeof(saddr));
        saddr.sin_family = AF_INET;
        saddr.sin_addr.s_addr = htonl(INADDR_ANY);
        saddr.sin_port = htons(19998);

        auto bind_result = network::platform::detail::bind_socket(server_sock, &saddr, sizeof(saddr));
        print(MES::_inf, "platform bind 结果: " + std::to_string(bind_result.success) + " error=" + std::to_string(bind_result.error_code));

        auto listen_result = network::platform::detail::listen_socket(server_sock, 5);
        print(MES::_inf, "platform listen 结果: " + std::to_string(listen_result.success) + " error=" + std::to_string(listen_result.error_code));

        std::thread server_thread([server_sock]() {
            print(MES::_inf, "platform 服务器线程启动");
            struct sockaddr_in caddr;
            size_t len = sizeof(caddr);
            auto client = network::platform::detail::accept_socket(server_sock, &caddr, &len);
            print(MES::_inf, "platform accept 结果=" + std::to_string(client));
            if (client != SOCKET_INVALID) {
                network::platform::detail::close_socket(client);
            }
            print(MES::_inf, "platform 服务器线程结束");
        });

        std::this_thread::sleep_for(std::chrono::milliseconds(500));

        SOCKET client_sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        struct sockaddr_in target;
        std::memset(&target, 0, sizeof(target));
        target.sin_family = AF_INET;
        target.sin_port = htons(19998);
        target.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        int connect_result = ::connect(client_sock, (sockaddr*)&target, sizeof(target));
        print(MES::_inf, "platform connect 结果=" + std::to_string(connect_result) + " error=" + std::to_string(WSAGetLastError()));

        server_thread.join();
        closesocket(client_sock);
        network::platform::detail::close_socket(server_sock);
    }

    print(MES::_inf, "\n=== 测试完成 ===");
    return 0;
}