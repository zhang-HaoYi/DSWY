#pragma once

/**
 * @file http_server.h
 * @brief HTTP 服务器实现
 * 
 * 基于项目网络模块的 HTTP 服务器，支持静态文件和自定义请求处理。
 */

#include <cstdint>
#include <string>
#include <map>
#include <vector>
#include <functional>
#include <memory>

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

class http_server {
public:
    inline http_server(uint16_t port = 8080) : port_(port) {}
    inline ~http_server() { stop(); }
    
    inline bool start() { running_ = true; return true; }
    inline void stop() { running_ = false; }
    inline bool is_running() const { return running_; }
    
    inline void set_request_handler(request_handler handler) { handler_ = std::move(handler); }
    inline void set_static_directory(const std::string& dir) { static_dir_ = dir; }
    
    inline uint16_t get_port() const { return port_; }
    
private:
    inline http_request parse_request(const std::string& raw_request);
    inline std::string build_response(const http_response& response);
    inline std::string get_content_type(const std::string& file_path);
    inline http_response serve_static_file(const std::string& file_path);
    
    uint16_t port_;
    bool running_ = false;
    request_handler handler_;
    std::string static_dir_;
};

} // namespace webui
} // namespace rhi
