/**
 * @file test_tcpclient_direct.cpp
 * @brief 直接测试 tcp_client + tcp_server
 */

#include "network/network.hpp"
#include "message/print.hpp"
#include <thread>
#include <chrono>
#include <cstring>

int main() {
    MES::get_console().set_console_utf8();
    print(MES::_inf, "=== tcp_client + tcp_server 测试 ===");

    network::network_init init;

    network::tcp_server server;
    server.set_on_data_received([](network::handle_type client, const uint8_t* data, size_t len) {
        print(MES::_inf, "收到: " + std::string(reinterpret_cast<const char*>(data), len));
        network::platform::detail::send_socket(client, reinterpret_cast<const char*>(data), len);
    });

    print(MES::_inf, "启动服务器，端口 19994...");
    auto listen_r = server.listen(19994, "0.0.0.0");
    print(MES::_inf, "listen: " + std::string(listen_r.success ? "成功" : "失败: " + listen_r.error_message));

    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    network::tcp_client client;
    print(MES::_inf, "客户端连接 127.0.0.1:19994...");
    auto connect_r = client.connect("127.0.0.1", 19994);
    print(MES::_inf, "connect: " + std::string(connect_r.success ? "成功" : "失败: " + connect_r.error_message +
          " code=" + std::to_string(connect_r.error_code)));

    if (connect_r.success) {
        const char* msg = "Hello tcp_client!";
        client.send_data(reinterpret_cast<const uint8_t*>(msg), strlen(msg));

        uint8_t buf[256];
        size_t received = 0;
        auto recv_r = client.receive_data(buf, sizeof(buf), received);
        if (recv_r.success && received > 0) {
            print(MES::_inf, "收到回显: " + std::string(reinterpret_cast<char*>(buf), received));
        }

        client.disconnect();
    }

    server.stop();
    print(MES::_inf, "=== 测试完成 ===");
    return 0;
}
