#pragma once

#include <string>
#include <memory>
#include <functional>
#include <nlohmann/json.hpp>
#include "runtime/memory/memory_token.hpp"

// 前向声明: 项目 network 库
namespace network::api { class http_client; }
namespace network::http { class http_connection; }

namespace AI {
namespace llm {

struct llm_stream_chunk;

// ========== 统一 HTTP 客户端 ==========
// 底层使用项目 network 库 (network::api::http_client)
// 提供: post (JSON) / get (JSON) / post_stream (SSE)

class llm_http_client {
public:
    explicit llm_http_client(const std::string& base_url, int timeout_sec = 60,
                             runtime::memory::MemoryToken* parent_token = nullptr);
    ~llm_http_client();

    llm_http_client(const llm_http_client&) = delete;
    llm_http_client& operator=(const llm_http_client&) = delete;
    llm_http_client(llm_http_client&&) noexcept;
    llm_http_client& operator=(llm_http_client&&) noexcept;

    // —— 核心请求方法 ——

    // POST JSON → 解析 JSON 响应
    nlohmann::json post(const std::string& path, const nlohmann::json& body);

    // POST JSON → 流式 SSE 回调 (callback 返回 true 继续, false 中断)
    void post_stream(const std::string& path, const nlohmann::json& body,
                     std::function<bool(const llm_stream_chunk&)> callback);

    // GET → 解析 JSON 响应
    nlohmann::json get(const std::string& path);

    // —— 配置 ——

    void set_retry(int max_retries, int base_delay_ms = 1000);
    void set_ca_cert_path(const std::string& path);
    void set_verify_peer(bool verify);

    // —— 自定义请求头（如 Authorization: Bearer xxx）——
    void set_default_header(const std::string& key, const std::string& value);

    // —— 响应头访问 ——
    std::string get_response_header(const std::string& name) const;

private:
    std::unique_ptr<network::api::http_client> m_client;
    std::string m_base_url;      // e.g. "https://api.openai.com"
    std::string m_host;          // 提取的主机名
    int m_port;                  // 提取的端口
    bool m_use_ssl;              // URL scheme 决定
    int m_timeout_sec;           // 超时秒数 (供 SSE 连接复用)
    int m_max_retries = 3;
    int m_base_delay_ms = 1000;
    std::string m_last_response_header;
    runtime::memory::MemoryToken m_mem_token;  // HTTP buffer memory budget tracking
};

} // namespace llm
} // namespace AI
