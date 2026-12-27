#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


/**
 * @file http_server.h
 * @brief HTTP 服务器实现
 * 
 * 基于项目 network::tcp_server 的 HTTP 服务器。
 */

#include "../../../config.hpp"
#include "../../../network/network.hpp"
#include <cstdint>
#include <string>
#include <map>
#include <vector>
#include <functional>
#include <memory>
#include <thread>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace webui {

struct http_request {
    std::string method;
    std::string path;
    std::string version;
    std::map<std::string, std::string> headers;
    std::string body;
};

struct http_response {
    int status_code = 200;
    std::string status_text = "OK";
    std::map<std::string, std::string> headers;
    std::vector<uint8_t> body;

    static http_response ok(const std::string& content_type = "text/plain") {
        http_response resp;
        resp.status_code = 200;
        resp.status_text = "OK";
        resp.headers["Content-Type"] = content_type;
        resp.headers["Connection"] = "close";
        return resp;
    }

    static http_response not_found() {
        http_response resp;
        resp.status_code = 404;
        resp.status_text = "Not Found";
        resp.headers["Content-Type"] = "text/plain";
        return resp;
    }

    static http_response internal_error() {
        http_response resp;
        resp.status_code = 500;
        resp.status_text = "Internal Server Error";
        resp.headers["Content-Type"] = "text/plain";
        return resp;
    }
};

using request_handler = std::function<http_response(const http_request&)>;

class DSWY_API http_server {
public:
    http_server(uint16_t port = 8080);
    ~http_server();

    bool start();
    void stop();
    bool is_running() const;

    void set_request_handler(request_handler handler);
    void set_static_directory(const std::string& dir);

    uint16_t get_port() const { return port_; }

private:
    void handle_client(network::handle_type client_socket, const network::address& addr);
    http_request parse_request(const std::string& raw_request);
    std::string build_response(const http_response& response);
    std::string get_content_type(const std::string& file_path);
    http_response serve_static_file(const std::string& file_path);

    uint16_t port_;
    std::unique_ptr<network::tcp_server> server_;
    std::unique_ptr<network::network_init> net_init_;
    request_handler handler_;
    std::string static_dir_;
};

} // namespace webui
} // namespace rhi
