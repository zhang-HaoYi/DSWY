// test_http_functional.cpp — HTTP 客户端/服务器功能测试
// 测试: http_server 路由/请求处理, http_client GET/POST

#include "network/network.hpp"
#include "network/http_api.hpp"
#include "thread/pool.hpp"
#include "message/print.hpp"
#include <thread>
#include <chrono>

static uint16_t test_port = 23101;

struct TestResult {
    int passed = 0, failed = 0;
    void ok(const std::string& name) {
        print(MES::_log, "  ✓ " + name);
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

using namespace network::api;
using namespace network::http;

// ============================================================
// HTTP 服务器 start/stop
// ============================================================
static void test_server_start_stop(TestResult& tr) {
    print(MES::_log, "--- server start/stop ---");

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
        tr.ok("server start");
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        server.stop();
        tr.ok("server stop");
    } else {
        tr.fail("server start");
    }
}

// ============================================================
// HTTP GET 请求
// ============================================================
static void test_http_get(TestResult& tr) {
    print(MES::_log, "--- HTTP GET ---");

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
    tr.ok("server started");

    http_client_config client_cfg;
    client_cfg.base_url = "http://127.0.0.1:" + std::to_string(cfg.port);
    http_client client(client_cfg);

    auto res1 = client.get("/hello");
    if (res1.status_code == 200 && res1.body == "Hello World!")
        tr.ok("GET /hello");
    else
        tr.fail("GET /hello", res1.body.c_str());

    auto res2 = client.get("/notfound");
    if (res2.status_code == 404)
        tr.ok("GET /notfound returns 404");
    else
        tr.fail("GET /notfound", std::to_string(res2.status_code).c_str());

    server.stop();
}

// ============================================================
// HTTP POST 请求
// ============================================================
static void test_http_post(TestResult& tr) {
    print(MES::_log, "--- HTTP POST ---");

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
// 大请求体
// ============================================================
static void test_large_body(TestResult& tr) {
    print(MES::_log, "--- large body ---");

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

    std::string large_body(10240, 'X');
    auto res = client.post("/large", large_body, "application/octet-stream");
    if (res.status_code == 200 && res.body == "size=10240")
        tr.ok("10KB body transmitted");
    else
        tr.fail("large body", res.body.c_str());

    server.stop();
}

// ============================================================
// HTTP GET with query params
// ============================================================
static void test_query_params(TestResult& tr) {
    print(MES::_log, "--- query params ---");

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

    auto res = client.get("/echo?msg=test123&num=42");
    if (res.status_code == 200 && res.body.find("msg=test123") != std::string::npos)
        tr.ok("query params");
    else
        tr.fail("query params", res.body.c_str());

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
    print(MES::_log, "========== HTTP Functional Test ==========");

    test_server_start_stop(tr);
    test_http_get(tr);
    test_http_post(tr);
    test_large_body(tr);
    test_query_params(tr);

    print(MES::_log, "========== " + std::to_string(tr.passed) + " passed, " +
          std::to_string(tr.failed) + " failed ==========");

    return (tr.failed == 0) ? 0 : 1;
}
