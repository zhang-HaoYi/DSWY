/**
 * @file test_http_api.cpp
 * @brief HTTP API 模块测试
 *
 * 测试 HTTP 模块的核心功能：
 * - URL 解析
 * - HTTP 请求/响应构建与解析
 * - Multipart 编码
 * - 重定向处理
 * - 鉴权
 * - HTTP 异常体系
 *
 * 注：http_client / http_server 集成测试依赖 TCP 层连接功能，
 *     待 TCP 连接问题修复后补充。
 */

#include "network/network.hpp"
#include "network/http_api.hpp"
#include "message/print.hpp"
#include <iostream>
#include <thread>
#include <chrono>
#include <cassert>

using namespace network::http;
using namespace network::api;

// ==================== URL 解析测试 ====================

void test_url_parser() {
    print(MES::_inf, "\n----- 测试 URL 解析器 -----");

    url u;
    assert(u.parse("http://example.com/path?query=value#frag"));
    assert(u.scheme == "http");
    assert(u.host == "example.com");
    assert(u.path == "/path");
    assert(u.query == "query=value");
    assert(u.fragment == "frag");
    print(MES::_inf, "URL 1 解析成功: " + u.to_string());

    assert(u.parse("https://api.example.com:8443/v1/users?page=1&limit=10"));
    assert(u.scheme == "https");
    assert(u.port == 8443);
    assert(u.path == "/v1/users");
    print(MES::_inf, "URL 2 解析成功: " + u.to_string());

    assert(u.parse("ftp://files.example.com/doc.pdf"));
    assert(u.scheme == "ftp");
    assert(u.host == "files.example.com");
    print(MES::_inf, "URL 3 解析成功: " + u.to_string());

    // URL 编码/解码
    std::string encoded = url::encode("hello world&foo=bar");
    std::string decoded = url::decode(encoded);
    assert(decoded == "hello world&foo=bar");
    print(MES::_inf, "URL 编码/解码测试通过");

    // 查询参数构建
    std::map<std::string, std::string> params = {{"key", "value"}, {"page", "1"}};
    std::string query_str = url::build_query(params);
    assert(!query_str.empty());
    print(MES::_inf, "查询字符串: " + query_str);
}

// ==================== HTTP 请求测试 ====================

void test_http_request() {
    print(MES::_inf, "\n----- 测试 HTTP 请求构建 -----");

    request req;
    req.set_method(method::get)
       .set_url("http://example.com/api/data")
       .set_header("Accept", "application/json")
       .set_query("format", "json");

    assert(req.method_ == method::get);
    assert(req.host == "example.com");
    assert(req.get_header("Accept") == "application/json");

    std::string raw = req.serialize_head();
    assert(raw.find("GET /api/data?format=json HTTP/1.1") != std::string::npos);
    assert(raw.find("Host: example.com") != std::string::npos);
    print(MES::_inf, "GET 请求序列化成功");

    // POST 请求
    request post_req;
    post_req.set_method(method::post)
            .set_url("http://api.example.com/users")
            .set_json(R"({"name":"test","age":25})");

    assert(post_req.body_type_ == body_type::text);
    assert(post_req.get_header("Content-Type") == "application/json");
    print(MES::_inf, "POST 请求构建成功");
}

// ==================== HTTP 解析测试 ====================

void test_http_parser() {
    print(MES::_inf, "\n----- 测试 HTTP 解析器 -----");

    // 解析请求
    std::string raw_req = "GET /index.html HTTP/1.1\r\n"
                          "Host: www.example.com\r\n"
                          "User-Agent: TestClient/1.0\r\n"
                          "Accept: text/html\r\n"
                          "\r\n";

    auto req = http_parser::parse_request(raw_req);
    assert(req.method_ == method::get);
    assert(req.url_ == "/index.html");
    assert(req.get_header("Host") == "www.example.com");
    print(MES::_inf, "HTTP 请求解析成功");

    // 解析响应
    std::string raw_resp = "HTTP/1.1 200 OK\r\n"
                           "Content-Type: text/html\r\n"
                           "Content-Length: 13\r\n"
                           "\r\n"
                           "Hello, World!";

    auto resp = http_parser::parse_response(raw_resp);
    assert(resp.status_code == 200);
    assert(resp.is_success());
    assert(resp.body == "Hello, World!");
    assert(resp.content_length() == 13);
    print(MES::_inf, "HTTP 响应解析成功");

    // 解析 404 响应
    std::string raw_404 = "HTTP/1.1 404 Not Found\r\n"
                          "Content-Length: 0\r\n"
                          "\r\n";

    auto resp_404 = http_parser::parse_response(raw_404);
    assert(resp_404.status_code == 404);
    assert(resp_404.is_client_error());
    print(MES::_inf, "404 响应解析成功");
}

// ==================== Multipart 测试 ====================

void test_multipart() {
    print(MES::_inf, "\n----- 测试 Multipart 编码 -----");

    multipart_encoder encoder;

    // 添加文本字段
    encoder.add_field(multipart_field::text("name", "test_file"));
    encoder.add_field(multipart_field::text("description", "测试文件"));

    // 添加文件字段（内存数据）
    std::string file_content = "Hello, this is test file content!";
    encoder.add_field(multipart_field::file("file", "test.txt",
        reinterpret_cast<const uint8_t*>(file_content.data()),
        file_content.size(),
        "text/plain"));

    // 编码
    auto encoded = encoder.encode();
    assert(!encoded.empty());

    std::string encoded_str(encoded.begin(), encoded.end());
    assert(encoded_str.find("--") != std::string::npos);
    assert(encoded_str.find("Content-Disposition: form-data; name=\"name\"") != std::string::npos);
    assert(encoded_str.find("Content-Disposition: form-data; name=\"file\"; filename=\"test.txt\"") != std::string::npos);
    assert(encoded_str.find("Hello, this is test file content!") != std::string::npos);

    print(MES::_inf, "Multipart 编码成功，大小: " + std::to_string(encoded.size()) + " 字节");
    print(MES::_inf, "Content-Type: " + encoder.content_type());
}

// ==================== 重定向处理测试 ====================

void test_redirect_handler() {
    print(MES::_inf, "\n----- 测试重定向处理器 -----");

    redirect_handler handler(5);
    assert(handler.max_redirects() == 5);
    assert(handler.count() == 0);

    // 模拟重定向
    response resp;
    resp.status_code = 301;
    resp.headers["Location"] = "http://example.com/new-url";

    assert(handler.should_follow(resp));

    handler.record(resp, "http://example.com/new-url");
    assert(handler.count() == 1);
    assert(!handler.chain().empty());
    assert(handler.chain()[0].location == "http://example.com/new-url");

    print(MES::_inf, "重定向处理器测试通过");
    print(MES::_inf, "重定向链路: " + handler.chain()[0].location);
}

// ==================== 鉴权测试 ====================

void test_auth() {
    print(MES::_inf, "\n----- 测试鉴权处理器 -----");

    // Basic 鉴权
    basic_auth basic("admin", "password123");
    request req;
    basic.apply(req);
    assert(req.has_header("Authorization"));
    assert(req.get_header("Authorization").find("Basic ") == 0);
    print(MES::_inf, "Basic 鉴权测试通过");

    // Bearer Token 鉴权
    bearer_auth bearer("my-secret-token");
    request bearer_req;
    bearer.apply(bearer_req);
    assert(bearer_req.get_header("Authorization") == "Bearer my-secret-token");
    print(MES::_inf, "Bearer 鉴权测试通过");
}

// ==================== HTTP 异常测试 ====================

void test_http_exceptions() {
    print(MES::_inf, "\n----- 测试 HTTP 异常体系 -----");

    try {
        throw http_connect_timeout("example.com", 80);
    } catch (const http_connect_timeout& e) {
        print(MES::_inf, "连接超时异常: " + std::string(e.what()));
    }

    try {
        throw http_tls_error("certificate verification failed");
    } catch (const http_tls_error& e) {
        print(MES::_inf, "TLS 异常: " + std::string(e.what()));
    }

    try {
        throw http_redirect_limit_exceeded(5, "http://example.com/loop");
    } catch (const http_redirect_limit_exceeded& e) {
        print(MES::_inf, "重定向限制异常: " + std::string(e.what()));
    }

    print(MES::_inf, "HTTP 异常体系测试通过");
}

// ==================== HTTP 方法枚举测试 ====================

void test_http_methods() {
    print(MES::_inf, "\n----- 测试 HTTP 方法枚举 -----");

    // 测试所有 HTTP 方法名称
    assert(std::string(method_to_string(method::get)) == "GET");
    assert(std::string(method_to_string(method::post)) == "POST");
    assert(std::string(method_to_string(method::put)) == "PUT");
    assert(std::string(method_to_string(method::del)) == "DELETE");
    assert(std::string(method_to_string(method::head)) == "HEAD");
    assert(std::string(method_to_string(method::options)) == "OPTIONS");
    assert(std::string(method_to_string(method::patch)) == "PATCH");

    // 测试状态码分类
    assert(get_status_class(200) == status_class::success);
    assert(get_status_class(301) == status_class::redirection);
    assert(get_status_class(404) == status_class::client_error);
    assert(get_status_class(500) == status_class::server_error);

    print(MES::_inf, "HTTP 方法枚举测试通过");
}

// ==================== HTTP 响应构建测试 ====================

void test_http_response() {
    print(MES::_inf, "\n----- 测试 HTTP 响应构建 -----");

    response resp;
    resp.status_code = 200;
    resp.reason_phrase = "OK";
    resp.headers["Content-Type"] = "application/json";
    resp.headers["Content-Length"] = "18";
    resp.body = R"({"result":"ok"})";

    assert(resp.is_success());
    assert(!resp.is_client_error());
    assert(!resp.is_server_error());
    assert(resp.content_length() == 18);
    assert(resp.get_header("Content-Type") == "application/json");

    print(MES::_inf, "HTTP 响应构建测试通过");
}

// ==================== 主函数 ====================

int main() {
    MES::get_console().set_console_utf8();

    print(MES::_inf, "========== HTTP API 模块测试 ==========");

    // 初始化网络模块
    network::network_init init;

    test_url_parser();
    test_http_request();
    test_http_parser();
    test_multipart();
    test_redirect_handler();
    test_auth();
    test_http_exceptions();
    test_http_methods();
    test_http_response();

    print(MES::_inf, "\n========== 所有测试完成 ==========");
    return 0;
}
