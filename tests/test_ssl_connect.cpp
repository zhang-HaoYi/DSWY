// test_ssl_connect.cpp - 测试 SSL 连接
#include "network/tcp_client.hpp"
#include "network/network.hpp"
#include "network/core/http_connection.hpp"
#include "network/core/ssl_context.hpp"
#include "message/print.hpp"

#include <iostream>
#include <string>

int main() {
    print(MES::_inf, "===== SSL 连接测试 =====");

    // 初始化网络
    network::network_init init;

    // 测试 DNS 解析
    print(MES::_inf, "测试 DNS 解析...");
    network::tcp_client client;
    auto result = client.connect("cdn.ul.run", 443);
    if (result.ok()) {
        print(MES::_inf, "DNS + TCP 连接成功！");
        client.disconnect();
    } else {
        print(MES::_err, "DNS + TCP 连接失败: " + result.error_string());
        return 1;
    }

    // 测试 SSL 连接
    print(MES::_inf, "测试 SSL 连接...");
    network::http::http_connection_config config;
    config.host = "cdn.ul.run";
    config.port = 443;
    config.use_ssl = true;
    config.connect_timeout_ms = 10000;

    network::http::http_connection conn(config);
    if (conn.connect()) {
        print(MES::_inf, "SSL 连接成功！");
    } else {
        print(MES::_err, "SSL 连接失败");
        return 1;
    }

    print(MES::_inf, "所有测试通过！");
    return 0;
}
