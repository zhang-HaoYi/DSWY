/**
 * @file http_server.cpp
 * @brief HTTP 服务器实现
 */

#include "network/api/http_server.hpp"
#include "network/core/url_parser.hpp"
#include "message/print.hpp"
#include <sstream>
#include <algorithm>
#include <cctype>
#include <chrono>

namespace network::api {

http_server::http_server(const http_server_config& config)
    : config_(config) {
    tcp_server_ = std::make_unique<network::tcp_server>();
}

http_server::~http_server() {
    stop();
}

// ==================== 路由注册 ====================

void http_server::get(const std::string& path, http_handler_fn handler,
                       route_match_type match_type) {
    route(path, network::http::method::get, std::move(handler), match_type);
}

void http_server::post(const std::string& path, http_handler_fn handler,
                        route_match_type match_type) {
    route(path, network::http::method::post, std::move(handler), match_type);
}

void http_server::put(const std::string& path, http_handler_fn handler,
                       route_match_type match_type) {
    route(path, network::http::method::put, std::move(handler), match_type);
}

void http_server::del(const std::string& path, http_handler_fn handler,
                       route_match_type match_type) {
    route(path, network::http::method::del, std::move(handler), match_type);
}

void http_server::route(const std::string& path, network::http::method method,
                         http_handler_fn handler, route_match_type match_type) {
    std::lock_guard<std::mutex> lock(route_mutex_);
    route_entry entry;
    entry.pattern = path;
    entry.match_type = match_type;
    entry.method = method;
    entry.handler = std::move(handler);
    routes_.push_back(std::move(entry));

    print(MES::_log, "<HTTP_Server> Route registered: " +
          std::string(network::http::method_to_string(method)) + " " + path);
}

void http_server::use(http_handler_fn middleware) {
    middlewares_.push_back(std::move(middleware));
}

// ==================== 错误处理 ====================

void http_server::set_error_handler(error_handler_fn handler) {
    error_handler_ = std::move(handler);
}

// ==================== 服务器控制 ====================

bool http_server::start() {
    if (running_) {
        print(MES::_war, "<HTTP_Server> Server already running");
        return false;
    }

    // 设置 TCP 服务器回调
    tcp_server_->set_on_data_received(
        [this](network::handle_type client, const uint8_t* data, size_t length) {
            handle_raw_data(client, data, length);
        });

    tcp_server_->set_on_client_connected(
        [](network::handle_type, const network::address& addr) {
            print(MES::_log, "<HTTP_Server> Client connected: " + addr.to_string());
        });

    tcp_server_->set_on_client_disconnected(
        [this](network::handle_type client) {
            print(MES::_log, "<HTTP_Server> Client disconnected");
            handle_client_disconnected(client);
        });

    auto result = tcp_server_->listen(config_.port, config_.host, config_.backlog);
    if (!result.success) {
        print(MES::_err, "<HTTP_Server> Failed to start: " + result.error_message);
        return false;
    }

    // 更新实际端口（port=0 时自动分配）
    config_.port = tcp_server_->get_port();

    running_ = true;
    print(MES::_inf, "<HTTP_Server> Server started on " +
          config_.host + ":" + std::to_string(config_.port));
    return true;
}

void http_server::stop() {
    if (!running_) return;

    running_ = false;
    tcp_server_->stop();
    print(MES::_inf, "<HTTP_Server> Server stopped");
}

void http_server::wait() {
    while (running_) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

bool http_server::is_running() const {
    return running_;
}

const http_server_config& http_server::config() const {
    return config_;
}

size_t http_server::active_connections() const {
    return tcp_server_->get_active_connections();
}

// ==================== 私有方法 ====================

void http_server::handle_raw_data(network::handle_type client, const uint8_t* data, size_t length) {
    // 1. 将数据追加到该客户端的接收缓冲区
    {
        std::lock_guard<std::mutex> lock(buffers_mutex_);
        auto& buf = client_buffers_[client];
        buf.append(reinterpret_cast<const char*>(data), length);

        // 防止单个连接缓冲区无限增长（超过 max_request_size 则强制关闭）
        if (buf.size() > config_.max_request_size) {
            buf.clear();
            auto resp = make_response(network::http::status::payload_too_large,
                                       "413 Payload Too Large\n");
            send_response(client, resp, false);
            // 关闭连接以释放资源
            network::platform::detail::shutdown_socket(client);
            return;
        }
    }

    // 2. 循环解析并处理完整请求（支持 HTTP pipelining）
    while (running_) {
        network::http::request req;
        size_t consumed = 0;
        bool got_full = false;
        bool over_limit = false;
        {
            std::lock_guard<std::mutex> lock(buffers_mutex_);
            auto it = client_buffers_.find(client);
            if (it == client_buffers_.end()) return;  // 客户端已被清理
            auto opt = network::http::http_parser::try_parse_request(it->second, consumed);
            if (opt) {
                req = std::move(*opt);
                got_full = true;
                // 从缓冲区移除已消费的数据
                it->second.erase(0, consumed);
                if (it->second.empty()) {
                    client_buffers_.erase(it);
                }
            } else if (it->second.size() > config_.max_request_size) {
                over_limit = true;
                it->second.clear();
            }
        }

        if (over_limit) {
            auto resp = make_response(network::http::status::payload_too_large,
                                       "413 Payload Too Large\n");
            send_response(client, resp, false);
            network::platform::detail::shutdown_socket(client);
            return;
        }

        if (!got_full) {
            // 数据不完整，等待后续 TCP 数据到达
            return;
        }

        // 3. 处理请求并决定 Keep-Alive
        bool keep_alive = should_keep_alive(req);
        network::http::response resp;
        try {
            resp = handle_request(req);
        } catch (const std::exception& e) {
            print(MES::_err, "<HTTP_Server> Error handling request: " + std::string(e.what()));
            resp = make_500(req, e.what());
            keep_alive = false;  // 出错时强制关闭连接
        }

        // 4. 发送响应
        send_response(client, resp, keep_alive);

        // 5. 若不保持连接，关闭 socket 并清理缓冲区
        if (!keep_alive) {
            network::platform::detail::shutdown_socket(client);
            std::lock_guard<std::mutex> lock(buffers_mutex_);
            client_buffers_.erase(client);
            return;
        }

        // 6. keep-alive 时继续循环：若缓冲区还有完整请求则继续处理
    }
}

void http_server::handle_client_disconnected(network::handle_type client) {
    std::lock_guard<std::mutex> lock(buffers_mutex_);
    client_buffers_.erase(client);
}

bool http_server::should_keep_alive(const network::http::request& req) {
    // 取 Connection 头（大小写不敏感查找）
    std::string conn;
    auto it = req.headers.find("Connection");
    if (it == req.headers.end()) it = req.headers.find("connection");
    if (it != req.headers.end()) conn = it->second;

    // 转小写
    std::transform(conn.begin(), conn.end(), conn.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    if (conn.find("close") != std::string::npos) return false;
    if (conn.find("keep-alive") != std::string::npos) return true;

    // HTTP/1.1 默认 keep-alive，HTTP/1.0 默认 close
    return req.version_ == network::http::version::http_1_1;
}

void http_server::send_response(network::handle_type client,
                                 const network::http::response& resp,
                                 bool keep_alive) const {
    std::ostringstream oss;
    oss << network::http::version_to_string(resp.version_) << " "
        << resp.status_code << " "
        << (resp.reason_phrase.empty() ?
            network::http::default_reason_phrase(resp.status_code) :
            resp.reason_phrase) << "\r\n";

    // 复制响应头，按需覆盖 Connection / Content-Length / Server
    auto headers = resp.headers;
    headers["Content-Length"] = std::to_string(resp.body.size());
    headers["Server"] = config_.server_name;
    headers["Connection"] = keep_alive ? "keep-alive" : "close";

    for (const auto& [key, value] : headers) {
        oss << key << ": " << value << "\r\n";
    }
    oss << "\r\n" << resp.body;

    std::string response_str = oss.str();
    network::platform::detail::send_socket(
        client, response_str.data(), response_str.size());
}

network::http::response http_server::handle_request(const network::http::request& req) {
    // 执行中间件
    for (const auto& middleware : middlewares_) {
        auto resp = middleware(req);
        if (resp.status_code != 0) {
            return resp;
        }
    }

    // 查找处理器
    auto handler = find_handler(req);
    if (!handler) {
        return make_404(req);
    }

    try {
        return handler(req);
    } catch (const std::exception& e) {
        print(MES::_err, "<HTTP_Server> Handler exception: " + std::string(e.what()));
        if (error_handler_) {
            return error_handler_(req, 500, e.what());
        }
        return make_500(req, e.what());
    }
}

http_handler_fn http_server::find_handler(const network::http::request& req) const {
    std::lock_guard<std::mutex> lock(const_cast<std::mutex&>(route_mutex_));

    // 路由匹配前先剥离 URL 中的 query string，仅用 path 部分
    // 修复日志 3.3：客户端请求 /echo?msg=test 时返回 404 的问题
    std::string path = req.url_;
    auto qmark = path.find('?');
    if (qmark != std::string::npos) {
        path = path.substr(0, qmark);
    }
    // 同样剥离 fragment（若有）
    auto hash = path.find('#');
    if (hash != std::string::npos) {
        path = path.substr(0, hash);
    }

    for (const auto& entry : routes_) {
        // 检查方法匹配（method 为 get 时匹配任意方法）
        if (entry.method != network::http::method::get &&
            entry.method != req.method_) {
            continue;
        }

        bool matched = false;
        switch (entry.match_type) {
            case route_match_type::exact:
                matched = (path == entry.pattern);
                break;

            case route_match_type::prefix:
                matched = (path.find(entry.pattern) == 0);
                break;

            case route_match_type::regex:
                try {
                    std::regex re(entry.pattern);
                    matched = std::regex_match(path, re);
                } catch (...) {
                    matched = false;
                }
                break;
        }

        if (matched) {
            return entry.handler;
        }
    }

    return nullptr;
}

network::http::response http_server::make_404(const network::http::request& req) const {
    if (error_handler_) {
        return error_handler_(req, 404, "Not Found");
    }
    return make_response(404, "404 Not Found\n");
}

network::http::response http_server::make_500(const network::http::request& req,
                                                const std::string& error) const {
    if (error_handler_) {
        return error_handler_(req, 500, error);
    }
    return make_response(500, "500 Internal Server Error\n" + error);
}

network::http::response http_server::make_response(int status_code,
                                                     const std::string& body,
                                                     const std::string& content_type) const {
    network::http::response resp;
    resp.status_code = status_code;
    resp.reason_phrase = network::http::default_reason_phrase(status_code);
    resp.body = body;
    resp.headers["Content-Type"] = content_type;
    // Content-Length / Server / Connection 由 send_response 统一覆盖
    return resp;
}

}
