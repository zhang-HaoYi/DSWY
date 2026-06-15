#pragma once

#include <string>
#include <memory>
#include <functional>
#include <nlohmann/json.hpp>

// 强制 HTTPS: 编译时检查 OpenSSL 支持
#ifndef CPPHTTPLIB_OPENSSL_SUPPORT
#error "llm_http_client requires HTTPS (CPPHTTPLIB_OPENSSL_SUPPORT). Install OpenSSL and rebuild httplib."
#endif

namespace httplib {
class SSLClient;
struct Result;
}

namespace AI {
namespace llm {

struct llm_stream_chunk;

// ========== 统一 HTTPS 客户端 ==========
// 所有后端通过此类发送请求，确保:
// - 始终使用 SSLClient (禁止 HTTP)
// - 统一连接池管理
// - 指数退避重试
// - 统一超时/SSL 配置

class llm_http_client {
public:
    explicit llm_http_client(const std::string& base_url, int timeout_sec = 60);
    ~llm_http_client();

    // 禁止拷贝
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

    // —— 响应头访问 ——
    std::string get_response_header(const std::string& name) const;

private:
    std::unique_ptr<httplib::SSLClient> m_client;
    std::string m_host;
    int m_port;
    std::string m_path_prefix;
    int m_max_retries = 3;
    int m_base_delay_ms = 1000;

    // 构造 SSLClient (支持连接池 + 复用)
    void init_client();
    httplib::SSLClient& get_client();

    // 重试执行
    nlohmann::json retry_post(const std::string& path, const nlohmann::json& body);
    nlohmann::json retry_get(const std::string& path);

    // 解析响应
    nlohmann::json parse_response(const httplib::Result& res);
};

} // namespace llm
} // namespace AI
