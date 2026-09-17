#pragma once

/**
 * anthropic_backend.h — Anthropic API 后端
 *
 * 使用 llm_http_client 统一 HTTPS 连接
 * 支持: chat, stream, vision, tools, thinking (extended reasoning)
 * 不支持: embedding, tts
 */

#include <string>
#include <memory>
#include <nlohmann/json.hpp>
#include "client_base.h"
#include "llm_http_client.h"

namespace AI {
namespace llm {

// ========== Anthropic 配置 ==========

struct anthropic_config {
    std::string api_key;
    std::string base_url = "https://api.anthropic.com";
    std::string api_version = "2023-06-01";
    std::string default_model;
    int timeout = 60;
};

// ========== Anthropic 后端 ==========

class anthropic_client : public llm_client {
public:
    explicit anthropic_client(const anthropic_config& config);
    ~anthropic_client() override;

    uint64_t capabilities() const override;

    llm_response chat(const std::vector<llm_message>& messages,
                      const llm_options& options) override;

    void chat_stream(const std::vector<llm_message>& messages,
                     std::function<bool(const llm_stream_chunk&)> callback,
                     const llm_options& options) override;

    // 嵌入向量 (不支持)
    std::vector<std::vector<float>> embedding(const std::string& model,
                                              const std::vector<std::string>& input) override;

    nlohmann::json extended_call(std::string_view method,
                                  const nlohmann::json& params) override;

    // —— 模型列表 (Anthropic 无官方 models API) ——
    std::vector<llm_model_info> list_models() override;

    std::string name() const override { return "Anthropic"; }
    bool is_available() const override;

private:
    anthropic_config m_config;
    std::unique_ptr<llm_http_client> m_http;

    // 构建 Anthropic 格式的请求
    nlohmann::json build_chat_body(const std::vector<llm_message>& messages,
                                    const llm_options& options) const;
    nlohmann::json build_messages_json(const std::vector<llm_message>& messages) const;
    nlohmann::json build_content_parts(const std::vector<llm_content_part>& parts) const;

    // 解析 Anthropic 格式的响应
    llm_response parse_chat_response(const nlohmann::json& resp) const;
};

} // namespace llm
} // namespace AI
