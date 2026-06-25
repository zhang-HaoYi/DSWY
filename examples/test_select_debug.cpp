/**
 * @file test_select_debug.cpp
 * @brief 调试 select 超时问题
 */

#include "network/network.hpp"
#include "message/print.hpp"
#include <thread>
#include <chrono>
#include <cstring>

int main() {
    MES::get_console().set_console_utf8();
    print(MES::_inf, "=== select 超时问题调试 ===");
    network::network_init init;

    // 创建服务器
    auto server_sock = network::platform::detail::create_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int opt = 1;
    setsockopt(static_cast<SOCKET>(server_sock), SOL_SOCKET, SO_REUSEADDR, (const char*)&opt, sizeof(opt));

    struct sockaddr_in saddr;
    std::memset(&saddr, 0, sizeof(saddr));
    saddr.sin_family = AF_INET;
    saddr.sin_addr.s_addr = htonl(INADDR_ANY);
    saddr.sin_port = htons(50001);

    network::platform::detail::bind_socket(server_sock, &saddr, sizeof(saddr));
    network::platform::detail::listen_socket(server_sock, 5);
    print(MES::_inf, "服务器启动，端口 50001");

    std::thread server_thread([server_sock]() {
        print(MES::_inf, "服务器线程启动，等待 accept...");
        struct sockaddr_in caddr;
        size_t len = sizeof(caddr);
        auto c = network::platform::detail::accept_socket(server_sock, &caddr, &len);
        if (c != SOCKET_INVALID) {
            print(MES::_inf, "服务器 accept 成功，handle=" + std::to_string(c));
            char buf[256];
            int n = network::platform::detail::receive_socket(c, buf, sizeof(buf));
            if (n > 0) {
                print(MES::_inf, "服务器收到: " + std::string(buf, n));
                network::platform::detail::send_socket(c, buf, n);
            }
            network::platform::detail::close_socket(c);
        } else {
            print(MES::_err, "服务器 accept 失败");
        }
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    // 测试 1：直接使用 platform API（不设置 SO_REUSEADDR）
    {
        print(MES::_inf, "\n--- 测试 1：不设置 SO_REUSEADDR ---");
        auto sock = network::platform::detail::create_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        print(MES::_inf, "客户端 socket handle=" + std::to_string(sock));

        network::platform::detail::set_non_blocking(sock, true);

        struct sockaddr_in target;
        std::memset(&target, 0, sizeof(target));
        target.sin_family = AF_INET;
        target.sin_port = htons(50001);
        target.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        auto r = network::platform::detail::connect_socket(sock, &target, sizeof(target));
        print(MES::_inf, "connect 结果: success=" + std::to_string(r.success) + " error_code=" + std::to_string(r.error_code));

        if (!r.success && r.error_code == WSAEWOULDBLOCK) {
            print(MES::_inf, "使用 select 等待...");

            fd_set write_fds;
            FD_ZERO(&write_fds);
            FD_SET(static_cast<SOCKET>(sock), &write_fds);

            struct timeval timeout;
            timeout.tv_sec = 3;
            timeout.tv_usec = 0;

            print(MES::_inf, "调用 select...");
            int select_result = select(0, nullptr, &write_fds, nullptr, &timeout);
            print(MES::_inf, "select 返回: " + std::to_string(select_result));

            if (select_result > 0) {
                int sock_error = 0;
                int opt_len = sizeof(sock_error);
                getsockopt(static_cast<SOCKET>(sock), SOL_SOCKET, SO_ERROR,
                           reinterpret_cast<char*>(&sock_error), &opt_len);
                print(MES::_inf, "SO_ERROR=" + std::to_string(sock_error));

                if (sock_error == 0) {
                    print(MES::_inf, "连接成功！");
                    network::platform::detail::set_non_blocking(sock, false);
                    const char* msg = "test1";
                    network::platform::detail::send_socket(sock, msg, strlen(msg));
                    char buf[256];
                    int n = network::platform::detail::receive_socket(sock, buf, sizeof(buf));
                    if (n > 0) print(MES::_inf, "收到回显: " + std::string(buf, n));
                }
            } else if (select_result == 0) {
                print(MES::_err, "select 超时");
            }
        }

        network::platform::detail::close_socket(sock);
    }

    // 测试 2：设置 SO_REUSEADDR
    {
        print(MES::_inf, "\n--- 测试 2：设置 SO_REUSEADDR ---");
        auto sock = network::platform::detail::create_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        print(MES::_inf, "客户端 socket handle=" + std::to_string(sock));

        // 设置 SO_REUSEADDR
        int optval = 1;
        setsockopt(static_cast<SOCKET>(sock), SOL_SOCKET, SO_REUSEADDR, (const char*)&optval, sizeof(optval));
        print(MES::_inf, "已设置 SO_REUSEADDR");

        network::platform::detail::set_non_blocking(sock, true);

        struct sockaddr_in target;
        std::memset(&target, 0, sizeof(target));
        target.sin_family = AF_INET;
        target.sin_port = htons(50001);
        target.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        auto r = network::platform::detail::connect_socket(sock, &target, sizeof(target));
        print(MES::_inf, "connect 结果: success=" + std::to_string(r.success) + " error_code=" + std::to_string(r.error_code));

        if (!r.success && r.error_code == WSAEWOULDBLOCK) {
            print(MES::_inf, "使用 select 等待...");

            fd_set write_fds;
            FD_ZERO(&write_fds);
            FD_SET(static_cast<SOCKET>(sock), &write_fds);

            struct timeval timeout;
            timeout.tv_sec = 3;
            timeout.tv_usec = 0;

            print(MES::_inf, "调用 select...");
            int select_result = select(0, nullptr, &write_fds, nullptr, &timeout);
            print(MES::_inf, "select 返回: " + std::to_string(select_result));

            if (select_result > 0) {
                int sock_error = 0;
                int opt_len = sizeof(sock_error);
                getsockopt(static_cast<SOCKET>(sock), SOL_SOCKET, SO_ERROR,
                           reinterpret_cast<char*>(&sock_error), &opt_len);
                print(MES::_inf, "SO_ERROR=" + std::to_string(sock_error));

                if (sock_error == 0) {
                    print(MES::_inf, "连接成功！");
                    network::platform::detail::set_non_blocking(sock, false);
                    const char* msg = "test2";
                    network::platform::detail::send_socket(sock, msg, strlen(msg));
                    char buf[256];
                    int n = network::platform::detail::receive_socket(sock, buf, sizeof(buf));
                    if (n > 0) print(MES::_inf, "收到回显: " + std::string(buf, n));
                }
            } else if (select_result == 0) {
                print(MES::_err, "select 超时");
            }
        }

        network::platform::detail::close_socket(sock);
    }

    server_thread.join();
    network::platform::detail::close_socket(server_sock);

    print(MES::_inf, "\n=== 测试完成 ===");
    return 0;
}