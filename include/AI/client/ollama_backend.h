#pragma once

/**
 * ollama_backend.h — Ollama 后端
 *
 * 使用 llm_http_client 统一 HTTPS 连接
 * 注: Ollama 默认用 HTTP, 需配置 HTTPS 或将 HTTPS 代理到 Ollama
 * 支持: chat, stream, list_models, pull_model (模型管理)
 * 不支持: embedding, vision, tools, tts, thinking
 */

#include <string>
#include <memory>
#include <nlohmann/json.hpp>
#include "client_base.h"
#include "llm_http_client.h"

namespace AI {
namespace llm {

// ========== Ollama 配置 ==========

struct ollama_config {
    std::string host = "localhost";
    int port = 11434;
    std::string default_model;
    int timeout = 60;
};

// ========== Ollama 后端 ==========

class ollama_client : public llm_client {
public:
    explicit ollama_client(const ollama_config& config);
    ~ollama_client() override;

    uint64_t capabilities() const override;

    llm_response chat(const std::vector<llm_message>& messages,
                      const llm_options& options) override;

    void chat_stream(const std::vector<llm_message>& messages,
                     std::function<bool(const llm_stream_chunk&)> callback,
                     const llm_options& options) override;

    // 嵌入向量 (Ollama 不支持, 返回空)
    std::vector<std::vector<float>> embedding(const std::string& model,
                                              const std::vector<std::string>& input) override;

    // 扩展: 模型管理
    nlohmann::json extended_call(std::string_view method,
                                  const nlohmann::json& params) override;

    std::string name() const override { return "Ollama"; }
    bool is_available() const override;

private:
    ollama_config m_config;
    std::string m_base_url;
    std::unique_ptr<llm_http_client> m_http;

    // Ollama 使用 /api/ 端点
    nlohmann::json build_chat_body(const std::vector<llm_message>& messages,
                                    const llm_options& options) const;
    llm_response parse_chat_response(const nlohmann::json& resp) const;
};

} // namespace llm
} // namespace AI
