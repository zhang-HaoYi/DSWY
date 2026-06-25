/**
 * @file test_so_reuseaddr.cpp
 * @brief 测试 SO_REUSEADDR 对非阻塞 connect + select 的影响
 * 
 * 目标：验证 SO_REUSEADDR 是否会导致非阻塞 connect + select 失败
 */

#include "network/network.hpp"
#include "message/print.hpp"
#include <thread>
#include <chrono>
#include <cstring>

void simple_server(int port) {
    auto s = network::platform::detail::create_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int opt = 1;
    setsockopt(static_cast<SOCKET>(s), SOL_SOCKET, SO_REUSEADDR, (const char*)&opt, sizeof(opt));

    struct sockaddr_in addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);

    network::platform::detail::bind_socket(s, &addr, sizeof(addr));
    network::platform::detail::listen_socket(s, 5);

    print(MES::_inf, "服务器启动，端口 " + std::to_string(port));

    struct sockaddr_in caddr;
    size_t len = sizeof(caddr);
    auto c = network::platform::detail::accept_socket(s, &caddr, &len);
    if (c != SOCKET_INVALID) {
        print(MES::_inf, "服务器接受连接");
        char buf[256];
        int n = network::platform::detail::receive_socket(c, buf, sizeof(buf));
        if (n > 0) {
            print(MES::_inf, "服务器收到: " + std::string(buf, n));
            network::platform::detail::send_socket(c, buf, n);
        }
        network::platform::detail::close_socket(c);
    }
    network::platform::detail::close_socket(s);
}

int main() {
    MES::get_console().set_console_utf8();
    print(MES::_inf, "=== SO_REUSEADDR 对非阻塞 connect 的影响测试 ===");
    network::network_init init;

    // 测试 1：不设置 SO_REUSEADDR（已知成功）
    {
        print(MES::_inf, "\n--- 测试 1：不设置 SO_REUSEADDR ---");
        std::thread srv([]{ simple_server(40001); });
        std::this_thread::sleep_for(std::chrono::milliseconds(200));

        auto sock = network::platform::detail::create_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        print(MES::_inf, "socket handle=" + std::to_string(sock));

        // 设置非阻塞模式
        network::platform::detail::set_non_blocking(sock, true);

        struct sockaddr_in target;
        std::memset(&target, 0, sizeof(target));
        target.sin_family = AF_INET;
        target.sin_port = htons(40001);
        target.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        print(MES::_inf, "发起非阻塞连接...");
        auto r = network::platform::detail::connect_socket(sock, &target, sizeof(target));
        print(MES::_inf, "connect 结果: " + std::to_string(r.success) + " (code=" + std::to_string(r.error_code) + ")");

        if (!r.success && WSAGetLastError() == WSAEWOULDBLOCK) {
            fd_set write_fds;
            FD_ZERO(&write_fds);
            FD_SET(static_cast<SOCKET>(sock), &write_fds);

            struct timeval timeout;
            timeout.tv_sec = 5;
            timeout.tv_usec = 0;

            int select_result = select(0, nullptr, &write_fds, nullptr, &timeout);
            print(MES::_inf, "select 返回: " + std::to_string(select_result));

            if (select_result > 0 && FD_ISSET(static_cast<SOCKET>(sock), &write_fds)) {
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
        srv.join();
    }

    // 测试 2：设置 SO_REUSEADDR（关键测试）
    {
        print(MES::_inf, "\n--- 测试 2：设置 SO_REUSEADDR ---");
        std::thread srv([]{ simple_server(40002); });
        std::this_thread::sleep_for(std::chrono::milliseconds(200));

        auto sock = network::platform::detail::create_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        print(MES::_inf, "socket handle=" + std::to_string(sock));

        // 设置 SO_REUSEADDR
        int optval = 1;
        setsockopt(static_cast<SOCKET>(sock), SOL_SOCKET, SO_REUSEADDR, (const char*)&optval, sizeof(optval));
        print(MES::_inf, "已设置 SO_REUSEADDR");

        // 设置非阻塞模式
        network::platform::detail::set_non_blocking(sock, true);

        struct sockaddr_in target;
        std::memset(&target, 0, sizeof(target));
        target.sin_family = AF_INET;
        target.sin_port = htons(40002);
        target.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        print(MES::_inf, "发起非阻塞连接...");
        auto r = network::platform::detail::connect_socket(sock, &target, sizeof(target));
        print(MES::_inf, "connect 结果: " + std::to_string(r.success) + " (code=" + std::to_string(r.error_code) + ")");

        if (!r.success && WSAGetLastError() == WSAEWOULDBLOCK) {
            fd_set write_fds;
            FD_ZERO(&write_fds);
            FD_SET(static_cast<SOCKET>(sock), &write_fds);

            struct timeval timeout;
            timeout.tv_sec = 5;
            timeout.tv_usec = 0;

            int select_result = select(0, nullptr, &write_fds, nullptr, &timeout);
            print(MES::_inf, "select 返回: " + std::to_string(select_result));

            if (select_result > 0 && FD_ISSET(static_cast<SOCKET>(sock), &write_fds)) {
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
        srv.join();
    }

    // 测试 3：使用 socket 类（模拟 tcp_client）
    {
        print(MES::_inf, "\n--- 测试 3：使用 socket 类（默认设置 SO_REUSEADDR）---");
        std::thread srv([]{ simple_server(40003); });
        std::this_thread::sleep_for(std::chrono::milliseconds(200));

        network::socket s(network::protocol_type::tcp);
        s.open();
        print(MES::_inf, "socket 类 handle=" + std::to_string(s.get_handle()));
        print(MES::_inf, "socket::open() 默认设置 SO_REUSEADDR=true");

        // 设置非阻塞模式
        network::platform::detail::set_non_blocking(s.get_handle(), true);

        struct sockaddr_in target;
        std::memset(&target, 0, sizeof(target));
        target.sin_family = AF_INET;
        target.sin_port = htons(40003);
        target.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        print(MES::_inf, "发起非阻塞连接...");
        auto r = network::platform::detail::connect_socket(s.get_handle(), &target, sizeof(target));
        print(MES::_inf, "connect 结果: " + std::to_string(r.success) + " (code=" + std::to_string(r.error_code) + ")");

        if (!r.success && WSAGetLastError() == WSAEWOULDBLOCK) {
            fd_set write_fds;
            FD_ZERO(&write_fds);
            FD_SET(static_cast<SOCKET>(s.get_handle()), &write_fds);

            struct timeval timeout;
            timeout.tv_sec = 5;
            timeout.tv_usec = 0;

            int select_result = select(0, nullptr, &write_fds, nullptr, &timeout);
            print(MES::_inf, "select 返回: " + std::to_string(select_result));

            if (select_result > 0 && FD_ISSET(static_cast<SOCKET>(s.get_handle()), &write_fds)) {
                int sock_error = 0;
                int opt_len = sizeof(sock_error);
                getsockopt(static_cast<SOCKET>(s.get_handle()), SOL_SOCKET, SO_ERROR,
                           reinterpret_cast<char*>(&sock_error), &opt_len);
                print(MES::_inf, "SO_ERROR=" + std::to_string(sock_error));

                if (sock_error == 0) {
                    print(MES::_inf, "连接成功！");
                    network::platform::detail::set_non_blocking(s.get_handle(), false);
                    const char* msg = "test3";
                    network::platform::detail::send_socket(s.get_handle(), msg, strlen(msg));
                    char buf[256];
                    int n = network::platform::detail::receive_socket(s.get_handle(), buf, sizeof(buf));
                    if (n > 0) print(MES::_inf, "收到回显: " + std::string(buf, n));
                }
            } else if (select_result == 0) {
                print(MES::_err, "select 超时");
            }
        }

        s.close();
        srv.join();
    }

    print(MES::_inf, "\n=== 测试完成 ===");
    return 0;
}