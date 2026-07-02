#include "rhi/webui/protocol/http_server.h"
#include "network/network.hpp"
#include "thread/pool.hpp"
#include "message/print.hpp"

#include <fstream>
#include <sstream>

namespace rhi {
namespace webui {

http_server::http_server(uint16_t port) : port_(port) {
}

http_server::~http_server() {
    stop();
}

bool http_server::start() {
    if (server_ && server_->is_running()) return true;

    // 初始化线程池
    if (!thread::get_pool().is_initialized()) {
        thread::get_pool().init();
    }

    // 初始化网络
    net_init_ = std::make_unique<network::network_init>();

    server_ = std::make_unique<network::tcp_server>();

    server_->set_on_client_connected(
        [this](network::handle_type client_socket, const network::address& addr) {
            handle_client(client_socket, addr);
        });

    auto result = server_->listen(port_);
    if (!result.success) {
        print(MES::_err, "<http_server> Listen failed: " + result.error_message);
        return false;
    }

    print(MES::_inf, "<http_server> HTTP server started on port " + std::to_string(port_));
    return true;
}

void http_server::stop() {
    if (server_) {
        server_->stop();
        server_.reset();
        print(MES::_inf, "<http_server> HTTP server stopped");
    }
    // 注意：不在此处关闭线程池，因为可能被其他模块使用
}

bool http_server::is_running() const {
    return server_ && server_->is_running();
}

void http_server::set_request_handler(request_handler handler) {
    handler_ = std::move(handler);
}

void http_server::set_static_directory(const std::string& dir) {
    static_dir_ = dir;
}

void http_server::handle_client(network::handle_type client_socket, const network::address& addr) {
    network::tcp_client client(client_socket, addr);

    std::string raw_data;
    uint8_t buffer[8192];
    size_t total_received = 0;
    bool headers_complete = false;
    size_t content_length = 0;

    while (true) {
        size_t bytes_received = 0;
        auto result = client.receive_data(buffer, sizeof(buffer), bytes_received);

        if (!result.success || bytes_received == 0) {
            break;
        }

        raw_data.append(reinterpret_cast<char*>(buffer), bytes_received);
        total_received += bytes_received;

        if (!headers_complete) {
            size_t header_end = raw_data.find("\r\n\r\n");
            if (header_end != std::string::npos) {
                headers_complete = true;
                std::string headers_str = raw_data.substr(0, header_end);
                size_t cl_pos = headers_str.find("Content-Length:");
                if (cl_pos == std::string::npos) cl_pos = headers_str.find("content-length:");
                if (cl_pos != std::string::npos) {
                    size_t val_start = cl_pos + 15;
                    size_t val_end = headers_str.find("\r\n", val_start);
                    content_length = std::stoull(headers_str.substr(val_start, val_end - val_start));
                }
            }
        }

        if (headers_complete) {
            size_t header_end = raw_data.find("\r\n\r\n") + 4;
            size_t body_received = raw_data.size() - header_end;
            if (body_received >= content_length) {
                break;
            }
        }

        if (total_received > 10 * 1024 * 1024) break;
    }

    http_request request = parse_request(raw_data);

    http_response response;
    if (handler_) {
        response = handler_(request);
    } else if (!static_dir_.empty()) {
        response = serve_static_file(request.path);
    } else {
        response = http_response::not_found();
    }

    std::string response_str = build_response(response);
    if (!response.body.empty()) {
        response_str.append(reinterpret_cast<const char*>(response.body.data()), response.body.size());
    }
    client.send_data(reinterpret_cast<const uint8_t*>(response_str.c_str()), response_str.size());
}

http_request http_server::parse_request(const std::string& raw_request) {
    http_request request;

    size_t line_end = raw_request.find("\r\n");
    if (line_end == std::string::npos) {
        return request;
    }

    std::string request_line = raw_request.substr(0, line_end);
    size_t method_end = request_line.find(' ');
    if (method_end != std::string::npos) {
        request.method = request_line.substr(0, method_end);
        size_t path_end = request_line.find(' ', method_end + 1);
        if (path_end != std::string::npos) {
            request.path = request_line.substr(method_end + 1, path_end - method_end - 1);
            request.version = request_line.substr(path_end + 1);
        }
    }

    size_t pos = line_end + 2;
    while (pos < raw_request.size()) {
        size_t next_line = raw_request.find("\r\n", pos);
        if (next_line == std::string::npos || next_line == pos) break;

        std::string header = raw_request.substr(pos, next_line - pos);
        size_t colon = header.find(':');
        if (colon != std::string::npos) {
            request.headers[header.substr(0, colon)] = header.substr(colon + 2);
        }
        pos = next_line + 2;
    }

    size_t header_end = raw_request.find("\r\n\r\n");
    if (header_end != std::string::npos) {
        request.body = raw_request.substr(header_end + 4);
    }

    return request;
}

std::string http_server::build_response(const http_response& response) {
    std::string result = "HTTP/1.1 " + std::to_string(response.status_code) + " " + response.status_text + "\r\n";

    for (const auto& header : response.headers) {
        result += header.first + ": " + header.second + "\r\n";
    }

    result += "Content-Length: " + std::to_string(response.body.size()) + "\r\n";
    result += "\r\n";
    return result;
}

std::string http_server::get_content_type(const std::string& file_path) {
    size_t dot = file_path.rfind('.');
    if (dot == std::string::npos) return "application/octet-stream";

    std::string ext = file_path.substr(dot + 1);
    if (ext == "html" || ext == "htm") return "text/html; charset=utf-8";
    if (ext == "css") return "text/css; charset=utf-8";
    if (ext == "js") return "application/javascript; charset=utf-8";
    if (ext == "json") return "application/json; charset=utf-8";
    if (ext == "png") return "image/png";
    if (ext == "jpg" || ext == "jpeg") return "image/jpeg";
    if (ext == "gif") return "image/gif";
    if (ext == "svg") return "image/svg+xml";

    return "application/octet-stream";
}

http_response http_server::serve_static_file(const std::string& file_path) {
    if (static_dir_.empty()) {
        return http_response::not_found();
    }

    std::string path = file_path;
    if (path == "/" || path.empty()) {
        path = "/index.html";
    }

    std::string full_path = static_dir_ + path;

    std::ifstream file(full_path, std::ios::binary);
    if (!file.is_open()) {
        return http_response::not_found();
    }

    file.seekg(0, std::ios::end);
    size_t file_size = file.tellg();
    file.seekg(0, std::ios::beg);

    auto resp = http_response::ok(get_content_type(full_path));
    resp.body.resize(file_size);
    file.read(reinterpret_cast<char*>(resp.body.data()), file_size);

    return resp;
}

} // namespace webui
} // namespace rhi
