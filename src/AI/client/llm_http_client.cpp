/**
 * llm_http_client.cpp — 统一 HTTP 客户端实现
 *
 * 职责:
 *  - 所有 LLM 后端通过此类发送 HTTP/HTTPS 请求
 *  - 底层使用项目 network 库 (network::api::http_client)
 *  - 统一连接池管理、超时控制、指数退避重试
 *  - 统一 JSON 响应解析与错误处理
 */

#include "AI/client/llm_http_client.h"
#include "AI/client/llm_sse_parser.h"
#include "AI/client/types.h"
#include "network/api/http_client.hpp"
#include "network/core/http_connection.hpp"
#include "network/core/http_sse_stream.hpp"
#include <stdexcept>
#include <thread>
#include <chrono>
#include <sstream>

namespace AI {
namespace llm {

// ========== URL 解析辅助 ==========

static void parse_url(const std::string& url, std::string& host, int& port, bool& use_ssl, std::string& path_prefix) {
    std::string rest = url;
    use_ssl = false;

    if (rest.size() >= 8 && rest.substr(0, 8) == "https://") {
        use_ssl = true;
        rest = rest.substr(8);
        port = 443;
    } else if (rest.size() >= 7 && rest.substr(0, 7) == "http://") {
        rest = rest.substr(7);
        port = 80;
    }

    // 分离 host:port/path
    auto slash = rest.find('/');
    std::string host_port = (slash != std::string::npos) ? rest.substr(0, slash) : rest;
    path_prefix = (slash != std::string::npos) ? rest.substr(slash) : "/";

    auto colon = host_port.find(':');
    if (colon != std::string::npos) {
        host = host_port.substr(0, colon);
        port = std::stoi(host_port.substr(colon + 1));
    } else {
        host = host_port;
    }
}

// ========== 构造 / 析构 ==========

llm_http_client::llm_http_client(const std::string& base_url, int timeout_sec,
                                 runtime::memory::MemoryToken* parent_token)
    : m_base_url(base_url)
    , m_timeout_sec(timeout_sec)
    , m_mem_token("llm_http", 4 * 1024 * 1024)  // 4MB default budget
{
    // 若提供父令牌，用子令牌替代默认独立令牌（预算从父令牌扣除）
    if (parent_token) {
        m_mem_token = parent_token->create_child("llm_http", 4 * 1024 * 1024);
    }

    std::string path_prefix;
    parse_url(base_url, m_host, m_port, m_use_ssl, path_prefix);

    // 创建 network::api::http_client (含连接池)
    network::api::http_client_config config;
    config.base_url = base_url;
    config.connect_timeout_ms = static_cast<uint32_t>(timeout_sec * 1000);
    config.read_timeout_ms = static_cast<uint32_t>(timeout_sec * 1000);
    config.write_timeout_ms = static_cast<uint32_t>(timeout_sec * 1000);
    // 关闭 keep_alive：服务端空闲超时关闭长连接后，复用死连接发送 body 会
    // 报 "Failed to send body chunk: connection aborted"（重试也走同一条死
    // 连接，4 次全失败）。LLM 请求频率低，新建连接开销可忽略，稳定优先。
    config.keep_alive = false;
    config.connection_pool_size = 4;

    m_client = std::make_unique<network::api::http_client>(config);

    // 设置默认请求头
    m_client->set_default_header("Content-Type", "application/json");
    m_client->set_default_header("Accept", "application/json");
}

llm_http_client::~llm_http_client() = default;

llm_http_client::llm_http_client(llm_http_client&&) noexcept = default;
llm_http_client& llm_http_client::operator=(llm_http_client&&) noexcept = default;

// ========== 配置 ==========

void llm_http_client::set_retry(int max_retries, int base_delay_ms)
{
    m_max_retries = std::max(0, max_retries);
    m_base_delay_ms = std::max(100, base_delay_ms);
}

void llm_http_client::set_ca_cert_path(const std::string& path)
{
    // project network 库通过 ssl_context 管理 SSL 配置
    // CA 证书路径由 network 层统一配置
    (void)path;
}

void llm_http_client::set_verify_peer(bool verify)
{
    // project network 库通过 ssl_context 管理 SSL 配置
    (void)verify;
}

void llm_http_client::set_default_header(const std::string& key, const std::string& value)
{
    if (m_client) {
        m_client->set_default_header(key, value);
    }
}

std::string llm_http_client::get_response_header(const std::string& name) const
{
    if (!name.empty() && !m_last_response_header.empty()) {
        return m_last_response_header;
    }
    return {};
}

// ========== 响应处理 ==========

static nlohmann::json parse_and_check_response(const network::http::response& resp, const std::string& method_name) {
    int status = resp.status_code;

    if (status == 0) {
        throw std::runtime_error("HTTP request failed: no response received (" + method_name + ")");
    }

    // 解析 JSON
    nlohmann::json j;
    try {
        j = nlohmann::json::parse(resp.body);
    } catch (const nlohmann::json::parse_error& e) {
        throw std::runtime_error(
            "Failed to parse JSON response (status " + std::to_string(status) + "): " +
            e.what() + "\nBody: " + resp.body.substr(0, 500));
    }

    // 检查 HTTP 错误
    if (status < 200 || status >= 300) {
        std::string error_msg;
        if (j.contains("error")) {
            auto& err = j["error"];
            if (err.is_string()) {
                error_msg = err.get<std::string>();
            } else if (err.is_object() && err.contains("message")) {
                error_msg = err["message"].get<std::string>();
            }
        }
        throw std::runtime_error(
            "HTTP " + std::to_string(status) + ": " + error_msg);
    }

    return j;
}

// ========== POST (带重试) ==========

nlohmann::json llm_http_client::post(const std::string& path, const nlohmann::json& body)
{
    std::string body_str = body.dump();
    std::string last_error_msg;

    for (int attempt = 0; attempt <= m_max_retries; ++attempt) {
        try {
            auto resp = m_client->post(path, body_str, "application/json");

            // 缓存响应头 (x-request-id 等)
            if (resp.has_header("x-request-id")) {
                m_last_response_header = resp.get_header("x-request-id");
            }

            // 成功 (2xx) 或客户端错误 (4xx) 都直接返回，不重试
            // 只对服务端错误 (5xx) 和网络异常进行重试
            if (!resp.is_server_error()) {
                return parse_and_check_response(resp, "POST " + path);
            }

            // 服务端错误，准备重试
            last_error_msg = "HTTP " + std::to_string(resp.status_code);
        } catch (const std::runtime_error& e) {
            // JSON 解析成功但 HTTP 错误码，不重试（已由上面的 is_server_error 逻辑处理）
            // 如果是 5xx 的 JSON 解析结果，会在 parse_and_check_response 中抛出
            last_error_msg = e.what();

            // 检查是否是 HTTP 状态码错误（来自 parse_and_check_response）
            if (last_error_msg.find("HTTP ") == 0) {
                // 这是 HTTP 错误码，检查是否是 5xx 需要重试
                try {
                    int code = std::stoi(last_error_msg.substr(5, 3));
                    if (code < 500) {
                        throw;  // 4xx 客户端错误，不重试
                    }
                } catch (...) {
                    throw;
                }
            } else {
                // 网络异常，可以重试
            }
        } catch (...) {
            last_error_msg = "unknown exception";
        }

        if (attempt < m_max_retries) {
            int delay = std::min(m_base_delay_ms * (1 << attempt), 30000);
            std::this_thread::sleep_for(std::chrono::milliseconds(delay));
        }
    }

    throw std::runtime_error(
        "POST " + path + " failed after " + std::to_string(m_max_retries + 1) +
        " attempts: " + last_error_msg);
}

// ========== GET (带重试) ==========

nlohmann::json llm_http_client::get(const std::string& path)
{
    std::string last_error_msg;

    for (int attempt = 0; attempt <= m_max_retries; ++attempt) {
        try {
            auto resp = m_client->get(path);

            // 缓存响应头
            if (resp.has_header("x-request-id")) {
                m_last_response_header = resp.get_header("x-request-id");
            }

            if (!resp.is_server_error()) {
                return parse_and_check_response(resp, "GET " + path);
            }

            last_error_msg = "HTTP " + std::to_string(resp.status_code);
        } catch (const std::runtime_error& e) {
            last_error_msg = e.what();

            // 尝试从错误信息中提取 HTTP 状态码，判断是否需要重试
            bool should_retry = true;
            try {
                if (last_error_msg.size() > 5) {
                    // 格式: "HTTP 401: ..." 或 "HTTP 500"
                    int code = std::stoi(last_error_msg.substr(5, 3));
                    if (code < 500) {
                        should_retry = false; // 4xx 不重试，直接抛出
                    }
                }
            } catch (...) {
                // 无法解析状态码，默认可重试（网络异常等）
            }

            if (!should_retry) {
                throw; // 4xx 客户端错误，不重试
            }
        } catch (...) {
            last_error_msg = "unknown exception";
        }

        if (attempt < m_max_retries) {
            int delay = std::min(m_base_delay_ms * (1 << attempt), 30000);
            std::this_thread::sleep_for(std::chrono::milliseconds(delay));
        }
    }

    throw std::runtime_error(
        "GET " + path + " failed after " + std::to_string(m_max_retries + 1) +
        " attempts: " + last_error_msg);
}

// ========== POST Stream (SSE) ==========

void llm_http_client::post_stream(
    const std::string& path, const nlohmann::json& body,
    std::function<bool(const llm_stream_chunk&)> callback)
{
    // 为 SSE 流创建独立连接 (长连接 + 长超时)
    network::http::http_connection_config conn_config;
    conn_config.host = m_host;
    conn_config.port = static_cast<uint16_t>(m_port);
    conn_config.use_ssl = m_use_ssl;
    conn_config.connect_timeout_ms = 30000;
    conn_config.read_timeout_ms = 120000;   // SSE 流式传输需要长读超时
    conn_config.write_timeout_ms = 10000;
    conn_config.keep_alive = true;

    network::http::http_connection conn(conn_config);
    if (!conn.connect()) {
        throw std::runtime_error("llm_http_client: failed to connect for SSE stream to " + m_host);
    }

    // 使用 http_sse_stream 读取 SSE 事件
    network::http::http_sse_stream sse(conn);
    std::string body_str = body.dump();

    bool keep_going = true;
    llm_sse_parser sse_parser;

    sse_callbacks scb;
    scb.on_chunk = [&](const llm_stream_chunk& chunk) {
        keep_going = callback(chunk);
    };
    scb.on_done = [&](const std::string& reason) {
        llm_stream_chunk done_chunk;
        done_chunk.finish_reason = reason;
        done_chunk.done = true;
        keep_going = callback(done_chunk);
    };
    scb.on_error = [&](const std::string& err) {
        llm_stream_chunk err_chunk;
        err_chunk.error = err;
        err_chunk.done = true;
        keep_going = callback(err_chunk);
    };

    sse.post_stream(path, body_str,
        [&](const network::http::sse_event& event) -> bool {
            if (!keep_going) return false;

            // http_sse_stream 已解析 SSE 行，event.data 是纯 JSON data
            // 传给 llm_sse_parser 做 LLM 格式识别
            sse_parser.parse_line(event.data, scb);
            return keep_going;
        });
}

} // namespace llm
} // namespace AI
