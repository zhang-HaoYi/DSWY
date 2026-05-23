/**
 * @file test_network.cpp
 * @brief 网络模块测试
 * 
 * 测试网络模块的基本功能：
 * - 网络初始化
 * - TCP客户端/服务器
 * - UDP通信
 */

#include <mylib/network/network.hpp>
#include <mylib/message/print.hpp>
#include <iostream>
#include <thread>
#include <chrono>

void test_network_init() {
    print(MES::_inf, "\n----- 测试网络初始化 -----");
    
    if (network::init()) {
        print(MES::_inf, "网络子系统初始化成功");
    } else {
        print(MES::_err, "网络子系统初始化失败");
    }
}

void test_address() {
    print(MES::_inf, "\n----- 测试地址类型 -----");
    
    network::ipv4_address addr1(192, 168, 1, 1, 8080);
    print(MES::_inf, "地址1: " + addr1.to_string());
    
    network::ipv4_address addr2("127.0.0.1:3000");
    print(MES::_inf, "地址2: " + addr2.to_string());
    
    network::ipv4_address any_addr = network::ipv4_address::any(12345);
    print(MES::_inf, "任意地址: " + any_addr.to_string());
    
    network::ipv4_address loopback = network::ipv4_address::loopback(80);
    print(MES::_inf, "回环地址: " + loopback.to_string());
}

void test_udp_socket() {
    print(MES::_inf, "\n----- 测试UDP套接字 -----");
    
    network::udp_socket udp;
    auto result = udp.bind(12345);
    
    if (result.success) {
        print(MES::_inf, "UDP套接字绑定成功，端口: " + std::to_string(udp.get_bound_port()));
        udp.unbind();
    } else {
        print(MES::_err, "UDP套接字绑定失败: " + result.error_message);
    }
}

void test_tcp_client() {
    print(MES::_inf, "\n----- 测试TCP客户端 -----");
    
    network::tcp_client client;
    print(MES::_inf, "TCP客户端创建成功");
    
    // 尝试连接（这里连接本地回环地址的测试端口）
    print(MES::_inf, "尝试连接 127.0.0.1:8888...");
    auto result = client.connect("127.0.0.1", 8888);
    
    if (result.success) {
        print(MES::_inf, "TCP连接成功");
        client.disconnect();
    } else {
        print(MES::_war, "TCP连接失败（可能服务器未启动）: " + result.error_message);
    }
}

void test_tcp_server() {
    print(MES::_inf, "\n----- 测试TCP服务器 -----");
    
    network::tcp_server server;
    
    // 设置回调
    server.set_on_client_connected([](network::handle_type, const network::address& addr) {
        print(MES::_inf, "客户端连接: " + addr.to_string());
    });
    
    server.set_on_client_disconnected([](network::handle_type) {
        print(MES::_inf, "客户端断开连接");
    });
    
    server.set_on_data_received([](network::handle_type, const uint8_t* data, size_t len) {
        std::string msg(reinterpret_cast<const char*>(data), len);
        print(MES::_inf, "收到数据: " + msg);
    });
    
    print(MES::_inf, "启动TCP服务器，监听端口 9999...");
    auto result = server.listen(9999);
    
    if (result.success) {
        print(MES::_inf, "TCP服务器启动成功");
        print(MES::_inf, "服务器运行中，3秒后停止...");
        std::this_thread::sleep_for(std::chrono::seconds(3));
        server.stop();
    } else {
        print(MES::_err, "TCP服务器启动失败: " + result.error_message);
    }
}

int main() {
    MES::get_console().set_console_utf8();
    
    print(MES::_inf, "========== 网络模块测试 ==========");
    
    test_network_init();
    test_address();
    test_udp_socket();
    test_tcp_client();
    test_tcp_server();
    
    print(MES::_inf, "\n========== 测试完成 ==========");
    return 0;
}
