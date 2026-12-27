#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "../../config.hpp"
#include "../../network/tcp_server.hpp"
#include "../../message/print.hpp"
#include "../../file/file.hpp"
#include <functional>
#include <string>
#include <map>
#include <vector>
#include <thread>
#include <atomic>
#include <mutex>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace webui {

struct HttpRequest {
    std::string method;
    std::string path;
    std::string version;
    std::map<std::string, std::string> headers;
    std::string body;
};

struct HttpResponse {
    int status_code;
    std::string status_text;
    std::map<std::string, std::string> headers;
    std::vector<uint8_t> body;
    
    static HttpResponse ok(const std::vector<uint8_t>& data, const std::string& content_type = "application/octet-stream") {
        HttpResponse response;
        response.status_code = 200;
        response.status_text = "OK";
        response.headers["Content-Type"] = content_type;
        response.headers["Content-Length"] = std::to_string(data.size());
        response.headers["Connection"] = "close";
        response.headers["Access-Control-Allow-Origin"] = "*";
        response.body = data;
        return response;
    }
    
    static HttpResponse not_found() {
        HttpResponse response;
        response.status_code = 404;
        response.status_text = "Not Found";
        response.headers["Content-Type"] = "text/plain";
        response.headers["Connection"] = "close";
        std::string body = "404 Not Found";
        response.body.assign(body.begin(), body.end());
        return response;
    }
    
    static HttpResponse internal_error() {
        HttpResponse response;
        response.status_code = 500;
        response.status_text = "Internal Server Error";
        response.headers["Content-Type"] = "text/plain";
        response.headers["Connection"] = "close";
        std::string body = "500 Internal Server Error";
        response.body.assign(body.begin(), body.end());
        return response;
    }
};

class DSWY_API HttpServer {
public:
    using RequestCallback = std::function<HttpResponse(const HttpRequest&)>;

    HttpServer(uint16_t port = 8080);
    ~HttpServer();

    bool start();
    void stop();
    bool is_running() const;

    void set_static_directory(const std::string& directory);
    void set_request_callback(const std::string& path, RequestCallback callback);
    void set_default_callback(RequestCallback callback);

    uint16_t get_port() const { return port_; }

private:
    void handle_client(network::tcp_client* client);
    HttpRequest parse_request(const std::string& raw_request);
    std::string build_response(const HttpResponse& response);
    std::string get_content_type(const std::string& file_path);
    HttpResponse serve_static_file(const std::string& file_path);

    uint16_t port_;
    std::atomic<bool> running_;
    std::unique_ptr<network::tcp_server> server_;
    std::string static_directory_;
    std::map<std::string, RequestCallback> request_callbacks_;
    RequestCallback default_callback_;
    mutable std::mutex callback_mutex_;
};

inline HttpServer::HttpServer(uint16_t port)
    : port_(port)
    , running_(false) {
    print(MES::_log, "<HttpServer> HTTP服务器创建，端口: " + std::to_string(port));
}

inline HttpServer::~HttpServer() {
    stop();
}

inline bool HttpServer::start() {
    if (running_) {
        print(MES::_war, "<HttpServer> 服务器已在运行");
        return true;
    }

    server_ = std::make_unique<network::tcp_server>();
    
    server_->set_on_client_connected([this](network::handle_type client_socket, const network::address& addr) {
        std::thread([this, client_socket, addr]() {
            auto client = std::make_unique<network::tcp_client>(client_socket, addr);
            handle_client(client.get());
        }).detach();
    });

    auto result = server_->listen(port_);
    if (!result.success) {
        print(MES::_err, "<HttpServer> 启动失败: " + result.error_message);
        return false;
    }

    running_ = true;
    print(MES::_inf, "<HttpServer> 服务器启动成功，监听端口: " + std::to_string(port_));
    return true;
}

inline void HttpServer::stop() {
    if (!running_) return;

    running_ = false;
    
    if (server_) {
        server_->stop();
        server_.reset();
    }
    
    print(MES::_inf, "<HttpServer> 服务器已停止");
}

inline bool HttpServer::is_running() const {
    return running_;
}

inline void HttpServer::set_static_directory(const std::string& directory) {
    static_directory_ = directory;
    print(MES::_log, "<HttpServer> 静态文件目录: " + directory);
}

inline void HttpServer::set_request_callback(const std::string& path, RequestCallback callback) {
    std::lock_guard<std::mutex> lock(callback_mutex_);
    request_callbacks_[path] = std::move(callback);
}

inline void HttpServer::set_default_callback(RequestCallback callback) {
    std::lock_guard<std::mutex> lock(callback_mutex_);
    default_callback_ = std::move(callback);
}

inline void HttpServer::handle_client(network::tcp_client* client) {
    if (!client) return;

    std::vector<uint8_t> buffer(8192);
    size_t bytes_received = 0;
    
    auto result = client->receive_data(buffer.data(), buffer.size(), bytes_received);
    if (!result.success || bytes_received == 0) {
        print(MES::_err, "<HttpServer> 接收数据失败");
        client->disconnect();
        return;
    }

    std::string raw_request(reinterpret_cast<char*>(buffer.data()), bytes_received);
    HttpRequest request = parse_request(raw_request);
    
    print(MES::_log, "<HttpServer> 收到请求: " + request.method + " " + request.path);

    HttpResponse response;
    
    {
        std::lock_guard<std::mutex> lock(callback_mutex_);
        
        auto it = request_callbacks_.find(request.path);
        if (it != request_callbacks_.end()) {
            response = it->second(request);
        } else if (default_callback_) {
            response = default_callback_(request);
        } else {
            response = serve_static_file(request.path);
        }
    }

    if (response.status_code != 200) {
        print(MES::_war, "<HttpServer> 响应状态: " + std::to_string(response.status_code) + " " + response.status_text);
    }

    std::string response_str = build_response(response);
    print(MES::_log, "<HttpServer> 发送响应头: " + std::to_string(response_str.size()) + " bytes");
    
    auto send_result = client->send_data(reinterpret_cast<const uint8_t*>(response_str.c_str()), response_str.size());
    if (!send_result.success) {
        print(MES::_err, "<HttpServer> 发送响应头失败");
        client->disconnect();
        return;
    }
    
    if (!response.body.empty()) {
        print(MES::_log, "<HttpServer> 发送响应体: " + std::to_string(response.body.size()) + " bytes");
        auto body_result = client->send_data(response.body.data(), response.body.size());
        if (!body_result.success) {
            print(MES::_err, "<HttpServer> 发送响应体失败");
        }
    }

    client->disconnect();
}

inline HttpRequest HttpServer::parse_request(const std::string& raw_request) {
    HttpRequest request;
    
    size_t line_end = raw_request.find("\r\n");
    if (line_end == std::string::npos) {
        return request;
    }

    std::string request_line = raw_request.substr(0, line_end);
    size_t method_end = request_line.find(' ');
    if (method_end == std::string::npos) {
        return request;
    }
    
    request.method = request_line.substr(0, method_end);
    
    size_t path_end = request_line.find(' ', method_end + 1);
    if (path_end == std::string::npos) {
        return request;
    }
    
    request.path = request_line.substr(method_end + 1, path_end - method_end - 1);
    request.version = request_line.substr(path_end + 1);

    size_t pos = line_end + 2;
    while (pos < raw_request.size()) {
        size_t next_line_end = raw_request.find("\r\n", pos);
        if (next_line_end == std::string::npos || next_line_end == pos) {
            break;
        }
        
        std::string header_line = raw_request.substr(pos, next_line_end - pos);
        size_t colon_pos = header_line.find(':');
        if (colon_pos != std::string::npos) {
            std::string key = header_line.substr(0, colon_pos);
            std::string value = header_line.substr(colon_pos + 2);
            request.headers[key] = value;
        }
        
        pos = next_line_end + 2;
    }

    size_t body_start = raw_request.find("\r\n\r\n");
    if (body_start != std::string::npos && body_start + 4 < raw_request.size()) {
        request.body = raw_request.substr(body_start + 4);
    }

    return request;
}

inline std::string HttpServer::build_response(const HttpResponse& response) {
    std::string result = "HTTP/1.1 " + std::to_string(response.status_code) + " " + response.status_text + "\r\n";
    
    for (const auto& header : response.headers) {
        result += header.first + ": " + header.second + "\r\n";
    }
    
    result += "\r\n";
    return result;
}

inline std::string HttpServer::get_content_type(const std::string& file_path) {
    size_t dot_pos = file_path.rfind('.');
    if (dot_pos == std::string::npos) {
        return "application/octet-stream";
    }
    
    std::string ext = file_path.substr(dot_pos + 1);
    
    static const std::map<std::string, std::string> content_types = {
        {"html", "text/html; charset=utf-8"},
        {"htm", "text/html; charset=utf-8"},
        {"css", "text/css; charset=utf-8"},
        {"js", "application/javascript; charset=utf-8"},
        {"json", "application/json; charset=utf-8"},
        {"png", "image/png"},
        {"jpg", "image/jpeg"},
        {"jpeg", "image/jpeg"},
        {"gif", "image/gif"},
        {"svg", "image/svg+xml"},
        {"ico", "image/x-icon"},
        {"woff", "font/woff"},
        {"woff2", "font/woff2"},
        {"ttf", "font/ttf"},
        {"eot", "application/vnd.ms-fontobject"}
    };
    
    auto it = content_types.find(ext);
    if (it != content_types.end()) {
        return it->second;
    }
    
    return "application/octet-stream";
}

inline HttpResponse HttpServer::serve_static_file(const std::string& file_path) {
    if (static_directory_.empty()) {
        return HttpResponse::not_found();
    }

    std::string clean_path = file_path;
    
    // 去掉URL查询参数（?后面的内容）
    size_t query_pos = clean_path.find('?');
    if (query_pos != std::string::npos) {
        clean_path = clean_path.substr(0, query_pos);
    }

    std::string full_path = static_directory_;
    if (clean_path == "/" || clean_path.empty()) {
        full_path += "/index.html";
    } else {
        full_path += clean_path;
    }

    std::ifstream file(full_path, std::ios::binary);
    if (!file.is_open()) {
        print(MES::_war, "<HttpServer> 文件未找到: " + full_path);
        return HttpResponse::not_found();
    }

    file.seekg(0, std::ios::end);
    size_t file_size = file.tellg();
    file.seekg(0, std::ios::beg);

    std::vector<uint8_t> content(file_size);
    file.read(reinterpret_cast<char*>(content.data()), file_size);
    file.close();

    std::string content_type = get_content_type(full_path);
    print(MES::_log, "<HttpServer> 提供文件: " + full_path + " (" + std::to_string(file_size) + " bytes)");
    
    return HttpResponse::ok(content, content_type);
}

}
}
