/**
 * @file test_debug_accept.cpp
 * @brief 调试 tcp_client 连接问题
 */

#include "network/network.hpp"
#include "message/print.hpp"
#include <thread>
#include <chrono>
#include <cstring>

int main() {
    MES::get_console().set_console_utf8();
    print(MES::_inf, "=== 调试 tcp_client ===");
    network::network_init init;

    // 创建服务器
    auto s = network::platform::detail::create_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int opt = 1;
    setsockopt(static_cast<SOCKET>(s), SOL_SOCKET, SO_REUSEADDR, (const char*)&opt, sizeof(opt));

    struct sockaddr_in addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(20020);

    auto br = network::platform::detail::bind_socket(s, &addr, sizeof(addr));
    print(MES::_inf, "bind: " + std::to_string(br.success) + " " + br.error_message);
    auto lr = network::platform::detail::listen_socket(s, 5);
    print(MES::_inf, "listen: " + std::to_string(lr.success) + " " + lr.error_message);

    std::thread srv([s]() {
        struct sockaddr_in caddr;
        size_t len = sizeof(caddr);
        print(MES::_inf, "服务器等待 accept...");
        auto c = network::platform::detail::accept_socket(s, &caddr, &len);
        print(MES::_inf, "accept 返回: handle=" + std::to_string(c));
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

    std::this_thread::sleep_for(std::chrono::milliseconds(300));

    // 先用 raw API 确认服务器正常
    print(MES::_inf, "\n--- 测试 raw 连接 ---");
    auto cs = network::platform::detail::create_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in target;
    std::memset(&target, 0, sizeof(target));
    target.sin_family = AF_INET;
    target.sin_port = htons(20020);
    target.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    auto cr = network::platform::detail::connect_socket(cs, &target, sizeof(target));
    print(MES::_inf, "raw connect: " + std::to_string(cr.success));

    if (cr.success) {
        const char* msg = "raw";
        network::platform::detail::send_socket(cs, msg, strlen(msg));
        char buf[256];
        int n = network::platform::detail::receive_socket(cs, buf, sizeof(buf));
        if (n > 0) print(MES::_inf, "raw 收到: " + std::string(buf, n));
    }
    network::platform::detail::close_socket(cs);

    srv.join();
    network::platform::detail::close_socket(s);

    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    // 用 tcp_client 连接
    print(MES::_inf, "\n--- 测试 tcp_client ---");

    // 先测试不带 SO_REUSEADDR 的 socket
    print(MES::_inf, "\n--- 测试 socket 不带 reuse_address ---");
    auto s2 = network::platform::detail::create_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    // 不设置 SO_REUSEADDR
    struct sockaddr_in addr2;
    std::memset(&addr2, 0, sizeof(addr2));
    addr2.sin_family = AF_INET;
    addr2.sin_addr.s_addr = htonl(INADDR_ANY);
    addr2.sin_port = htons(20021);

    network::platform::detail::bind_socket(s2, &addr2, sizeof(addr2));
    network::platform::detail::listen_socket(s2, 5);

    std::thread srv2([s2]() {
        struct sockaddr_in caddr;
        size_t len = sizeof(caddr);
        print(MES::_inf, "服务器2等待 accept...");
        auto c = network::platform::detail::accept_socket(s2, &caddr, &len);
        print(MES::_inf, "accept2 返回: handle=" + std::to_string(c));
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

    std::this_thread::sleep_for(std::chrono::milliseconds(300));

    // 创建 socket 并手动设置 SO_REUSEADDR（模拟 socket::open() 的行为）
    network::socket test_sock(network::protocol_type::tcp);
    test_sock.open();  // 这会设置 SO_REUSEADDR
    print(MES::_inf, "socket open handle=" + std::to_string(test_sock.get_handle()));

    struct sockaddr_in target2;
    std::memset(&target2, 0, sizeof(target2));
    target2.sin_family = AF_INET;
    target2.sin_port = htons(20021);
    target2.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    auto cr2 = network::platform::detail::connect_socket(test_sock.get_handle(), &target2, sizeof(target2));
    print(MES::_inf, "socket+reuse_address connect: " + std::to_string(cr2.success));
    if (cr2.success) {
        const char* msg = "sock_reuse";
        network::platform::detail::send_socket(test_sock.get_handle(), msg, strlen(msg));
        char buf[256];
        int n = network::platform::detail::receive_socket(test_sock.get_handle(), buf, sizeof(buf));
        if (n > 0) print(MES::_inf, "收到: " + std::string(buf, n));
    }
    test_sock.close();
    srv2.join();
    network::platform::detail::close_socket(s2);

    print(MES::_inf, "\n=== 调试完成 ===");
    return 0;
}
