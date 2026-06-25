/**
 * @file test_tcp_connect.cpp
 * @brief 最小 TCP 连接测试
 */

#include "network/network.hpp"
#include "message/print.hpp"
#include <iostream>
#include <thread>
#include <chrono>
#include <cstring>

int main() {
    MES::get_console().set_console_utf8();
    print(MES::_inf, "=== TCP 连接测试 ===");

    network::network_init init;

    // 创建 TCP 服务器
    network::tcp_server server;
    server.set_on_data_received([](network::handle_type client, const uint8_t* data, size_t len) {
        print(MES::_inf, "服务器收到: " + std::string(reinterpret_cast<const char*>(data), len));
        // 回显
        network::platform::detail::send_socket(client, reinterpret_cast<const char*>(data), len);
    });

    print(MES::_inf, "启动服务器，端口 19999...");
    auto listen_result = server.listen(19999, "0.0.0.0");
    if (!listen_result.success) {
        print(MES::_err, "监听失败: " + listen_result.error_message);
        return 1;
    }
    print(MES::_inf, "服务器启动成功");

    // 等待 accept 线程就绪
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    // 创建 TCP 客户端
    network::tcp_client client;
    print(MES::_inf, "客户端尝试连接 127.0.0.1:19999...");
    auto connect_result = client.connect("127.0.0.1", 19999);

    if (connect_result.success) {
        print(MES::_inf, "连接成功！");

        const char* msg = "Hello TCP!";
        client.send_data(reinterpret_cast<const uint8_t*>(msg), strlen(msg));
        print(MES::_inf, "已发送: " + std::string(msg));

        uint8_t buf[256];
        size_t received = 0;
        auto recv_result = client.receive_data(buf, sizeof(buf), received);
        if (recv_result.success && received > 0) {
            print(MES::_inf, "收到回显: " + std::string(reinterpret_cast<char*>(buf), received));
        }

        client.disconnect();
    } else {
        print(MES::_err, "连接失败: " + connect_result.error_message);
    }

    server.stop();
    print(MES::_inf, "=== 测试完成 ===");
    return 0;
}
