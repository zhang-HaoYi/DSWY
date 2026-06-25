/**
 * @file test_compare_connect.cpp
 * @brief 精确对比 socket 类 vs tcp_client 连接差异
 */

#include "network/network.hpp"
#include "message/print.hpp"
#include <thread>
#include <chrono>
#include <cstring>

void raw_server(int port) {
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

    struct sockaddr_in caddr;
    size_t len = sizeof(caddr);
    auto c = network::platform::detail::accept_socket(s, &caddr, &len);
    if (c != SOCKET_INVALID) {
        char buf[256];
        int n = network::platform::detail::receive_socket(c, buf, sizeof(buf));
        if (n > 0) network::platform::detail::send_socket(c, buf, n);
        network::platform::detail::close_socket(c);
    }
    network::platform::detail::close_socket(s);
}

int main() {
    MES::get_console().set_console_utf8();
    print(MES::_inf, "=== 对比测试 ===");
    network::network_init init;

    // 测试 A：socket 类 + connect_socket（已知成功）
    {
        print(MES::_inf, "\n--- 测试 A：socket 类直接连接 ---");
        std::thread srv([]{ raw_server(20010); });
        std::this_thread::sleep_for(std::chrono::milliseconds(200));

        network::socket s(network::protocol_type::tcp);
        s.open();
        print(MES::_inf, "A: socket handle=" + std::to_string(s.get_handle()));

        struct sockaddr_in target;
        std::memset(&target, 0, sizeof(target));
        target.sin_family = AF_INET;
        target.sin_port = htons(20010);
        target.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        auto r = network::platform::detail::connect_socket(s.get_handle(), &target, sizeof(target));
        print(MES::_inf, "A: connect=" + std::to_string(r.success));

        if (r.success) {
            const char* msg = "testA";
            network::platform::detail::send_socket(s.get_handle(), msg, strlen(msg));
            char buf[256];
            int n = network::platform::detail::receive_socket(s.get_handle(), buf, sizeof(buf));
            if (n > 0) print(MES::_inf, "A: 收到=" + std::string(buf, n));
        }
        s.close();
        srv.join();
    }

    // 测试 B：socket 类 + open() + 手动 connect_socket（模拟 tcp_client 路径）
    {
        print(MES::_inf, "\n--- 测试 B：模拟 tcp_client 路径 ---");
        std::thread srv([]{ raw_server(20011); });
        std::this_thread::sleep_for(std::chrono::milliseconds(200));

        network::socket s(network::protocol_type::tcp);
        // 模拟 tcp_client::connect 中的状态检查
        if (s.get_state() == network::socket_state::closed) {
            auto open_r = s.open();
            print(MES::_inf, "B: open=" + std::to_string(open_r.success) + " handle=" + std::to_string(s.get_handle()));
        }

        struct sockaddr_in target;
        std::memset(&target, 0, sizeof(target));
        target.sin_family = AF_INET;
        target.sin_port = htons(20011);
        target.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        print(MES::_inf, "B: connect_socket...");
        auto r = network::platform::detail::connect_socket(s.get_handle(), &target, sizeof(target));
        print(MES::_inf, "B: connect=" + std::to_string(r.success));

        if (r.success) {
            const char* msg = "testB";
            network::platform::detail::send_socket(s.get_handle(), msg, strlen(msg));
            char buf[256];
            int n = network::platform::detail::receive_socket(s.get_handle(), buf, sizeof(buf));
            if (n > 0) print(MES::_inf, "B: 收到=" + std::string(buf, n));
        }
        s.close();
        srv.join();
    }

    // 测试 C：tcp_client（已知失败）
    {
        print(MES::_inf, "\n--- 测试 C：tcp_client ---");
        std::thread srv([]{ raw_server(20012); });
        std::this_thread::sleep_for(std::chrono::milliseconds(200));

        network::tcp_client client;
        print(MES::_inf, "C: tcp_client handle=" + std::to_string(client.get_handle()));
        auto r = client.connect("127.0.0.1", 20012);
        print(MES::_inf, "C: connect=" + std::to_string(r.success));
        client.close();
        srv.join();
    }

    print(MES::_inf, "\n=== 对比完成 ===");
    return 0;
}
