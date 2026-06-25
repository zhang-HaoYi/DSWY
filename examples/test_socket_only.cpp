/**
 * @file test_socket_only.cpp
 * @brief 只用 socket 类测试 TCP 连接
 */

#include "network/network.hpp"
#include "message/print.hpp"
#include <thread>
#include <chrono>
#include <cstring>

int main() {
    MES::get_console().set_console_utf8();
    print(MES::_inf, "=== socket 类 TCP 测试 ===");

    network::network_init init;

    // 服务器
    network::socket server_sock(network::protocol_type::tcp);
    auto open_r = server_sock.open();
    print(MES::_inf, "server open: " + std::to_string(open_r.success) + " handle=" + std::to_string(server_sock.get_handle()));

    network::ipv4_address any_addr = network::ipv4_address::any(19996);
    auto bind_r = server_sock.bind(any_addr);
    print(MES::_inf, "bind: " + std::to_string(bind_r.success) + " code=" + std::to_string(bind_r.error_code) + " msg=" + bind_r.error_message);

    auto listen_r = network::platform::detail::listen_socket(server_sock.get_handle(), 5);
    print(MES::_inf, "listen: " + std::to_string(listen_r.success));

    std::thread server_thread([&server_sock]() {
        struct sockaddr_in caddr;
        size_t len = sizeof(caddr);
        auto c = network::platform::detail::accept_socket(server_sock.get_handle(), &caddr, &len);
        print(MES::_inf, "accept: " + std::to_string(c != SOCKET_INVALID));
        if (c != SOCKET_INVALID) {
            char buf[256];
            int n = network::platform::detail::receive_socket(c, buf, sizeof(buf));
            if (n > 0) {
                print(MES::_inf, "收到: " + std::string(buf, n));
                network::platform::detail::send_socket(c, buf, n);
            }
            network::platform::detail::close_socket(c);
        }
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    // 客户端 — 直接用 platform API，不用 socket 类
    print(MES::_inf, "\n--- 客户端: 直接 platform API ---");
    auto client_raw = network::platform::detail::create_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    print(MES::_inf, "raw client socket: " + std::to_string(client_raw));

    struct sockaddr_in target;
    std::memset(&target, 0, sizeof(target));
    target.sin_family = AF_INET;
    target.sin_port = htons(19996);
    target.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    auto cr = network::platform::detail::connect_socket(client_raw, &target, sizeof(target));
    print(MES::_inf, "raw connect: " + std::to_string(cr.success));

    if (cr.success) {
        const char* msg = "Hello Raw!";
        network::platform::detail::send_socket(client_raw, msg, strlen(msg));
        char buf[256];
        int n = network::platform::detail::receive_socket(client_raw, buf, sizeof(buf));
        if (n > 0) print(MES::_inf, "raw 收到回显: " + std::string(buf, n));
    }
    network::platform::detail::close_socket(client_raw);

    server_thread.join();
    server_sock.close();

    // 第二轮：用 socket 类作为客户端
    print(MES::_inf, "\n--- 客户端: socket 类 ---");

    network::socket server_sock2(network::protocol_type::tcp);
    server_sock2.open();
    server_sock2.bind(network::ipv4_address::any(19995));
    network::platform::detail::listen_socket(server_sock2.get_handle(), 5);

    std::thread server_thread2([&server_sock2]() {
        struct sockaddr_in caddr;
        size_t len = sizeof(caddr);
        auto c = network::platform::detail::accept_socket(server_sock2.get_handle(), &caddr, &len);
        print(MES::_inf, "accept2: " + std::to_string(c != SOCKET_INVALID));
        if (c != SOCKET_INVALID) {
            char buf[256];
            int n = network::platform::detail::receive_socket(c, buf, sizeof(buf));
            if (n > 0) {
                print(MES::_inf, "收到2: " + std::string(buf, n));
                network::platform::detail::send_socket(c, buf, n);
            }
            network::platform::detail::close_socket(c);
        }
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    network::socket client_sock(network::protocol_type::tcp);
    auto copen = client_sock.open();
    print(MES::_inf, "client open: " + std::to_string(copen.success) + " handle=" + std::to_string(client_sock.get_handle()));

    // 手动构建 sockaddr_in
    struct sockaddr_in target2;
    std::memset(&target2, 0, sizeof(target2));
    target2.sin_family = AF_INET;
    target2.sin_port = htons(19995);
    target2.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    print(MES::_inf, "socket 类 connect...");
    auto cr2 = network::platform::detail::connect_socket(client_sock.get_handle(), &target2, sizeof(target2));
    print(MES::_inf, "socket 类 connect 结果: " + std::to_string(cr2.success) + " code=" + std::to_string(cr2.error_code));

    if (cr2.success) {
        const char* msg = "Hello Socket!";
        network::platform::detail::send_socket(client_sock.get_handle(), msg, strlen(msg));
        char buf[256];
        int n = network::platform::detail::receive_socket(client_sock.get_handle(), buf, sizeof(buf));
        if (n > 0) print(MES::_inf, "socket 类收到回显: " + std::string(buf, n));
    }

    client_sock.close();
    server_thread2.join();
    server_sock2.close();

    print(MES::_inf, "\n=== 测试完成 ===");
    return 0;
}
