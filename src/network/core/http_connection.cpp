/**
 * @file http_connection.cpp
 * @brief HTTP 连接管理实现
 */

#include "network/core/http_connection.hpp"
#include "network/core/http_exception.hpp"
#include "network/core/ssl_context.hpp"
#include "message/print.hpp"

// OpenSSL for SNI
#ifdef MYLIB_SSL_ENABLED
#include <openssl/ssl.h>
#include <openssl/tls1.h>
#endif

namespace network::http {

// ========== http_connection ==========

http_connection::http_connection(const http_connection_config& config)
    : config_(config) {}

http_connection::~http_connection() {
    close();
}

// SSL 清理辅助函数
static void cleanup_ssl(void*& ssl_ptr) {
    if (ssl_ptr) {
        network::ssl_context::instance().shutdown(ssl_ptr);
        network::ssl_context::instance().destroy_ssl(ssl_ptr);
        ssl_ptr = nullptr;
    }
}

http_connection::http_connection(http_connection&& other) noexcept
    : config_(other.config_)
    , client_(std::move(other.client_)) {}

http_connection& http_connection::operator=(http_connection&& other) noexcept {
    if (this != &other) {
        close();
        config_ = other.config_;
        client_ = std::move(other.client_);
    }
    return *this;
}

bool http_connection::connect() {
    socket_config sock_config;
    sock_config.timeout_ms = config_.connect_timeout_ms;
    sock_config.keep_alive = config_.keep_alive;
    sock_config.recv_timeout_ms = config_.read_timeout_ms;
    sock_config.send_timeout_ms = config_.write_timeout_ms;
    client_ = std::make_unique<network::tcp_client>(sock_config);

    auto result = client_->connect(config_.host, config_.port);
    if (!result.ok()) {
        print(MES::_err, "<HTTP_Conn> Connection failed: " + result.error_string());
        client_.reset();
        return false;
    }

    // 如果启用 SSL，执行 TLS 握手
    if (config_.use_ssl) {
        auto& ssl_ctx = network::ssl_context::instance();

        // 确保 SSL 库已初始化
        if (!ssl_ctx.is_initialized()) {
            if (!ssl_ctx.initialize()) {
                print(MES::_err, "<HTTP_Conn> Failed to initialize SSL");
                close();
                return false;
            }
        }

        // 创建 SSL 对象
        ssl_ = ssl_ctx.create_ssl();
        if (!ssl_) {
            print(MES::_err, "<HTTP_Conn> Failed to create SSL object");
            close();
            return false;
        }

        // 设置套接字
        if (!ssl_ctx.set_fd(ssl_, static_cast<int>(client_->get_handle()))) {
            print(MES::_err, "<HTTP_Conn> Failed to set SSL fd");
            close();
            return false;
        }

        // 设置服务器名称指示（SNI）
        SSL* ssl_obj = static_cast<SSL*>(ssl_);
        SSL_set_tlsext_host_name(ssl_obj, config_.host.c_str());

        // 执行 TLS 握手
        if (!ssl_ctx.handshake(ssl_)) {
            print(MES::_err, "<HTTP_Conn> SSL handshake failed");
            close();
            return false;
        }

        print(MES::_log, "<HTTP_Conn> SSL handshake completed");
    }

    print(MES::_log, "<HTTP_Conn> Connected to " + config_.host + ":" + std::to_string(config_.port));
    return true;
}

void http_connection::close() {
    // 先关闭 SSL 连接
    cleanup_ssl(ssl_);

    if (client_) {
        client_->disconnect();
        client_.reset();
    }
}

response http_connection::send(const request& req) {
    if (!client_ || !client_->is_connected()) {
        if (!connect()) {
            throw http_connection_failed(config_.host, config_.port, "Cannot establish connection");
        }
    }

    send_request_head(req);

    // 发送请求体
    if (req.body_type_ == body_type::text && !req.body.empty()) {
        if (ssl_) {
            if (!send_ssl_data(reinterpret_cast<const uint8_t*>(req.body.data()), req.body.size())) {
                throw http_exception("Failed to send request body via SSL");
            }
        } else {
            auto send_result = client_->send_data(
                reinterpret_cast<const uint8_t*>(req.body.data()), req.body.size());
            if (!send_result.ok()) {
                throw http_exception("Failed to send request body: " + send_result.error_string());
            }
        }
    } else if (req.body_type_ == body_type::binary && !req.body_binary.empty()) {
        if (ssl_) {
            if (!send_ssl_data(req.body_binary.data(), req.body_binary.size())) {
                throw http_exception("Failed to send request body via SSL");
            }
        } else {
            auto send_result = client_->send_data(req.body_binary.data(), req.body_binary.size());
            if (!send_result.ok()) {
                throw http_exception("Failed to send request body: " + send_result.error_string());
            }
        }
    }

    // 接收响应
    std::string raw_response;
    uint8_t buffer[4096];
    size_t bytes_received = 0;

    if (ssl_) {
        if (!receive_ssl_data(buffer, sizeof(buffer), bytes_received) || bytes_received == 0) {
            throw http_exception("Failed to receive response via SSL");
        }
    } else {
        auto recv_result = client_->receive_data(buffer, sizeof(buffer), bytes_received);
        if (!recv_result.ok() || bytes_received == 0) {
            throw http_exception("Failed to receive response");
        }
    }

    raw_response.append(reinterpret_cast<char*>(buffer), bytes_received);

    // 检查是否收到完整头部
    while (raw_response.find("\r\n\r\n") == std::string::npos) {
        if (ssl_) {
            if (!receive_ssl_data(buffer, sizeof(buffer), bytes_received) || bytes_received == 0) break;
        } else {
            auto recv_result = client_->receive_data(buffer, sizeof(buffer), bytes_received);
            if (!recv_result.ok() || bytes_received == 0) break;
        }
        raw_response.append(reinterpret_cast<char*>(buffer), bytes_received);
    }

    // 解析响应
    auto resp = http_parser::parse_response(raw_response);

    // 读取剩余的 body
    auto cl = resp.content_length();
    if (cl > 0) {
        size_t body_so_far = resp.body.size();
        if (body_so_far < static_cast<size_t>(cl)) {
            size_t remaining = static_cast<size_t>(cl) - body_so_far;
            while (remaining > 0) {
                if (ssl_) {
                    if (!receive_ssl_data(buffer, sizeof(buffer), bytes_received) || bytes_received == 0) break;
                } else {
                    auto recv_result = client_->receive_data(buffer, sizeof(buffer), bytes_received);
                    if (!recv_result.ok() || bytes_received == 0) break;
                }
                size_t to_append = std::min(bytes_received, remaining);
                resp.body.append(reinterpret_cast<char*>(buffer), to_append);
                resp.body_binary.insert(resp.body_binary.end(), buffer, buffer + to_append);
                remaining -= to_append;
            }
        }
    } else if (resp.is_chunked()) {
        // 简单的 chunked 处理（已包含在 raw_response 中的部分）
        // 完整的 chunked 处理需要更多逻辑
    }

    return resp;
}

response http_connection::send_head(const request& req) {
    request head_req = req;
    head_req.set_method(method::head);
    return send(head_req);
}

response http_connection::send_raw(const std::string& raw_data) {
    if (!client_ || !client_->is_connected()) {
        if (!connect()) {
            throw http_connection_failed(config_.host, config_.port, "Cannot establish connection");
        }
    }

    if (ssl_) {
        if (!send_ssl_data(reinterpret_cast<const uint8_t*>(raw_data.data()), raw_data.size())) {
            throw http_exception("Failed to send raw data via SSL");
        }
    } else {
        auto send_result = client_->send_data(
            reinterpret_cast<const uint8_t*>(raw_data.data()), raw_data.size());
        if (!send_result.ok()) {
            throw http_exception("Failed to send raw data: " + send_result.error_string());
        }
    }

    std::string raw_response;
    uint8_t buffer[4096];
    size_t bytes_received = 0;

    if (ssl_) {
        if (!receive_ssl_data(buffer, sizeof(buffer), bytes_received) || bytes_received == 0) {
            throw http_exception("Failed to receive response via SSL");
        }
    } else {
        auto recv_result = client_->receive_data(buffer, sizeof(buffer), bytes_received);
        if (!recv_result.ok() || bytes_received == 0) {
            throw http_exception("Failed to receive response");
        }
    }

    raw_response.append(reinterpret_cast<char*>(buffer), bytes_received);

    while (raw_response.find("\r\n\r\n") == std::string::npos) {
        if (ssl_) {
            if (!receive_ssl_data(buffer, sizeof(buffer), bytes_received) || bytes_received == 0) break;
        } else {
            auto recv_result = client_->receive_data(buffer, sizeof(buffer), bytes_received);
            if (!recv_result.ok() || bytes_received == 0) break;
        }
        raw_response.append(reinterpret_cast<char*>(buffer), bytes_received);
    }

    return http_parser::parse_response(raw_response);
}

bool http_connection::is_connected() const {
    return client_ && client_->is_connected();
}

const http_connection_config& http_connection::config() const {
    return config_;
}

void http_connection::send_body_chunk(const uint8_t* data, size_t length) {
    if (!client_ || !client_->is_connected()) {
        throw http_exception("Not connected");
    }

    if (ssl_) {
        if (!send_ssl_data(data, length)) {
            throw http_exception("Failed to send body chunk via SSL");
        }
    } else {
        auto send_result = client_->send_data(data, length);
        if (!send_result.ok()) {
            throw http_exception("Failed to send body chunk: " + send_result.error_string());
        }
    }
}

network::tcp_client& http_connection::raw_client() {
    return *client_;
}

bool http_connection::receive_data(uint8_t* buffer, size_t buffer_size, size_t& bytes_received) {
    if (ssl_) {
        return receive_ssl_data(buffer, buffer_size, bytes_received);
    } else {
        auto recv_result = client_->receive_data(buffer, buffer_size, bytes_received);
        return recv_result.ok() && bytes_received > 0;
    }
}

bool http_connection::send_ssl_data(const uint8_t* data, size_t length) {
    if (!ssl_) return false;
    auto& ssl_ctx = network::ssl_context::instance();
    int sent = ssl_ctx.send(ssl_, data, length);
    NETWORK_SSL_FRAME_LOG("<SSL> Send " + std::to_string(length) + " bytes, result=" + std::to_string(sent));
    return sent > 0;
}

bool http_connection::receive_ssl_data(uint8_t* buffer, size_t buffer_size, size_t& bytes_received) {
    if (!ssl_) {
        bytes_received = 0;
        return false;
    }
    auto& ssl_ctx = network::ssl_context::instance();
    NETWORK_SSL_FRAME_LOG("<SSL> Waiting to receive (buffer_size=" + std::to_string(buffer_size) + ")...");
    int received = ssl_ctx.receive(ssl_, buffer, buffer_size);
    NETWORK_SSL_FRAME_LOG("<SSL> Receive result=" + std::to_string(received));
    if (received < 0) {
        bytes_received = 0;
        // 错误路径保留精简错误可观测性（不在逐帧洪峰路径）。
        print(MES::_err, "<SSL> Receive failed, result=" + std::to_string(received));
        return false;
    }
    bytes_received = static_cast<size_t>(received);
    return true;
}

void http_connection::send_request_head(const request& req) {
    std::string raw = req.serialize_head();

    if (ssl_) {
        // 使用 SSL 发送
        if (!send_ssl_data(reinterpret_cast<const uint8_t*>(raw.data()), raw.size())) {
            throw http_exception("Failed to send request head via SSL");
        }
    } else {
        // 使用普通 TCP 发送
        auto send_result = client_->send_data(
            reinterpret_cast<const uint8_t*>(raw.data()), raw.size());
        if (!send_result.ok()) {
            throw http_exception("Failed to send request head: " + send_result.error_string());
        }
    }
}

// ========== http_connection_pool ==========

http_connection_pool::http_connection_pool(const http_connection_config& config, size_t max_size)
    : config_(config), max_size_(max_size) {}

http_connection_pool::~http_connection_pool() {
    shutdown();
}

std::shared_ptr<http_connection> http_connection_pool::acquire() {
    std::unique_lock<std::mutex> lock(mutex_);

    if (is_shutdown_) {
        throw http_exception("Connection pool is shut down");
    }

    // 尝试从空闲池获取有效连接
    while (!pool_.empty()) {
        auto conn = pool_.back();
        pool_.pop_back();

        // 检查连接是否仍然有效
        if (conn->is_connected()) {
            in_use_.push_back(conn);
            return conn;
        }
        // 无效连接，丢弃并继续尝试
        conn->close();
    }

    // 创建新连接
    if (in_use_.size() < max_size_) {
        auto conn = std::make_shared<http_connection>(config_);
        if (conn->connect()) {
            in_use_.push_back(conn);
            return conn;
        }
        throw http_connection_failed(config_.host, config_.port, "Pool connection failed");
    }

    // 等待可用连接
    cv_.wait(lock, [this] {
        return !pool_.empty() || is_shutdown_;
    });

    if (is_shutdown_) {
        throw http_exception("Connection pool shut down while waiting");
    }

    // 再次尝试从池中获取有效连接
    while (!pool_.empty()) {
        auto conn = pool_.back();
        pool_.pop_back();

        if (conn->is_connected()) {
            in_use_.push_back(conn);
            return conn;
        }
        conn->close();
    }

    // 如果池中没有有效连接，创建新连接
    if (in_use_.size() < max_size_) {
        auto conn = std::make_shared<http_connection>(config_);
        if (conn->connect()) {
            in_use_.push_back(conn);
            return conn;
        }
    }

    throw http_exception("No available connection in pool");
}

std::shared_ptr<http_connection> http_connection_pool::try_acquire() {
    std::lock_guard<std::mutex> lock(mutex_);

    if (is_shutdown_) return nullptr;

    if (!pool_.empty()) {
        auto conn = pool_.back();
        pool_.pop_back();
        in_use_.push_back(conn);
        return conn;
    }

    if (in_use_.size() < max_size_) {
        auto conn = std::make_shared<http_connection>(config_);
        if (conn->connect()) {
            in_use_.push_back(conn);
            return conn;
        }
    }

    return nullptr;
}

void http_connection_pool::release(std::shared_ptr<http_connection> conn) {
    if (!conn) return;

    std::lock_guard<std::mutex> lock(mutex_);

    // 从 in_use 中移除
    auto it = std::find(in_use_.begin(), in_use_.end(), conn);
    if (it != in_use_.end()) {
        in_use_.erase(it);
    }

    if (is_shutdown_) {
        conn->close();
        return;
    }

    // 检查连接是否仍然有效
    if (conn->is_connected()) {
        pool_.push_back(conn);
    }
    cv_.notify_one();
}

void http_connection_pool::shutdown() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        is_shutdown_ = true;
    }

    cv_.notify_all();

    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& conn : pool_) {
        conn->close();
    }
    for (auto& conn : in_use_) {
        conn->close();
    }
    pool_.clear();
    in_use_.clear();
}

http_connection_pool::pool_status http_connection_pool::status() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return {
        pool_.size(),
        max_size_,
        in_use_.size(),
        is_shutdown_.load()
    };
}

}
