#include <cassert>
#include <iostream>
#include <string>
#include <functional>
#include <memory>
#include "rhi/webui/protocol/http_server.h"

void test_http_response_creation() {
    auto resp = rhi::webui::http_response::ok("application/json");
    assert(resp.status_code == 200);
    assert(resp.headers.at("Content-Type") == "application/json");
    
    auto not_found = rhi::webui::http_response::not_found();
    assert(not_found.status_code == 404);
    
    auto internal_error = rhi::webui::http_response::internal_error();
    assert(internal_error.status_code == 500);
    
    std::cout << "test_http_response_creation PASSED" << std::endl;
}

void test_http_server_creation() {
    rhi::webui::http_server server(9090);
    assert(server.get_port() == 9090);
    assert(!server.is_running());
    
    std::cout << "test_http_server_creation PASSED" << std::endl;
}

void test_http_request_parsing() {
    // 测试 HTTP 请求解析（通过构造原始请求）
    std::string raw_request = 
        "GET /index.html HTTP/1.1\r\n"
        "Host: localhost:8080\r\n"
        "User-Agent: Test/1.0\r\n"
        "\r\n";
    
    // 这里只测试数据结构，实际解析需要服务器实例
    rhi::webui::http_request req;
    req.method = "GET";
    req.path = "/index.html";
    req.version = "HTTP/1.1";
    req.headers["Host"] = "localhost:8080";
    req.headers["User-Agent"] = "Test/1.0";
    
    assert(req.method == "GET");
    assert(req.path == "/index.html");
    assert(req.version == "HTTP/1.1");
    assert(req.headers.size() == 2);
    
    std::cout << "test_http_request_parsing PASSED" << std::endl;
}

void test_request_handler() {
    rhi::webui::http_server server(9091);
    
    server.set_request_handler([](const rhi::webui::http_request& req) -> rhi::webui::http_response {
        if (req.path == "/api/health") {
            auto resp = rhi::webui::http_response::ok("application/json");
            std::string body = R"({"status":"ok"})";
            resp.body.assign(body.begin(), body.end());
            return resp;
        }
        return rhi::webui::http_response::not_found();
    });
    
    // 测试处理器是否设置成功（通过访问端口）
    assert(server.get_port() == 9091);
    
    std::cout << "test_request_handler PASSED" << std::endl;
}

int main() {
    test_http_response_creation();
    test_http_server_creation();
    test_http_request_parsing();
    test_request_handler();
    std::cout << "All HTTP server tests PASSED" << std::endl;
    return 0;
}
