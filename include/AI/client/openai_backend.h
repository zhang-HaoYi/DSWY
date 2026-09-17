#pragma once

/**
 * openai_backend.h — OpenAI 兼容后端 (含真正需要HTTPS的 API)
 *
 * 使用 llm_http_client 统一处理 HTTPS 连接
 * 支持: chat, stream, embedding, vision, tools
 * 可用于所有 OpenAI 兼容 API (含 LM Studio, Ollama OpenAI 模式等)
 */

#include <string>
#include <vector>
#include <memory>
#include <nlohmann/json.hpp>
#include "client_base.h"
#include "llm_http_client.h"

namespace AI {
namespace llm {

// ========== OpenAI 配置 ==========

struct openai_config {
    std::string api_key;
    std::string base_url = "https://api.openai.com";
    std::string org_id;
    std::string default_model;
    int timeout = 60;
};

// ========== OpenAI 后端 ==========

class openai_client : public llm_client {
public:
    explicit openai_client(const openai_config& config);
    ~openai_client() override;

    // —— 能力声明 ——
    uint64_t capabilities() const override;

    // —— 核心接口 ——
    llm_response chat(const std::vector<llm_message>& messages,
                      const llm_options& options) override;

    using llm_client::chat_stream;
    void chat_stream(const std::vector<llm_message>& messages,
                     std::function<bool(const llm_stream_chunk&)> callback,
                     const llm_options& options) override;

    // 嵌入向量
    std::vector<std::vector<float>> embedding(const std::string& model,
                                              const std::vector<std::string>& input) override;

    // —— 统一扩展调用 ——
    nlohmann::json extended_call(std::string_view method,
                                  const nlohmann::json& params) override;

    // —— 模型列表 ——
    std::vector<llm_model_info> list_models() override;

    // —— 元信息 ——
    std::string name() const override { return "OpenAI"; }
    bool is_available() const override;

protected:
    // 子类可覆盖请求构建
    virtual nlohmann::json build_chat_body(const std::vector<llm_message>& messages,
                                            const llm_options& options) const;
    virtual nlohmann::json build_messages_json(const std::vector<llm_message>& messages) const;
    virtual nlohmann::json build_content_parts(const std::vector<llm_content_part>& parts) const;

    // 子类可覆盖响应解析
    virtual llm_response parse_chat_response(const nlohmann::json& resp) const;

    // 构建流式 chunk (内部使用 llm_sse_parser)
    static llm_stream_chunk parse_stream_chunk(const nlohmann::json& j);

    openai_config m_config;
    std::unique_ptr<llm_http_client> m_http;
};

} // namespace llm
} // namespace AI
