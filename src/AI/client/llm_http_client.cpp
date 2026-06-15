/**
 * llm_http_client.cpp — 统一 HTTPS 客户端实现
 *
 * 职责:
 *  - 所有 LLM 后端通过此类发送 HTTPS 请求
 *  - 强制 HTTPS (httplib::SSLClient)，拒绝 HTTP
 *  - 统一连接池管理、超时控制、指数退避重试
 *  - 统一 JSON 响应解析与错误处理
 */

#include "AI/client/llm_http_client.h"
#include "AI/client/llm_sse_parser.h"
#include "AI/client/types.h"
#include <httplib.h>
#include <stdexcept>
#include <thread>
#include <chrono>
#include <sstream>

namespace AI {
namespace llm {

// ========== 构造 / 析构 ==========

llm_http_client::llm_http_client(const std::string& base_url, int timeout_sec)
    : m_port(443)
    , m_path_prefix("/")
{
    // 解析 URL: https://host:port/path
    // httplib::SSLClient 构造时只需要 host 和 port，path 作为请求参数

    // 检查协议前缀
    if (base_url.find("https://") != 0) {
        throw std::runtime_error(
            "llm_http_client: HTTPS required. URL must start with 'https://'. "
            "Got: " + base_url);
    }

    // 去掉 https://
    std::string rest = base_url.substr(8);

    // 分离 host:port 和 path
    auto slash_pos = rest.find('/');
    std::string host_port;
    if (slash_pos != std::string::npos) {
        host_port = rest.substr(0, slash_pos);
        m_path_prefix = rest.substr(slash_pos);
        // 确保 path 以 / 结尾
        if (m_path_prefix.empty()) m_path_prefix = "/";
    } else {
        host_port = rest;
    }

    // 分离 host 和 port
    auto colon_pos = host_port.find(':');
    if (colon_pos != std::string::npos) {
        m_host = host_port.substr(0, colon_pos);
        m_port = std::stoi(host_port.substr(colon_pos + 1));
    } else {
        m_host = host_port;
        m_port = 443; // HTTPS 默认端口
    }

    // 构造 SSLClient
    m_client = std::make_unique<httplib::SSLClient>(m_host, m_port);
    m_client->set_connection_timeout(timeout_sec);
    m_client->set_read_timeout(timeout_sec);
    m_client->set_write_timeout(timeout_sec);
    m_client->set_default_headers({
        {"Content-Type", "application/json"},
        {"Accept", "application/json"}
    });
}

llm_http_client::~llm_http_client() = default;

// 移动构造/赋值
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
    if (m_client) {
        m_client->set_ca_cert_path(path);
    }
}

void llm_http_client::set_verify_peer(bool verify)
{
    if (m_client) {
        m_client->enable_server_certificate_verification(verify);
    }
}

// ========== 内部工具 ==========

httplib::SSLClient& llm_http_client::get_client()
{
    if (!m_client) {
        m_client = std::make_unique<httplib::SSLClient>(m_host, m_port);
    }
    return *m_client;
}

std::string llm_http_client::get_response_header(const std::string& name) const
{
    (void)name;
    return {};
}

// ========== 响应解析 ==========

nlohmann::json llm_http_client::parse_response(const httplib::Result& res)
{
    if (!res) {
        auto err = httplib::to_string(res.error());
        throw std::runtime_error("HTTP request failed: " + err);
    }

    int status = res->status;
    std::string body = res->body;

    // 解析 JSON
    nlohmann::json j;
    try {
        j = nlohmann::json::parse(body);
    } catch (const nlohmann::json::parse_error& e) {
        throw std::runtime_error(
            "Failed to parse JSON response (status " + std::to_string(status) + "): " +
            e.what() + "\nBody: " + body.substr(0, 500));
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

nlohmann::json llm_http_client::retry_post(const std::string& path, const nlohmann::json& body)
{
    std::string full_path = m_path_prefix + path;
    std::string body_str = body.dump();

    httplib::Headers headers = {
        {"Content-Type", "application/json"}
    };

    int last_error = 0;
    std::string last_error_msg;

    for (int attempt = 0; attempt <= m_max_retries; ++attempt) {
        auto& client = get_client();
        auto res = client.Post(full_path, headers, body_str, "application/json");

        if (res) {
            // 成功
            return parse_response(res);
        }

        // 网络错误，准备重试
        last_error = static_cast<int>(res.error());
        last_error_msg = httplib::to_string(res.error());

        if (attempt < m_max_retries) {
            // 指数退避: base_delay * 2^attempt, 最大 30s
            int delay = std::min(m_base_delay_ms * (1 << attempt), 30000);
            std::this_thread::sleep_for(std::chrono::milliseconds(delay));
        }
    }

    throw std::runtime_error(
        "POST " + full_path + " failed after " + std::to_string(m_max_retries + 1) +
        " attempts: " + last_error_msg);
}

// ========== POST (流式) ==========

void llm_http_client::post_stream(
    const std::string& path, const nlohmann::json& body,
    std::function<bool(const llm_stream_chunk&)> callback)
{
    std::string full_path = m_path_prefix + path;
    std::string body_str = body.dump();

    httplib::Headers headers = {
        {"Content-Type", "application/json"},
        {"Accept", "text/event-stream"}
    };

    // httplib 的流式 POST 通过设置 Content-Length 和 StreamCallback
    auto& client = get_client();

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

    client.Post(full_path, headers, body_str, "application/json",
        [&](const char* data, size_t data_len) {
            // 数据回调: 接收流式响应分块
            if (!keep_going) return false;

            std::string chunk(data, data_len);
            sse_parser.parse_buffer(chunk, scb);
            return keep_going;
        },
        [&](uint64_t current, uint64_t total) -> bool {
            // 进度回调: 继续传输
            (void)current;
            (void)total;
            return keep_going;
        });
}

// ========== GET (带重试) ==========

nlohmann::json llm_http_client::retry_get(const std::string& path)
{
    std::string full_path = m_path_prefix + path;

    int last_error = 0;
    std::string last_error_msg;

    for (int attempt = 0; attempt <= m_max_retries; ++attempt) {
        auto& client = get_client();
        auto res = client.Get(full_path);

        if (res) {
            return parse_response(res);
        }

        last_error = static_cast<int>(res.error());
        last_error_msg = httplib::to_string(res.error());

        if (attempt < m_max_retries) {
            int delay = std::min(m_base_delay_ms * (1 << attempt), 30000);
            std::this_thread::sleep_for(std::chrono::milliseconds(delay));
        }
    }

    throw std::runtime_error(
        "GET " + full_path + " failed after " + std::to_string(m_max_retries + 1) +
        " attempts: " + last_error_msg);
}

// ========== 公开 API 转发 ==========

nlohmann::json llm_http_client::post(const std::string& path, const nlohmann::json& body)
{
    return retry_post(path, body);
}

nlohmann::json llm_http_client::get(const std::string& path)
{
    return retry_get(path);
}

} // namespace llm
} // namespace AI
