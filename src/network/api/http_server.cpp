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
#include <cstdio>

namespace network::api {

namespace {

// stop() 等待流式线程的最长时间，避免阻塞处理器导致优雅关闭无限等待。
constexpr auto kStreamStopTimeout = std::chrono::milliseconds(2000);

// 将长度编码为 chunked 分帧使用的十六进制字符串（无前缀、小写）。
std::string chunk_size_hex(size_t length) {
    char buffer[32] = {};
    std::snprintf(buffer, sizeof(buffer), "%zx", length);
    return std::string(buffer);
}

// 尽力发送完整数据；底层 send_socket 可能只发送部分字节。
bool send_all(network::handle_type client, const char* data, size_t length) {
    size_t sent = 0;
    while (sent < length) {
        const int written = network::platform::detail::send_socket(
            client, data + sent, length - sent);
        if (written <= 0) {
            return false;
        }
        sent += static_cast<size_t>(written);
    }
    return true;
}

} // namespace

http_server::http_server(const http_server_config& config)
    : config_(config),
      streaming_clients_(std::make_shared<std::unordered_set<network::handle_type>>()),
      stream_clients_mutex_(std::make_shared<std::mutex>()) {
    tcp_server_ = std::make_unique<network::tcp_server>();
}

http_server::~http_server() {
    stop();
    // 兜底：stop() 超时后仍可能有任务的线程未 join，detach 避免 std::terminate。
    std::lock_guard<std::mutex> lock(stream_tasks_mutex_);
    for (auto& task : stream_tasks_) {
        if (task.thread.joinable()) {
            task.thread.detach();
        }
    }
    stream_tasks_.clear();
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

void http_server::stream_get(const std::string& path, stream_response response,
                              route_match_type match_type) {
    stream_route(path, network::http::method::get, std::move(response), match_type);
}

void http_server::stream_route(const std::string& path, network::http::method method,
                                stream_response response, route_match_type match_type) {
    std::lock_guard<std::mutex> lock(route_mutex_);
    route_stream_entry entry;
    entry.pattern = path;
    entry.match_type = match_type;
    entry.method = method;
    entry.response = std::move(response);
    stream_routes_.push_back(std::move(entry));

    print(MES::_log, "<HTTP_Server> Stream route registered: " +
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
    if (!result.ok()) {
        print(MES::_err, "<HTTP_Server> Failed to start: " + result.error_string());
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

    // 先关闭监听：新连接不再 accept，避免任务列表交换后仍有 worker 写入任务。
    tcp_server_->stop();

    // 通知活跃流式连接断开，让阻塞中的处理器/写出尽早结束。
    {
        std::lock_guard<std::mutex> lock(*stream_clients_mutex_);
        for (network::handle_type client : *streaming_clients_) {
            network::platform::detail::shutdown_socket(client);
        }
    }

    // 交换出当前任务并等待（带超时兜底），随后 join；超时未结束的线程 detach。
    std::vector<stream_task> tasks;
    {
        std::lock_guard<std::mutex> lock(stream_tasks_mutex_);
        tasks.swap(stream_tasks_);
    }
    const auto deadline = std::chrono::steady_clock::now() + kStreamStopTimeout;
    for (;;) {
        bool all_done = true;
        for (const auto& task : tasks) {
            if (task.done && !task.done->load()) {
                all_done = false;
                break;
            }
        }
        if (all_done || std::chrono::steady_clock::now() >= deadline) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    for (auto& task : tasks) {
        if (task.thread.joinable()) {
            if (task.done && task.done->load()) {
                task.thread.join();
            } else {
                // 超时仍未结束：detach，避免 join 无限等待或析构触发 std::terminate。
                task.thread.detach();
            }
        }
    }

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

        // 3. 流式路由优先：该连接交由专用线程逐块写出，不再参与 pipelining
        {
            std::lock_guard<std::mutex> lock(*stream_clients_mutex_);
            if (streaming_clients_->count(client) != 0) {
                return;
            }
        }
        if (find_stream_handler(req).has_value()) {
            handle_stream(client, req, should_keep_alive(req));
            return;
        }

        // 4. 处理请求并决定 Keep-Alive
        bool keep_alive = should_keep_alive(req);
        network::http::response resp;
        try {
            resp = handle_request(req);
        } catch (const std::exception& e) {
            print(MES::_err, "<HTTP_Server> Error handling request: " + std::string(e.what()));
            resp = make_500(req, e.what());
            keep_alive = false;  // 出错时强制关闭连接
        }

        // 5. 发送响应
        send_response(client, resp, keep_alive);

        // 6. 若不保持连接，关闭 socket 并清理缓冲区
        if (!keep_alive) {
            network::platform::detail::shutdown_socket(client);
            std::lock_guard<std::mutex> lock(buffers_mutex_);
            client_buffers_.erase(client);
            return;
        }

        // 7. keep-alive 时继续循环：若缓冲区还有完整请求则继续处理
    }
}

void http_server::handle_client_disconnected(network::handle_type client) {
    std::lock_guard<std::mutex> lock(buffers_mutex_);
    client_buffers_.erase(client);
    std::lock_guard<std::mutex> stream_lock(*stream_clients_mutex_);
    streaming_clients_->erase(client);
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

stream_writer::stream_writer(network::handle_type client) : client_(client) {}

bool stream_writer::write(const char* data, size_t length) {
    if (failed_ || length == 0) {
        return !failed_;
    }
    std::string frame = chunk_size_hex(length) + "\r\n";
    if (!send_all(client_, frame.data(), frame.size()) ||
        !send_all(client_, data, length) ||
        !send_all(client_, "\r\n", 2)) {
        failed_ = true;
    }
    return !failed_;
}

bool stream_writer::write(const std::string& chunk) {
    return write(chunk.data(), chunk.size());
}

bool stream_writer::fail() const {
    return failed_;
}

bool stream_writer::finish() {
    if (failed_) {
        return false;
    }
    if (finished_) {
        return true;
    }
    if (!send_all(client_, "0\r\n\r\n", 5)) {
        failed_ = true;
        return false;
    }
    finished_ = true;
    return true;
}

bool stream_writer::is_finished() const {
    return finished_;
}

std::optional<stream_response> http_server::find_stream_handler(const network::http::request& req) const {
    std::lock_guard<std::mutex> lock(route_mutex_);

    std::string path = req.url_;
    auto qmark = path.find('?');
    if (qmark != std::string::npos) {
        path = path.substr(0, qmark);
    }
    auto hash = path.find('#');
    if (hash != std::string::npos) {
        path = path.substr(0, hash);
    }

    for (const auto& entry : stream_routes_) {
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
            return entry.response;
        }
    }
    return std::nullopt;
}

bool http_server::handle_stream(network::handle_type client,
                                 const network::http::request& req,
                                 bool keep_alive) {
    const auto desc_opt = find_stream_handler(req);
    if (!desc_opt || !desc_opt->handler) {
        return false;
    }

    // 发送流式响应头：强制 chunked，不生成 Content-Length。
    const stream_response& desc = *desc_opt;
    std::ostringstream oss;
    oss << "HTTP/1.1 " << desc.status_code << " "
        << (desc.reason_phrase.empty() ?
            network::http::default_reason_phrase(desc.status_code) :
            desc.reason_phrase) << "\r\n";
    auto headers = desc.headers;
    headers["Content-Type"] = desc.content_type;
    headers["Transfer-Encoding"] = "chunked";
    headers["Server"] = config_.server_name;
    headers["Connection"] = keep_alive ? "keep-alive" : "close";
    for (const auto& [key, value] : headers) {
        oss << key << ": " << value << "\r\n";
    }
    oss << "\r\n";
    const std::string head = oss.str();
    if (!send_all(client, head.data(), head.size())) {
        return false;
    }

    auto clients = streaming_clients_;
    auto clients_mutex = stream_clients_mutex_;
    {
        std::lock_guard<std::mutex> lock(*clients_mutex);
        clients->insert(client);
    }
    std::lock_guard<std::mutex> lock(buffers_mutex_);
    client_buffers_.erase(client);

    network::http::request captured_req = req;
    stream_response captured_desc = desc;
    auto done = std::make_shared<std::atomic<bool>>(false);
    // 只捕获共享状态与值，不捕获 this；stop() 超时后可安全 detach。
    std::thread worker([client, captured_req, captured_desc, keep_alive, done,
                        clients, clients_mutex]() mutable {
        bool writer_fail = false;
        try {
            stream_writer writer(client);
            captured_desc.handler(captured_req, writer);
            if (!writer.fail() && !writer.is_finished()) {
                writer.finish();
            }
            writer_fail = writer.fail();
        } catch (const std::exception& e) {
            writer_fail = true;
            print(MES::_err, "<HTTP_Server> Stream handler exception: " + std::string(e.what()));
        } catch (...) {
            writer_fail = true;
            print(MES::_err, "<HTTP_Server> Stream handler unknown exception");
        }
        if (!keep_alive || writer_fail) {
            network::platform::detail::shutdown_socket(client);
        }
        {
            std::lock_guard<std::mutex> lock(*clients_mutex);
            clients->erase(client);
        }
        done->store(true);
    });
    {
        // 与 stop() 的任务交换互为互斥：running_ 为 false 时不再入队，
        // 避免任务被交换后无人 join；线程不持有 this，可安全 detach。
        std::lock_guard<std::mutex> lock(stream_tasks_mutex_);
        if (running_) {
            stream_tasks_.push_back(stream_task{std::move(worker), done});
            return true;
        }
    }
    worker.detach();
    return false;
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
