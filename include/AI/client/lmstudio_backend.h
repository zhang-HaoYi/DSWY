#pragma once

/**
 * lmstudio_backend.h — LM Studio 原生后端
 *
 * 直接使用 LM Studio 原生 API:
 *   GET  /v1/models        — 列出已下载模型
 *   POST /v1/load          — 加载模型
 *   POST /v1/unload        — 卸载模型
 *   GET  /v1/load          — 查询加载状态
 *   POST /v1/config        — 配置 (GPU layers)
 *   POST /v1/chat/completions — 聊天 (OpenAI 兼容)
 *   POST /v1/embeddings    — 嵌入 (OpenAI 兼容)
 *
 * 不再继承 openai_client，直接继承 llm_client
 */

#include <string>
#include <memory>
#include <nlohmann/json.hpp>
#include "client_base.h"
#include "llm_http_client.h"

namespace AI {
namespace llm {

struct lmstudio_config {
    std::string base_url = "https://localhost:1234/v1";
    std::string default_model;
    int timeout = 60;
    int gpu_layers = -1;       // -1 = 自动
};

class lmstudio_client : public llm_client {
public:
    explicit lmstudio_client(const lmstudio_config& config);
    ~lmstudio_client() override;

    uint64_t capabilities() const override;

    llm_response chat(const std::vector<llm_message>& messages,
                      const llm_options& options) override;

    void chat_stream(const std::vector<llm_message>& messages,
                     std::function<bool(const llm_stream_chunk&)> callback,
                     const llm_options& options) override;

    std::vector<std::vector<float>> embedding(const std::string& model,
                                              const std::vector<std::string>& input) override;

    std::vector<llm_model_info> list_models() override;

    nlohmann::json extended_call(std::string_view method,
                                  const nlohmann::json& params) override;

    std::string name() const override { return "LM Studio"; }
    bool is_available() const override;

    static lmstudio_config make_default_config();
    static std::shared_ptr<lmstudio_client> create();

private:
    lmstudio_config m_config;
    std::string m_model;                          // 默认模型
    std::unique_ptr<llm_http_client> m_http;

    // LM Studio 原生方法
    nlohmann::json load_model(const std::string& model, int gpu_layers = 0);
    nlohmann::json unload_model();
    nlohmann::json get_load_status();
    nlohmann::json set_gpu_layers(int layers);

    // 请求构造
    nlohmann::json build_chat_body(const std::vector<llm_message>& messages,
                                    const llm_options& options) const;
    llm_response parse_chat_response(const nlohmann::json& resp) const;
};

} // namespace llm
} // namespace AI
