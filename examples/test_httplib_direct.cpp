/**
 * @file test_httplib_direct.cpp
 * @brief 直接使用 httplib 测试
 */

#include <httplib.h>
#include <iostream>
#include <thread>
#include <chrono>

int main() {
    std::cout << "=== httplib 直接测试 ===" << std::endl;

    // 启动服务器
    httplib::Server svr;

    svr.Get("/hello", [](const httplib::Request&, httplib::Response& res) {
        res.set_content("Hello, World!", "text/plain");
    });

    svr.Post("/echo", [](const httplib::Request& req, httplib::Response& res) {
        res.set_content(req.body, "text/plain");
    });

    std::thread server_thread([&svr]() {
        std::cout << "服务器启动，端口 18888..." << std::endl;
        svr.listen("0.0.0.0", 18888);
    });

    // 等待服务器启动
    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    // 创建客户端
    httplib::Client cli("127.0.0.1", 18888);

    // 测试 GET
    auto res = cli.Get("/hello");
    if (res) {
        std::cout << "GET /hello: " << res->status << " " << res->body << std::endl;
    } else {
        std::cout << "GET /hello 失败" << std::endl;
    }

    // 测试 POST
    auto res2 = cli.Post("/echo", "test data", "text/plain");
    if (res2) {
        std::cout << "POST /echo: " << res2->status << " " << res2->body << std::endl;
    } else {
        std::cout << "POST /echo 失败" << std::endl;
    }

    svr.stop();
    server_thread.join();

    std::cout << "=== 测试完成 ===" << std::endl;
    return 0;
}
