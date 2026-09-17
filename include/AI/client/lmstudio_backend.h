#pragma once

/**
 * lmstudio_backend.h — LM Studio 后端
 *
 * LM Studio 本地部署，暴露 OpenAI 兼容 API at https://localhost:1234/v1
 * 继承 openai_client，覆盖 base_url 和特有的模型管理功能
 * 支持: chat, stream, embedding, list_models, load/unload model
 */

#include "openai_backend.h"

namespace AI {
namespace llm {

// ========== LM Studio 配置 ==========

struct lmstudio_config {
    std::string base_url = "https://localhost:1234/v1";
    std::string default_model;
    int timeout = 60;
};

// ========== LM Studio 后端 ==========

class lmstudio_client : public openai_client {
public:
    explicit lmstudio_client(const lmstudio_config& config);
    ~lmstudio_client() override;

    uint64_t capabilities() const override;
    nlohmann::json extended_call(std::string_view method,
                                  const nlohmann::json& params) override;
    std::string name() const override { return "LM Studio"; }

    // 从默认配置创建
    static lmstudio_config make_default_config();
    static std::shared_ptr<lmstudio_client> create();

private:
    // LM Studio 特有端点:
    // GET  /v1/models          — 列出可用模型
    // POST /v1/load            — 加载模型 {model: "...", gpu_layers: N}
    // POST /v1/unload          — 卸载模型
    // GET  /v1/load            — 查询加载状态
    // POST /v1/chat/completions — 聊天 (继承自 openai_client)

    nlohmann::json list_models_json();
    nlohmann::json load_model(const std::string& model, int gpu_layers = 0);
    nlohmann::json unload_model();
    nlohmann::json get_load_status();
    nlohmann::json set_gpu_layers(int layers);
};

} // namespace llm
} // namespace AI
