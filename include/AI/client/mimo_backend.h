#pragma once

/**
 * mimo_backend.h — MiMo API 后端
 *
 * 使用 llm_http_client 统一 HTTPS 连接
 * 拥有最广泛的能力: chat, stream, embedding, vision, audio_input, tts, tools, thinking
 */

#include <string>
#include <memory>
#include <nlohmann/json.hpp>
#include "client_base.h"
#include "llm_http_client.h"

namespace AI {
namespace llm {

// ========== MiMo 配置 ==========

struct mimo_config {
    std::string api_key;
    std::string base_url = "https://api.xiaomimimo.com";
    std::string default_model = "mimo-v2.5-pro";
    int timeout = 60;
};

// ========== MiMo 后端 ==========

class mimo_client : public llm_client {
public:
    explicit mimo_client(const mimo_config& config);
    ~mimo_client() override;

    uint64_t capabilities() const override;

    llm_response chat(const std::vector<llm_message>& messages,
                      const llm_options& options) override;

    void chat_stream(const std::vector<llm_message>& messages,
                     std::function<bool(const llm_stream_chunk&)> callback,
                     const llm_options& options) override;

    std::vector<std::vector<float>> embedding(const std::string& model,
                                              const std::vector<std::string>& input) override;

    nlohmann::json extended_call(std::string_view method,
                                  const nlohmann::json& params) override;

    // —— 模型列表 ——
    std::vector<llm_model_info> list_models() override;

    std::string name() const override { return "MiMo"; }
    bool is_available() const override;

private:
    mimo_config m_config;
    std::unique_ptr<llm_http_client> m_http;

    // 请求构造
    nlohmann::json build_chat_body(const std::vector<llm_message>& messages,
                                    const llm_options& options) const;
    nlohmann::json build_messages_json(const std::vector<llm_message>& messages) const;
    llm_response parse_chat_response(const nlohmann::json& resp) const;

    // TTS
    nlohmann::json handle_tts(const nlohmann::json& params);

    // 思考链模式
    nlohmann::json handle_chat_thinking(const nlohmann::json& params);
};

} // namespace llm
} // namespace AI
