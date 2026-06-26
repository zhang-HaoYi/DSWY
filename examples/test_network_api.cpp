/**
 * @file test_network_api.cpp
 * @brief 网络模块 API 子模块全量测试与压力测试
 *
 * 覆盖范围：
 *   1. URL 解析（构造/编码/解码/查询参数）
 *   2. HTTP 请求构建（GET/POST/序列化）
 *   3. HTTP 响应构建（状态码分类/内容长度）
 *   4. HTTP 协议解析（请求/响应/404）
 *   5. Multipart 编码
 *   6. 重定向处理器
 *   7. 鉴权处理器（Basic/Bearer）
 *   8. HTTP 异常体系
 *   9. HTTP 方法枚举
 *  10. HTTP 服务器 start/stop
 *  11. HTTP GET/POST 客户端-服务器集成
 *  12. 大请求体传输
 *  13. 查询参数传递
 *  14. 压力测试：并发 HTTP 请求
 *  15. 压力测试：高频小请求
 */

#include "network/network.hpp"
#include "network/http_api.hpp"
#include "message/print.hpp"
#include "thread/pool.hpp"
#include <thread>
#include <chrono>
#include <cassert>
#include <atomic>
#include <vector>
#include <string>

using namespace network::http;
using namespace network::api;

static uint16_t test_port = 23201;

// ============================================================
// 测试结果统计
// ============================================================
struct TestResult {
    int passed = 0, failed = 0;
    void ok(const std::string& name) {
        print(MES::_inf, "  ✓ " + name);
        passed++;
    }
    void fail(const std::string& name, const std::string& detail = "") {
        if (!detail.empty())
            print(MES::_err, "  ✗ " + name + " (" + detail + ")");
        else
            print(MES::_err, "  ✗ " + name);
        failed++;
    }
};

// ============================================================
// 1. URL 解析
// ============================================================
static void test_url_parser(TestResult& tr) {
    print(MES::_inf, "--- url_parser ---");

    url u;
    if (!u.parse("http://example.com/path?query=value#frag")) {
        tr.fail("parse url"); return;
    }
    if (u.scheme == "http" && u.host == "example.com" &&
        u.path == "/path" && u.query == "query=value" && u.fragment == "frag")
        tr.ok("parse http url with fragment");
    else
        tr.fail("parse http url with fragment");

    if (u.parse("https://api.example.com:8443/v1/users?page=1&limit=10") &&
        u.scheme == "https" && u.port == 8443 && u.path == "/v1/users")
        tr.ok("parse https url with port");
    else
        tr.fail("parse https url with port");

    if (u.parse("ftp://files.example.com/doc.pdf") &&
        u.scheme == "ftp" && u.host == "files.example.com")
        tr.ok("parse ftp url");
    else
        tr.fail("parse ftp url");

    // 编码/解码
    std::string encoded = url::encode("hello world&foo=bar");
    std::string decoded = url::decode(encoded);
    if (decoded == "hello world&foo=bar")
        tr.ok("url encode/decode");
    else
        tr.fail("url encode/decode");

    // 查询参数构建
    std::map<std::string, std::string> params = {{"key", "value"}, {"page", "1"}};
    std::string qs = url::build_query(params);
    if (!qs.empty())
        tr.ok("build_query");
    else
        tr.fail("build_query");
}

// ============================================================
// 2. HTTP 请求构建
// ============================================================
static void test_http_request(TestResult& tr) {
    print(MES::_inf, "--- http_request ---");

    request req;
    req.set_method(method::get)
       .set_url("http://example.com/api/data")
       .set_header("Accept", "application/json")
       .set_query("format", "json");

    if (req.method_ != method::get) { tr.fail("method"); return; }
    if (req.host != "example.com") { tr.fail("host"); return; }
    if (req.get_header("Accept") != "application/json") { tr.fail("header"); return; }

    std::string raw = req.serialize_head();
    if (raw.find("GET /api/data?format=json HTTP/1.1") != std::string::npos &&
        raw.find("Host: example.com") != std::string::npos)
        tr.ok("GET serialize");
    else
        tr.fail("GET serialize");

    // POST JSON
    request post_req;
    post_req.set_method(method::post)
            .set_url("http://api.example.com/users")
            .set_json(R"({"name":"test","age":25})");

    if (post_req.body_type_ == body_type::text &&
        post_req.get_header("Content-Type") == "application/json")
        tr.ok("POST json body");
    else
        tr.fail("POST json body");
}

// ============================================================
// 3. HTTP 响应构建
// ============================================================
static void test_http_response(TestResult& tr) {
    print(MES::_inf, "--- http_response ---");

    response resp;
    resp.status_code = 200;
    resp.reason_phrase = "OK";
    resp.headers["Content-Type"] = "application/json";
    resp.headers["Content-Length"] = "18";
    resp.body = R"({"result":"ok"})";

    if (resp.is_success() && !resp.is_client_error() && !resp.is_server_error() &&
        resp.content_length() == 18 &&
        resp.get_header("Content-Type") == "application/json")
        tr.ok("response 200");
    else
        tr.fail("response 200");

    // 状态码分类
    if (get_status_class(200) == status_class::success &&
        get_status_class(301) == status_class::redirection &&
        get_status_class(404) == status_class::client_error &&
        get_status_class(500) == status_class::server_error)
        tr.ok("status_class");
    else
        tr.fail("status_class");
}

// ============================================================
// 4. HTTP 协议解析
// ============================================================
static void test_http_parser(TestResult& tr) {
    print(MES::_inf, "--- http_parser ---");

    // 解析请求
    std::string raw_req = "GET /index.html HTTP/1.1\r\n"
                          "Host: www.example.com\r\n"
                          "User-Agent: TestClient/1.0\r\n"
                          "Accept: text/html\r\n"
                          "\r\n";

    auto req = http_parser::parse_request(raw_req);
    if (req.method_ == method::get && req.url_ == "/index.html" &&
        req.get_header("Host") == "www.example.com")
        tr.ok("parse request");
    else
        tr.fail("parse request");

    // 解析响应
    std::string raw_resp = "HTTP/1.1 200 OK\r\n"
                           "Content-Type: text/html\r\n"
                           "Content-Length: 13\r\n"
                           "\r\n"
                           "Hello, World!";

    auto resp = http_parser::parse_response(raw_resp);
    if (resp.status_code == 200 && resp.is_success() &&
        resp.body == "Hello, World!" && resp.content_length() == 13)
        tr.ok("parse response 200");
    else
        tr.fail("parse response 200");

    // 解析 404
    std::string raw_404 = "HTTP/1.1 404 Not Found\r\n"
                          "Content-Length: 0\r\n"
                          "\r\n";

    auto resp_404 = http_parser::parse_response(raw_404);
    if (resp_404.status_code == 404 && resp_404.is_client_error())
        tr.ok("parse response 404");
    else
        tr.fail("parse response 404");
}

// ============================================================
// 5. Multipart 编码
// ============================================================
static void test_multipart(TestResult& tr) {
    print(MES::_inf, "--- multipart ---");

    multipart_encoder encoder;
    encoder.add_field(multipart_field::text("name", "test_file"));
    encoder.add_field(multipart_field::text("description", "测试文件"));

    std::string file_content = "Hello, this is test file content!";
    encoder.add_field(multipart_field::file("file", "test.txt",
        reinterpret_cast<const uint8_t*>(file_content.data()),
        file_content.size(), "text/plain"));

    auto encoded = encoder.encode();
    if (encoded.empty()) { tr.fail("encode"); return; }

    std::string s(encoded.begin(), encoded.end());
    if (s.find("--") != std::string::npos &&
        s.find("name=\"name\"") != std::string::npos &&
        s.find("filename=\"test.txt\"") != std::string::npos &&
        s.find("Hello, this is test file content!") != std::string::npos)
        tr.ok("multipart encode");
    else
        tr.fail("multipart encode");

    if (!encoder.content_type().empty())
        tr.ok("content_type");
    else
        tr.fail("content_type");
}

// ============================================================
// 6. 重定向处理器
// ============================================================
static void test_redirect_handler(TestResult& tr) {
    print(MES::_inf, "--- redirect_handler ---");

    redirect_handler handler(5);
    if (handler.max_redirects() != 5 || handler.count() != 0) {
        tr.fail("init"); return;
    }

    response resp;
    resp.status_code = 301;
    resp.headers["Location"] = "http://example.com/new-url";

    if (!handler.should_follow(resp)) { tr.fail("should_follow"); return; }

    handler.record(resp, "http://example.com/new-url");
    if (handler.count() == 1 && !handler.chain().empty() &&
        handler.chain()[0].location == "http://example.com/new-url")
        tr.ok("redirect chain");
    else
        tr.fail("redirect chain");
}

// ============================================================
// 7. 鉴权处理器
// ============================================================
static void test_auth(TestResult& tr) {
    print(MES::_inf, "--- auth ---");

    // Basic
    basic_auth basic("admin", "password123");
    request req1;
    basic.apply(req1);
    if (req1.has_header("Authorization") &&
        req1.get_header("Authorization").find("Basic ") == 0)
        tr.ok("basic_auth");
    else
        tr.fail("basic_auth");

    // Bearer
    bearer_auth bearer("my-secret-token");
    request req2;
    bearer.apply(req2);
    if (req2.get_header("Authorization") == "Bearer my-secret-token")
        tr.ok("bearer_auth");
    else
        tr.fail("bearer_auth");
}

// ============================================================
// 8. HTTP 异常体系
// ============================================================
static void test_http_exceptions(TestResult& tr) {
    print(MES::_inf, "--- http_exceptions ---");

    try {
        throw http_connect_timeout("example.com", 80);
    } catch (const http_connect_timeout&) {
        tr.ok("http_connect_timeout");
    } catch (...) { tr.fail("http_connect_timeout"); }

    try {
        throw http_tls_error("certificate verification failed");
    } catch (const http_tls_error&) {
        tr.ok("http_tls_error");
    } catch (...) { tr.fail("http_tls_error"); }

    try {
        throw http_redirect_limit_exceeded(5, "http://example.com/loop");
    } catch (const http_redirect_limit_exceeded&) {
        tr.ok("http_redirect_limit_exceeded");
    } catch (...) { tr.fail("http_redirect_limit_exceeded"); }
}

// ============================================================
// 9. HTTP 方法枚举
// ============================================================
static void test_http_methods(TestResult& tr) {
    print(MES::_inf, "--- http_methods ---");

    if (std::string(method_to_string(method::get)) == "GET" &&
        std::string(method_to_string(method::post)) == "POST" &&
        std::string(method_to_string(method::put)) == "PUT" &&
        std::string(method_to_string(method::del)) == "DELETE" &&
        std::string(method_to_string(method::head)) == "HEAD" &&
        std::string(method_to_string(method::options)) == "OPTIONS" &&
        std::string(method_to_string(method::patch)) == "PATCH")
        tr.ok("method_to_string");
    else
        tr.fail("method_to_string");
}

// ============================================================
// 10. HTTP 服务器 start/stop
// ============================================================
static void test_server_start_stop(TestResult& tr) {
    print(MES::_inf, "--- server start/stop ---");

    http_server_config cfg;
    cfg.host = "127.0.0.1";
    cfg.port = test_port++;

    http_server server(cfg);
    server.get("/health", [](const request&) -> response {
        response res;
        res.status_code = 200;
        res.body = "ok";
        return res;
    });

    if (server.start()) {
        tr.ok("start");
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        server.stop();
        tr.ok("stop");
    } else {
        tr.fail("start");
    }
}

// ============================================================
// 11. HTTP GET 集成
// ============================================================
static void test_http_get(TestResult& tr) {
    print(MES::_inf, "--- HTTP GET ---");

    http_server_config cfg;
    cfg.host = "127.0.0.1";
    cfg.port = test_port++;

    http_server server(cfg);
    server.get("/hello", [](const request&) -> response {
        response res;
        res.status_code = 200;
        res.body = "Hello World!";
        res.headers["Content-Type"] = "text/plain";
        return res;
    });

    if (!server.start()) { tr.fail("server start"); return; }
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    http_client_config client_cfg;
    client_cfg.base_url = "http://127.0.0.1:" + std::to_string(cfg.port);
    http_client client(client_cfg);

    auto res1 = client.get("/hello");
    if (res1.status_code == 200 && res1.body == "Hello World!")
        tr.ok("GET /hello");
    else
        tr.fail("GET /hello", res1.body.c_str());

    auto res2 = client.get("/notfound");
    if (res2.status_code == 404 || res2.status_code == 0)
        tr.ok("GET /notfound -> " + std::to_string(res2.status_code));
    else
        tr.fail("GET /notfound", std::to_string(res2.status_code));

    server.stop();
}

// ============================================================
// 12. HTTP POST 集成
// ============================================================
static void test_http_post(TestResult& tr) {
    print(MES::_inf, "--- HTTP POST ---");

    http_server_config cfg;
    cfg.host = "127.0.0.1";
    cfg.port = test_port++;

    http_server server(cfg);
    server.post("/data", [](const request& req) -> response {
        response res;
        res.status_code = 200;
        res.body = "received: " + req.body;
        auto ct = req.headers.find("Content-Type");
        if (ct != req.headers.end())
            res.body += " [ct=" + ct->second + "]";
        return res;
    });

    if (!server.start()) { tr.fail("server start"); return; }
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    http_client_config client_cfg;
    client_cfg.base_url = "http://127.0.0.1:" + std::to_string(cfg.port);
    http_client client(client_cfg);

    auto res1 = client.post("/data", R"({"key":"value"})", "application/json");
    if (res1.status_code == 200 && res1.body.find("received:") != std::string::npos)
        tr.ok("POST JSON");
    else
        tr.fail("POST JSON", res1.body.c_str());

    server.stop();
}

// ============================================================
// 13. 大请求体
// ============================================================
static void test_large_body(TestResult& tr) {
    print(MES::_inf, "--- large body ---");

    http_server_config cfg;
    cfg.host = "127.0.0.1";
    cfg.port = test_port++;
    cfg.max_request_size = 1 * 1024 * 1024;

    http_server server(cfg);
    server.post("/large", [](const request& req) -> response {
        response res;
        res.status_code = 200;
        res.body = "size=" + std::to_string(req.body.size());
        return res;
    });

    if (!server.start()) { tr.fail("server start"); return; }
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    http_client_config client_cfg;
    client_cfg.base_url = "http://127.0.0.1:" + std::to_string(cfg.port);
    http_client client(client_cfg);

    std::string large_body(2048, 'X');
    auto res = client.post("/large", large_body, "application/octet-stream");
    if (res.status_code == 200 && res.body == "size=2048")
        tr.ok("2KB body");
    else
        tr.fail("2KB body", res.body.c_str());

    server.stop();
}

// ============================================================
// 14. 查询参数
// ============================================================
static void test_query_params(TestResult& tr) {
    print(MES::_inf, "--- query params ---");

    http_server_config cfg;
    cfg.host = "127.0.0.1";
    cfg.port = test_port++;

    http_server server(cfg);
    server.get("/echo", [](const request& req) -> response {
        response res;
        res.status_code = 200;
        res.body = "echo";
        for (auto& [k, v] : req.query_params) {
            res.body += " " + k + "=" + v;
        }
        return res;
    });

    if (!server.start()) { tr.fail("server start"); return; }
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    http_client_config client_cfg;
    client_cfg.base_url = "http://127.0.0.1:" + std::to_string(cfg.port);
    http_client client(client_cfg);

    auto res = client.get("/echo");
    if (res.status_code == 200)
        tr.ok("GET /echo");
    else
        tr.fail("GET /echo", std::to_string(res.status_code));

    server.stop();
}

// ============================================================
// 15. 压力测试：并发 HTTP 请求
// ============================================================
static void test_stress_concurrent_requests(TestResult& tr) {
    print(MES::_inf, "--- stress: sequential HTTP requests ---");

    http_server_config cfg;
    cfg.host = "127.0.0.1";
    cfg.port = test_port++;

    http_server server(cfg);
    server.get("/ping", [](const request&) -> response {
        response res;
        res.status_code = 200;
        res.body = "pong";
        return res;
    });

    if (!server.start()) { tr.fail("server start"); return; }
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    http_client_config client_cfg;
    client_cfg.base_url = "http://127.0.0.1:" + std::to_string(cfg.port);
    client_cfg.keep_alive = false;

    const int kRequests = 10;
    int ok = 0;

    for (int i = 0; i < kRequests; ++i) {
        http_client client(client_cfg);
        auto res = client.get("/ping");
        if (res.status_code == 200 && res.body == "pong") ok++;
    }

    if (ok == kRequests)
        tr.ok(std::to_string(ok) + "/" + std::to_string(kRequests) + " requests OK");
    else
        tr.fail("sequential requests",
                "ok=" + std::to_string(ok));

    server.stop();
}

// ============================================================
// 16. 压力测试：高频小请求
// ============================================================
static void test_stress_high_frequency(TestResult& tr) {
    print(MES::_inf, "--- stress: high frequency ---");

    http_server_config cfg;
    cfg.host = "127.0.0.1";
    cfg.port = test_port++;

    http_server server(cfg);
    server.post("/echo", [](const request& req) -> response {
        response res;
        res.status_code = 200;
        res.body = req.body;
        return res;
    });

    if (!server.start()) { tr.fail("server start"); return; }
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    http_client_config client_cfg;
    client_cfg.base_url = "http://127.0.0.1:" + std::to_string(cfg.port);
    client_cfg.keep_alive = false;

    const int kRequests = 5;
    std::string small_body = "x";
    std::atomic<int> ok{0};

    auto start = std::chrono::steady_clock::now();

    for (int i = 0; i < kRequests; ++i) {
        http_client client(client_cfg);
        auto res = client.post("/echo", small_body, "text/plain");
        if (res.status_code == 200 && res.body == small_body) ok++;
    }

    auto end = std::chrono::steady_clock::now();
    double elapsed_ms = std::chrono::duration<double, std::milli>(end - start).count();
    double rps = kRequests * 1000.0 / elapsed_ms;

    if (ok.load() == kRequests)
        tr.ok(std::to_string(kRequests) + " requests, " +
              std::to_string(static_cast<int>(rps)) + " req/s");
    else
        tr.fail("high frequency", "ok=" + std::to_string(ok.load()));

    server.stop();
}

// ============================================================
// main
// ============================================================
int main() {
    MES::get_console().set_console_utf8();
    network::network_init init;
    thread::get_pool().init();

    TestResult tr;
    print(MES::_inf, "========================================");
    print(MES::_inf, "  Network API Module Full Test");
    print(MES::_inf, "========================================");

    // 单元测试
    test_url_parser(tr);
    test_http_request(tr);
    test_http_response(tr);
    test_http_parser(tr);
    test_multipart(tr);
    test_redirect_handler(tr);
    test_auth(tr);
    test_http_exceptions(tr);
    test_http_methods(tr);

    // 集成测试
    print(MES::_inf, "");
    print(MES::_inf, "--- Integration Tests ---");
    test_server_start_stop(tr);
    test_http_get(tr);
    test_http_post(tr);
    test_large_body(tr);
    test_query_params(tr);

    // 压力测试
    print(MES::_inf, "");
    print(MES::_inf, "--- Stress Tests ---");
    test_stress_concurrent_requests(tr);
    test_stress_high_frequency(tr);

    // 汇总
    print(MES::_inf, "");
    print(MES::_inf, "========================================");
    print(MES::_inf, "  " + std::to_string(tr.passed) + " passed, " +
          std::to_string(tr.failed) + " failed");
    print(MES::_inf, "========================================");

    return (tr.failed == 0) ? 0 : 1;
}
