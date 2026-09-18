/**
 * @file http_client.cpp
 * @brief HTTP 客户端实现
 */

#include "network/api/http_client.hpp"
#include "network/core/url_parser.hpp"
#include "network/core/http_exception.hpp"
#include "message/print.hpp"
#include <filesystem>
#include <fstream>
#include <chrono>
#include <algorithm>

namespace network::api {

namespace http = network::http;

http_client::http_client(const http_client_config& config)
    : config_(config) {
    network::http::http_connection_config conn_config;
    conn_config.connect_timeout_ms = config.connect_timeout_ms;
    conn_config.read_timeout_ms = config.read_timeout_ms;
    conn_config.write_timeout_ms = config.write_timeout_ms;
    conn_config.keep_alive = config.keep_alive;

    // 从 base_url 解析 host 和 port
    if (!config.base_url.empty()) {
        network::http::url parsed;
        if (parsed.parse(config.base_url)) {
            conn_config.host = parsed.host;
            conn_config.port = parsed.port != 0 ? parsed.port
                               : (parsed.is_https() ? 443 : 80);
            conn_config.use_ssl = parsed.is_https();
        }
    }

    pool_ = std::make_unique<network::http::http_connection_pool>(conn_config, config.connection_pool_size);

    // 设置默认 User-Agent
    default_headers_["User-Agent"] = config.user_agent;
    default_headers_["Connection"] = config.keep_alive ? "keep-alive" : "close";
    default_headers_["Accept"] = "*/*";
}

http_client::~http_client() {
    if (pool_) {
        pool_->shutdown();
    }
}

http_client::http_client(http_client&&) noexcept = default;
http_client& http_client::operator=(http_client&&) noexcept = default;

// ==================== 连接归还 ====================

void http_client::release_conn(std::shared_ptr<network::http::http_connection> conn) {
    if (!conn) return;
    if (!config_.keep_alive) {
        // 非 keep-alive 模式：连接用完即弃（close 后 is_connected=false，
        // 连接池不再回收复用），避免复用已被服务端关闭的死连接
        conn->close();
    }
    pool_->release(std::move(conn));
}

// ==================== 基础请求方法 ====================

network::http::response http_client::get(const std::string& url) {
    return execute(build_request(network::http::method::get, url));
}

network::http::response http_client::post(const std::string& url,
                                           const std::string& body,
                                           const std::string& content_type) {
    return execute(build_request(network::http::method::post, url, body, content_type));
}

network::http::response http_client::put(const std::string& url,
                                          const std::string& body,
                                          const std::string& content_type) {
    return execute(build_request(network::http::method::put, url, body, content_type));
}

network::http::response http_client::del(const std::string& url) {
    return execute(build_request(network::http::method::del, url));
}

network::http::response http_client::head(const std::string& url) {
    return execute(build_request(network::http::method::head, url));
}

network::http::response http_client::options(const std::string& url) {
    return execute(build_request(network::http::method::options, url));
}

network::http::response http_client::patch(const std::string& url,
                                            const std::string& body,
                                            const std::string& content_type) {
    return execute(build_request(network::http::method::patch, url, body, content_type));
}

network::http::response http_client::send(const network::http::request& req) {
    return execute(req);
}

// ==================== 异步请求方法 ====================

auto http_client::get_async(const std::string& url)
    -> std::future<network::http::response> {
    auto self = this;
    auto req = build_request(network::http::method::get, url);
    return std::async(std::launch::async, [self, req = std::move(req)]() mutable {
        return self->execute(std::move(req));
    });
}

auto http_client::post_async(const std::string& url,
                              const std::string& body,
                              const std::string& content_type)
    -> std::future<network::http::response> {
    auto self = this;
    auto req = build_request(network::http::method::post, url, body, content_type);
    return std::async(std::launch::async, [self, req = std::move(req)]() mutable {
        return self->execute(std::move(req));
    });
}

auto http_client::put_async(const std::string& url,
                             const std::string& body,
                             const std::string& content_type)
    -> std::future<network::http::response> {
    auto self = this;
    auto req = build_request(network::http::method::put, url, body, content_type);
    return std::async(std::launch::async, [self, req = std::move(req)]() mutable {
        return self->execute(std::move(req));
    });
}

auto http_client::del_async(const std::string& url)
    -> std::future<network::http::response> {
    auto self = this;
    auto req = build_request(network::http::method::del, url);
    return std::async(std::launch::async, [self, req = std::move(req)]() mutable {
        return self->execute(std::move(req));
    });
}

auto http_client::send_async(const network::http::request& req)
    -> std::future<network::http::response> {
    auto self = this;
    return std::async(std::launch::async, [self, req]() mutable {
        return self->execute(req);
    });
}

// ==================== 文件上传 ====================

network::http::response http_client::upload(const std::string& url,
                                             const std::string& file_path,
                                             const std::string& field_name,
                                             const std::string& file_name,
                                             const network::http::query_params_type& extra_fields,
                                             upload_progress_fn progress) {
    namespace http = network::http;

    // 检查文件是否存在
    if (!std::filesystem::exists(file_path)) {
        throw http::http_exception("File not found: " + file_path);
    }

    // 构建 multipart
    http::multipart_encoder encoder;
    for (const auto& [key, value] : extra_fields) {
        encoder.add_field(http::multipart_field::text(key, value));
    }

    std::string fname = file_name.empty() ? std::filesystem::path(file_path).filename().string() : file_name;
    encoder.add_field(http::multipart_field::file(field_name, fname, file_path));

    // 构建请求
    auto req = build_request(http::method::post, url);
    req.headers["Content-Type"] = encoder.content_type();

    // 获取连接并发送
    auto conn = pool_->acquire();
    try {
        // 发送请求头
        std::string head = req.serialize_head();
        conn->send_body_chunk(reinterpret_cast<const uint8_t*>(head.data()), head.size());

        // 流式发送 multipart body
        if (progress) {
            size_t total = encoder.encoded_size();
            size_t written = 0;

            // 使用回调方式分块发送
            auto write_fn = [&](const char* data, size_t len) {
                conn->send_body_chunk(reinterpret_cast<const uint8_t*>(data), len);
                written += len;
                progress(written, total);
            };

            // 简化实现：先编码到内存
            auto encoded = encoder.encode();
            conn->send_body_chunk(encoded.data(), encoded.size());
        } else {
            auto encoded = encoder.encode();
            conn->send_body_chunk(encoded.data(), encoded.size());
        }

        // 接收响应
        std::string raw_response;
        uint8_t buffer[4096];
        size_t bytes_received = 0;

        if (!conn->receive_data(buffer, sizeof(buffer), bytes_received) || bytes_received == 0) {
            throw http::http_exception("Failed to receive upload response");
        }
        raw_response.append(reinterpret_cast<char*>(buffer), bytes_received);

        while (raw_response.find("\r\n\r\n") == std::string::npos) {
            if (!conn->receive_data(buffer, sizeof(buffer), bytes_received) || bytes_received == 0) break;
            raw_response.append(reinterpret_cast<char*>(buffer), bytes_received);
        }

        auto resp = http::http_parser::parse_response(raw_response);
        release_conn(std::move(conn));
        return resp;
    } catch (...) {
        release_conn(std::move(conn));
        throw;
    }
}

network::http::response http_client::upload(const std::string& url,
                                             const std::string& file_name,
                                             const uint8_t* data,
                                             size_t length,
                                             const std::string& field_name,
                                             const network::http::query_params_type& extra_fields,
                                             upload_progress_fn progress) {
    namespace http = network::http;

    http::multipart_encoder encoder;
    for (const auto& [key, value] : extra_fields) {
        encoder.add_field(http::multipart_field::text(key, value));
    }
    encoder.add_field(http::multipart_field::file(field_name, file_name, data, length));

    auto req = build_request(http::method::post, url);
    req.headers["Content-Type"] = encoder.content_type();

    auto conn = pool_->acquire();
    try {
        std::string head = req.serialize_head();
        conn->send_body_chunk(reinterpret_cast<const uint8_t*>(head.data()), head.size());

        auto encoded = encoder.encode();
        if (progress) {
            progress(0, encoded.size());
        }
        conn->send_body_chunk(encoded.data(), encoded.size());
        if (progress) {
            progress(encoded.size(), encoded.size());
        }

        std::string raw_response;
        uint8_t buffer[4096];
        size_t bytes_received = 0;

        if (!conn->receive_data(buffer, sizeof(buffer), bytes_received) || bytes_received == 0) {
            throw http::http_exception("Failed to receive upload response");
        }
        raw_response.append(reinterpret_cast<char*>(buffer), bytes_received);

        while (raw_response.find("\r\n\r\n") == std::string::npos) {
            if (!conn->receive_data(buffer, sizeof(buffer), bytes_received) || bytes_received == 0) break;
            raw_response.append(reinterpret_cast<char*>(buffer), bytes_received);
        }

        auto resp = http::http_parser::parse_response(raw_response);
        release_conn(std::move(conn));
        return resp;
    } catch (...) {
        release_conn(std::move(conn));
        throw;
    }
}

// ==================== 文件下载 ====================

download_result http_client::download(const std::string& url,
                                       const std::string& save_path,
                                       int64_t offset,
                                       download_progress_fn progress) {
    namespace http = network::http;

    download_result result;
    result.success = false;

    auto start_time = std::chrono::steady_clock::now();

    // 解析完整 URL 获取 host/port/ssl
    http::url parsed_url;
    std::string full_url = build_full_url(url);
    if (!parsed_url.parse(full_url)) {
        // URL 解析失败，直接返回（success=false 已设置）
        return result;
    }

    // 确定端口
    uint16_t port = parsed_url.port;
    if (port == 0) {
        port = parsed_url.is_https() ? 443 : 80;
    }

    // 构建请求路径（含 query）
    std::string path = parsed_url.path;
    if (!parsed_url.query.empty()) {
        path += "?" + parsed_url.query;
    }

    // 构建请求
    auto req = build_request(http::method::get, url);
    if (offset > 0) {
        req.headers["Range"] = "bytes=" + std::to_string(offset) + "-";
    }

    // 创建临时连接（不使用连接池，因为 host 可能不同）
    http::http_connection_config conn_config;
    conn_config.host = parsed_url.host;
    conn_config.port = port;
    conn_config.use_ssl = parsed_url.is_https();
    conn_config.connect_timeout_ms = config_.connect_timeout_ms;
    conn_config.read_timeout_ms = config_.read_timeout_ms;
    conn_config.write_timeout_ms = config_.write_timeout_ms;
    conn_config.keep_alive = false;  // 单次下载，不保持连接

    http::http_connection conn(conn_config);
    if (!conn.connect()) {
        // 连接失败，直接返回（success=false 已设置）
        return result;
    }

    try {
        // 发送请求头
        std::string head = req.serialize_head();
        conn.send_body_chunk(reinterpret_cast<const uint8_t*>(head.data()), head.size());

        // 接收响应头部
        std::string raw_response;
        uint8_t buffer[4096];
        size_t bytes_received = 0;

        if (!conn.receive_data(buffer, sizeof(buffer), bytes_received) || bytes_received == 0) {
            throw http::http_exception("Failed to receive download response");
        }
        raw_response.append(reinterpret_cast<char*>(buffer), bytes_received);

        while (raw_response.find("\r\n\r\n") == std::string::npos) {
            if (!conn.receive_data(buffer, sizeof(buffer), bytes_received) || bytes_received == 0) break;
            raw_response.append(reinterpret_cast<char*>(buffer), bytes_received);
        }

        auto resp = http::http_parser::parse_response(raw_response);

        // 检查状态码
        if (resp.status_code != 200 && resp.status_code != 206) {
            result.response = resp;
            auto end_time = std::chrono::steady_clock::now();
            result.elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(end_time - start_time).count();
            return result;
        }

        // 打开输出文件
        std::ofstream ofs(save_path, (offset > 0 ? (std::ios::binary | std::ios::app) : std::ios::binary));
        if (!ofs.is_open()) {
            throw http::http_exception("Cannot open file for writing: " + save_path);
        }

        int64_t total_size = resp.content_length();
        int64_t downloaded = (offset > 0 ? offset : 0);
        int64_t expected_total = (total_size > 0) ? (total_size + offset) : -1;

        // 先写入已在头部响应中收到的 body 数据
        if (!resp.body.empty()) {
            ofs.write(resp.body.data(), resp.body.size());
            downloaded += resp.body.size();
            if (progress) {
                progress(static_cast<size_t>(downloaded), expected_total);
            }
        }

        // 如果 content_length 已知且已收完，跳过额外读取
        bool need_more = (total_size <= 0) || (downloaded < total_size);

        // 流式接收剩余 body 并写入文件
        while (need_more) {
            if (!conn.receive_data(buffer, sizeof(buffer), bytes_received) || bytes_received == 0) break;

            ofs.write(reinterpret_cast<char*>(buffer), bytes_received);
            downloaded += bytes_received;

            if (progress) {
                progress(static_cast<size_t>(downloaded), expected_total);
            }

            if (total_size > 0 && downloaded >= total_size) break;
        }

        ofs.close();

        auto end_time = std::chrono::steady_clock::now();
        result.success = true;
        result.file_path = save_path;
        result.file_size = downloaded;
        result.elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(end_time - start_time).count();
        result.response = resp;

        conn.close();
        return result;
    } catch (...) {
        conn.close();
        throw;
    }
}

// ==================== 配置方法 ====================

void http_client::set_auth(std::unique_ptr<network::http::auth_handler> auth) {
    auth_ = std::move(auth);
}

void http_client::set_default_header(const std::string& key, const std::string& value) {
    default_headers_[key] = value;
}

void http_client::remove_default_header(const std::string& key) {
    default_headers_.erase(key);
}

const http_client_config& http_client::config() const {
    return config_;
}

void http_client::set_config(const http_client_config& config) {
    config_ = config;
}

// ==================== 私有方法 ====================

std::string http_client::build_full_url(const std::string& url) const {
    if (url.empty()) return config_.base_url;
    if (url.find("://") != std::string::npos) return url;
    if (!config_.base_url.empty()) {
        std::string base = config_.base_url;
        if (base.back() != '/' && url.front() != '/') {
            base += "/";
        } else if (base.back() == '/' && url.front() == '/') {
            base.pop_back();
        }
        return base + url;
    }
    return url;
}

network::http::request http_client::build_request(network::http::method m,
                                                   const std::string& url,
                                                   const std::string& body,
                                                   const std::string& content_type) const {
    network::http::request req;
    req.set_method(m);
    req.set_url(build_full_url(url));

    // 应用默认头部
    for (const auto& [key, value] : default_headers_) {
        req.headers[key] = value;
    }

    // 应用鉴权
    if (auth_) {
        auth_->apply(req);
    }

    // 设置请求体
    if (!body.empty()) {
        req.set_body(body, content_type.empty() ? network::http::mime::application_json : content_type);
    }

    return req;
}

network::http::response http_client::execute(network::http::request req) {
    namespace http = network::http;

    http::redirect_handler redirector(config_.follow_redirects ? config_.max_redirects : 0);
    http::response final_resp;

    auto conn = pool_->acquire();
    try {
        for (;;) {
            // 发送请求
            std::string head = req.serialize_head();
            conn->send_body_chunk(reinterpret_cast<const uint8_t*>(head.data()), head.size());

            // 发送请求体
            if (req.body_type_ == http::body_type::text && !req.body.empty()) {
                conn->send_body_chunk(reinterpret_cast<const uint8_t*>(req.body.data()), req.body.size());
            } else if (req.body_type_ == http::body_type::binary && !req.body_binary.empty()) {
                conn->send_body_chunk(req.body_binary.data(), req.body_binary.size());
            }

            // 接收响应
            std::string raw_response;
            uint8_t buffer[4096];
            size_t bytes_received = 0;

            if (!conn->receive_data(buffer, sizeof(buffer), bytes_received) || bytes_received == 0) {
                throw http::http_exception("Failed to receive response");
            }
            raw_response.append(reinterpret_cast<char*>(buffer), bytes_received);

            while (raw_response.find("\r\n\r\n") == std::string::npos) {
                if (!conn->receive_data(buffer, sizeof(buffer), bytes_received) || bytes_received == 0) break;
                raw_response.append(reinterpret_cast<char*>(buffer), bytes_received);
            }

            auto resp = http::http_parser::parse_response(raw_response);

            // 读取 body
            auto cl = resp.content_length();
            if (cl > 0) {
                size_t body_so_far = resp.body.size();
                if (body_so_far < static_cast<size_t>(cl)) {
                    size_t remaining = static_cast<size_t>(cl) - body_so_far;
                    while (remaining > 0) {
                        if (!conn->receive_data(buffer, sizeof(buffer), bytes_received) || bytes_received == 0) break;
                        size_t to_append = std::min(bytes_received, remaining);
                        resp.body.append(reinterpret_cast<char*>(buffer), to_append);
                        remaining -= to_append;
                    }
                }
            }

            // 检查重定向
            if (redirector.should_follow(resp)) {
                auto next_url = resp.location().value();
                redirector.record(resp, next_url);
                req = redirector.build_redirect_request(req, resp);

                // 检查是否需要重新连接（不同 host）
                network::http::url next_parsed;
                next_parsed.parse(next_url);
                if (next_parsed.host != conn->config().host ||
                    next_parsed.port != conn->config().port) {
                    conn->close();
                    conn = pool_->acquire();
                }
                continue;
            }

            final_resp = std::move(resp);
            break;
        }

        release_conn(std::move(conn));
    } catch (...) {
        release_conn(std::move(conn));
        throw;
    }

    // 检查重定向限制
    if (redirector.is_limit_reached()) {
        throw http::http_redirect_limit_exceeded(
            redirector.max_redirects(),
            redirector.chain().empty() ? "" : redirector.chain().back().location);
    }

    return final_resp;
}

}
