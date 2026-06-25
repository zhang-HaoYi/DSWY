/**
 * @file test_tcpclient_flow.cpp
 * @brief 对比 tcp_client 流程和手动流程
 */

#include "network/network.hpp"
#include "message/print.hpp"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <thread>
#include <chrono>
#include <cstring>

// 手动模拟 tcp_client 流程
bool manual_tcp_client_flow(uint16_t port) {
    print(MES::_inf, "\n--- 手动模拟 tcp_client 流程 ---");

    // 1. 创建 socket（模拟 socket::open()）
    network::socket sock(network::protocol_type::tcp, network::socket_config{false, false, false, false, 0, 0, 0});
    auto open_result = sock.open();
    if (!open_result.success) {
        print(MES::_err, "手动流程: open 失败 - " + open_result.error_message);
        return false;
    }
    print(MES::_inf, "手动流程: socket opened, handle=" + std::to_string(sock.get_handle()));

    // 2. 构建地址（模拟 tcp_client::connect()）
    network::ipv4_address addr("127.0.0.1", port);
    struct sockaddr_in sock_addr;
    std::memset(&sock_addr, 0, sizeof(sock_addr));
    sock_addr.sin_family = AF_INET;
    sock_addr.sin_port = htons(addr.port);
    sock_addr.sin_addr.s_addr = htonl(addr.to_uint32());

    print(MES::_inf, "手动流程: 地址构造完成");
    print(MES::_inf, "手动流程: sin_family=" + std::to_string(sock_addr.sin_family));
    print(MES::_inf, "手动流程: sin_port=" + std::to_string(ntohs(sock_addr.sin_port)));
    print(MES::_inf, "手动流程: sin_addr.s_addr=0x" + std::to_string(ntohl(sock_addr.sin_addr.s_addr)));

    // 3. 连接（直接调用 ::connect）
    SOCKET handle = static_cast<SOCKET>(sock.get_handle());
    int connect_result = ::connect(handle, (sockaddr*)&sock_addr, sizeof(sock_addr));
    int error_code = WSAGetLastError();

    print(MES::_inf, "手动流程: connect 结果=" + std::to_string(connect_result));
    print(MES::_inf, "手动流程: WSAGetLastError=" + std::to_string(error_code));

    if (connect_result != 0) {
        print(MES::_err, "手动流程: 连接失败！");
        return false;
    }

    print(MES::_inf, "手动流程: 连接成功！");
    return true;
}

// 使用 tcp_client 类
bool tcp_client_class_flow(uint16_t port) {
    print(MES::_inf, "\n--- tcp_client 类流程 ---");

    network::tcp_client client;
    print(MES::_inf, "tcp_client: 构造完成");

    auto result = client.connect("127.0.0.1", port);
    print(MES::_inf, "tcp_client: connect 结果 - " + std::string(result.success ? "成功" : "失败: " + result.error_message));

    return result.success;
}

int main() {
    MES::get_console().set_console_utf8();
    print(MES::_inf, "=== tcp_client 流程对比测试 ===");

    network::network_init init;

    // 创建服务器
    auto server_sock = network::platform::detail::create_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int optval = 1;
    setsockopt(static_cast<SOCKET>(server_sock), SOL_SOCKET, SO_REUSEADDR, (const char*)&optval, sizeof(optval));

    struct sockaddr_in saddr;
    std::memset(&saddr, 0, sizeof(saddr));
    saddr.sin_family = AF_INET;
    saddr.sin_addr.s_addr = htonl(INADDR_ANY);
    saddr.sin_port = htons(19995);

    network::platform::detail::bind_socket(server_sock, &saddr, sizeof(saddr));
    network::platform::detail::listen_socket(server_sock, 5);
    print(MES::_inf, "服务器启动，端口 19995");

    // 服务器线程（接受 4 个连接）
    std::thread server_thread([server_sock]() {
        print(MES::_inf, "服务器线程启动");
        for (int i = 0; i < 4; ++i) {
            struct sockaddr_in caddr;
            size_t len = sizeof(caddr);
            auto c = network::platform::detail::accept_socket(server_sock, &caddr, &len);
            if (c != SOCKET_INVALID) {
                print(MES::_inf, "服务器接受连接 " + std::to_string(i + 1));
                char buf[256];
                int n = network::platform::detail::receive_socket(c, buf, sizeof(buf));
                if (n > 0) {
                    network::platform::detail::send_socket(c, buf, n);
                }
                network::platform::detail::close_socket(c);
            } else {
                print(MES::_err, "服务器 accept 失败");
            }
        }
        print(MES::_inf, "服务器线程结束");
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    // 测试 1: 手动流程
    bool manual_result = manual_tcp_client_flow(19995);
    if (manual_result) {
        // 发送数据测试
        network::socket sock(network::protocol_type::tcp);
        sock.open();
        struct sockaddr_in target;
        std::memset(&target, 0, sizeof(target));
        target.sin_family = AF_INET;
        target.sin_port = htons(19995);
        target.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        ::connect(static_cast<SOCKET>(sock.get_handle()), (sockaddr*)&target, sizeof(target));

        const char* msg = "Hello manual!";
        network::platform::detail::send_socket(sock.get_handle(), msg, strlen(msg));
        char buf[256];
        int n = network::platform::detail::receive_socket(sock.get_handle(), buf, sizeof(buf));
        if (n > 0) {
            print(MES::_inf, "手动流程收到回显: " + std::string(buf, n));
        }
        sock.close();
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    // 测试 2: tcp_client 类
    bool class_result = tcp_client_class_flow(19995);
    if (class_result) {
        network::tcp_client client;
        client.connect("127.0.0.1", 19995);
        const char* msg = "Hello tcp_client!";
        client.send_data(reinterpret_cast<const uint8_t*>(msg), strlen(msg));
        uint8_t buf[256];
        size_t received = 0;
        client.receive_data(buf, sizeof(buf), received);
        if (received > 0) {
            print(MES::_inf, "tcp_client 收到回显: " + std::string(reinterpret_cast<char*>(buf), received));
        }
        client.disconnect();
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    // 测试 3: 再次手动流程（确认没有累积问题）
    bool manual_result2 = manual_tcp_client_flow(19995);

    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    // 测试 4: 再次 tcp_client 类
    bool class_result2 = tcp_client_class_flow(19995);

    server_thread.join();
    network::platform::detail::close_socket(server_sock);

    print(MES::_inf, "\n=== 测试结果 ===");
    print(MES::_inf, "手动流程 1: " + std::string(manual_result ? "成功" : "失败"));
    print(MES::_inf, "tcp_client 1: " + std::string(class_result ? "成功" : "失败"));
    print(MES::_inf, "手动流程 2: " + std::string(manual_result2 ? "成功" : "失败"));
    print(MES::_inf, "tcp_client 2: " + std::string(class_result2 ? "成功" : "失败"));

    return 0;
}