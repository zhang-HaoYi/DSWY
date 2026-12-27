// ==============================================================================
// test_http_server.cpp
// WebUI HTTP 协议服务单元测试（debug::test 框架）
// ==============================================================================
#include "debug/test.hpp"
#include "rhi/webui/protocol/http_server.h"

#include <string>

DEBUG_TEST(webui_http_server, response_creation) {
    const auto resp = rhi::webui::http_response::ok("application/json");
    DEBUG_EXPECT_EQ(resp.status_code, 200);
    DEBUG_EXPECT_TRUE(resp.headers.at("Content-Type") == "application/json");
    const auto not_found = rhi::webui::http_response::not_found();
    DEBUG_EXPECT_EQ(not_found.status_code, 404);
    const auto internal_error = rhi::webui::http_response::internal_error();
    DEBUG_EXPECT_EQ(internal_error.status_code, 500);
}

DEBUG_TEST(webui_http_server, server_creation) {
    rhi::webui::http_server server(9090);
    DEBUG_EXPECT_EQ(server.get_port(), 9090);
    DEBUG_EXPECT_FALSE(server.is_running());
}

DEBUG_TEST(webui_http_server, request_struct_fields) {
    rhi::webui::http_request req;
    req.method = "GET";
    req.path = "/index.html";
    req.version = "HTTP/1.1";
    req.headers["Host"] = "localhost:8080";
    req.headers["User-Agent"] = "Test/1.0";
    DEBUG_EXPECT_TRUE(req.method == "GET");
    DEBUG_EXPECT_TRUE(req.path == "/index.html");
    DEBUG_EXPECT_TRUE(req.version == "HTTP/1.1");
    DEBUG_EXPECT_EQ(req.headers.size(), static_cast<size_t>(2));
}

int main(int argc, char** argv) {
    ::debug::test::init(&argc, argv);
    return ::debug::test::run_all_tests();
}
