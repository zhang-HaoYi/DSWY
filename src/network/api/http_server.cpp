/**
 * @file http_server.cpp
 * @brief HTTP 服务器实现
 */

#include "network/api/http_server.hpp"
#include "message/print.hpp"
#include <sstream>
#include <algorithm>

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
        [](network::handle_type) {
            print(MES::_log, "<HTTP_Server> Client disconnected");
        });

    auto result = tcp_server_->listen(config_.port, config_.host, config_.backlog);
    if (!result.success) {
        print(MES::_err, "<HTTP_Server> Failed to start: " + result.error_message);
        return false;
    }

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
    (void)client;
    try {
        // 将接收到的数据转换为字符串
        std::string raw_request(reinterpret_cast<const char*>(data), length);

        // 解析 HTTP 请求
        auto req = network::http::http_parser::parse_request(raw_request);

        // 处理请求
        auto resp = handle_request(req);

        // 序列化响应
        std::ostringstream oss;
        oss << network::http::version_to_string(resp.version_) << " "
            << resp.status_code << " "
            << (resp.reason_phrase.empty() ?
                network::http::default_reason_phrase(resp.status_code) :
                resp.reason_phrase) << "\r\n";

        for (const auto& [key, value] : resp.headers) {
            oss << key << ": " << value << "\r\n";
        }
        oss << "\r\n";
        oss << resp.body;

        std::string response_str = oss.str();
        network::platform::detail::send_socket(
            client, response_str.data(), response_str.size());

    } catch (const std::exception& e) {
        print(MES::_err, "<HTTP_Server> Error handling request: " + std::string(e.what()));

        auto resp = make_500(network::http::request(), e.what());
        std::ostringstream oss;
        oss << "HTTP/1.1 500 Internal Server Error\r\n"
            << "Content-Type: text/plain\r\n"
            << "Connection: close\r\n"
            << "\r\n"
            << resp.body;

        std::string response_str = oss.str();
        network::platform::detail::send_socket(
            client, response_str.data(), response_str.size());
    }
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

    for (const auto& entry : routes_) {
        // 检查方法匹配（method 为 get 时匹配任意方法）
        if (entry.method != network::http::method::get &&
            entry.method != req.method_) {
            continue;
        }

        bool matched = false;
        switch (entry.match_type) {
            case route_match_type::exact:
                matched = (req.url_ == entry.pattern);
                break;

            case route_match_type::prefix:
                matched = (req.url_.find(entry.pattern) == 0);
                break;

            case route_match_type::regex:
                try {
                    std::regex re(entry.pattern);
                    matched = std::regex_match(req.url_, re);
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
    resp.headers["Content-Length"] = std::to_string(body.size());
    resp.headers["Server"] = config_.server_name;
    resp.headers["Connection"] = "close";
    return resp;
}

}
