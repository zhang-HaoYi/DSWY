/**
 * @file test_tcp_minimal.cpp
 * @brief 最小 TCP 封装测试 — 逐步定位问题
 */

#include "network/network.hpp"
#include "message/print.hpp"
#include <thread>
#include <chrono>
#include <cstring>

int main() {
    MES::get_console().set_console_utf8();
    print(MES::_inf, "=== 最小 TCP 封装测试 ===");

    network::network_init init;

    // === 步骤1：直接使用 platform API ===
    print(MES::_inf, "\n--- 步骤1：直接使用 platform API ---");

    auto sock = network::platform::detail::create_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == SOCKET_INVALID) {
        print(MES::_err, "创建 socket 失败");
        return 1;
    }
    print(MES::_inf, "socket 创建成功，handle=" + std::to_string(sock));

    int optval = 1;
#if NETWORK_PLATFORM_WINDOWS
    setsockopt(static_cast<SOCKET>(sock), SOL_SOCKET, SO_REUSEADDR,
               (const char*)&optval, sizeof(optval));
#else
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &optval, sizeof(optval));
#endif

    struct sockaddr_in addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(19998);

    auto bind_result = network::platform::detail::bind_socket(sock, &addr, sizeof(addr));
    print(MES::_inf, "bind 结果: " + std::string(bind_result.success ? "成功" : "失败: " + bind_result.error_message));

    auto listen_result = network::platform::detail::listen_socket(sock, 5);
    print(MES::_inf, "listen 结果: " + std::string(listen_result.success ? "成功" : "失败: " + listen_result.error_message));

    // 服务器线程
    std::thread server_thread([sock]() {
        struct sockaddr_in client_addr;
        size_t addr_len = sizeof(client_addr);
        auto client = network::platform::detail::accept_socket(sock, &client_addr, &addr_len);
        if (client == SOCKET_INVALID) {
            print(MES::_err, "accept 失败");
            return;
        }
        print(MES::_inf, "accept 成功");

        char buf[256];
        int n = network::platform::detail::receive_socket(client, buf, sizeof(buf));
        if (n > 0) {
            print(MES::_inf, "收到: " + std::string(buf, n));
            network::platform::detail::send_socket(client, buf, n);
        }
        network::platform::detail::close_socket(client);
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    // 客户端
    auto client_sock = network::platform::detail::create_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in client_addr;
    std::memset(&client_addr, 0, sizeof(client_addr));
    client_addr.sin_family = AF_INET;
    client_addr.sin_port = htons(19998);
    client_addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    print(MES::_inf, "客户端尝试连接...");
    auto connect_result = network::platform::detail::connect_socket(client_sock, &client_addr, sizeof(client_addr));
    if (connect_result.success) {
        print(MES::_inf, "连接成功！");

        const char* msg = "Hello!";
        network::platform::detail::send_socket(client_sock, msg, strlen(msg));

        char buf[256];
        int n = network::platform::detail::receive_socket(client_sock, buf, sizeof(buf));
        if (n > 0) {
            print(MES::_inf, "收到回显: " + std::string(buf, n));
        }
    } else {
        print(MES::_err, "连接失败: " + connect_result.error_message +
              " (code=" + std::to_string(connect_result.error_code) + ")");
    }

    network::platform::detail::close_socket(client_sock);
    server_thread.join();
    network::platform::detail::close_socket(sock);

    // === 步骤2：使用 socket 类 ===
    print(MES::_inf, "\n--- 步骤2：使用 socket 类 ---");

    network::socket server_socket(network::protocol_type::tcp);
    auto open_result = server_socket.open();
    print(MES::_inf, "server_socket open: " + std::string(open_result.success ? "成功" : "失败: " + open_result.error_message));

    network::ipv4_address any_addr = network::ipv4_address::any(19997);
    print(MES::_inf, "绑定地址: " + any_addr.to_string());

    auto bind_r = server_socket.bind(any_addr);
    print(MES::_inf, "bind: " + std::string(bind_r.success ? "成功" : "失败: " + bind_r.error_message + " code=" + std::to_string(bind_r.error_code)));

    auto listen_r = network::platform::detail::listen_socket(server_socket.get_handle(), 5);
    print(MES::_inf, "listen: " + std::string(listen_r.success ? "成功" : "失败: " + listen_r.error_message));

    std::thread server_thread2([&server_socket]() {
        struct sockaddr_in caddr;
        size_t len = sizeof(caddr);
        auto c = network::platform::detail::accept_socket(server_socket.get_handle(), &caddr, &len);
        if (c != SOCKET_INVALID) {
            print(MES::_inf, "步骤2: accept 成功");
            char buf[256];
            int n = network::platform::detail::receive_socket(c, buf, sizeof(buf));
            if (n > 0) {
                print(MES::_inf, "步骤2 收到: " + std::string(buf, n));
                network::platform::detail::send_socket(c, buf, n);
            }
            network::platform::detail::close_socket(c);
        }
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    network::socket client_socket(network::protocol_type::tcp);
    client_socket.open();
    network::ipv4_address target("127.0.0.1", 19997);

    struct sockaddr_in target_addr;
    std::memset(&target_addr, 0, sizeof(target_addr));
    target_addr.sin_family = AF_INET;
    target_addr.sin_port = htons(target.port);
    target_addr.sin_addr.s_addr = htonl(target.to_uint32());

    print(MES::_inf, "步骤2 客户端连接 " + target.to_string() + "...");
    auto cr = network::platform::detail::connect_socket(client_socket.get_handle(), &target_addr, sizeof(target_addr));
    if (cr.success) {
        print(MES::_inf, "步骤2 连接成功");
        const char* msg = "Hello Socket!";
        network::platform::detail::send_socket(client_socket.get_handle(), msg, strlen(msg));
        char buf[256];
        int n = network::platform::detail::receive_socket(client_socket.get_handle(), buf, sizeof(buf));
        if (n > 0) {
            print(MES::_inf, "步骤2 收到回显: " + std::string(buf, n));
        }
    } else {
        print(MES::_err, "步骤2 连接失败: " + cr.error_message + " code=" + std::to_string(cr.error_code));
    }

    client_socket.close();
    server_thread2.join();
    server_socket.close();

    print(MES::_inf, "\n=== 测试完成 ===");
    return 0;
}
