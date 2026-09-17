/**
 * lmstudio_backend.cpp — LM Studio 后端实现
 *
 * LM Studio 暴露 OpenAI 兼容 API (https://localhost:1234/v1)
 * 继承 openai_client 复用所有 chat/stream/embedding 逻辑
 * 增加模型管理: list, load, unload, status
 */

#include "AI/client/lmstudio_backend.h"
#include <stdexcept>

namespace { // 匿名命名空间

// 将 lmstudio_config → openai_config
AI::llm::openai_config lm_config_to_openai(const AI::llm::lmstudio_config& lc) {
    AI::llm::openai_config oc;
    oc.base_url = lc.base_url;
    // 移除尾部 /v1 以免重复 (openai_client 构造时会再加)
    if (oc.base_url.size() >= 3 && oc.base_url.substr(oc.base_url.size() - 3) == "/v1") {
        oc.base_url = oc.base_url.substr(0, oc.base_url.size() - 3);
    }
    oc.timeout = lc.timeout;
    oc.default_model = lc.default_model;
    oc.api_key = "not-needed"; // LM Studio 本地不需要 API key
    return oc;
}

} // 匿名命名空间

namespace AI {
namespace llm {

// ========== 构造 / 析构 ==========

lmstudio_client::lmstudio_client(const lmstudio_config& config)
    : openai_client(lm_config_to_openai(config))
{
}

lmstudio_client::~lmstudio_client() = default;

// ========== 能力声明 ==========

uint64_t lmstudio_client::capabilities() const
{
    return CHAT | CHAT_STREAM | EMBEDDING | VISION | LIST_MODELS | MANAGE_MODEL;
}

// ========== 扩展调用 ==========

nlohmann::json lmstudio_client::extended_call(
    std::string_view method,
    const nlohmann::json& params)
{
    if (method == "list_models")       return list_models_json();
    if (method == "load_model")        return load_model(
        params.value("model", ""),
        params.value("gpu_layers", 0));
    if (method == "unload_model")      return unload_model();
    if (method == "get_load_status")   return get_load_status();
    if (method == "set_gpu_layers")    return set_gpu_layers(
        params.value("layers", 0));

    return openai_client::extended_call(method, params);
}

// ========== 模型管理 ==========

nlohmann::json lmstudio_client::list_models_json()
{
    // GET /v1/models — LM Studio 返回可用模型列表
    return m_http->get("/v1/models");
}

nlohmann::json lmstudio_client::load_model(const std::string& model, int gpu_layers)
{
    json body;
    body["model"] = model;
    if (gpu_layers > 0) body["gpu_layers"] = gpu_layers;
    return m_http->post("/v1/load", body);
}

nlohmann::json lmstudio_client::unload_model()
{
    return m_http->post("/v1/unload", json::object());
}

nlohmann::json lmstudio_client::get_load_status()
{
    return m_http->get("/v1/load");
}

nlohmann::json lmstudio_client::set_gpu_layers(int layers)
{
    json body;
    body["gpu_layers"] = layers;
    return m_http->post("/v1/config", body);
}

// ========== 工厂辅助 ==========

lmstudio_config lmstudio_client::make_default_config()
{
    lmstudio_config cfg;
    cfg.base_url = "https://localhost:1234/v1";
    cfg.timeout = 60;
    return cfg;
}

std::shared_ptr<lmstudio_client> lmstudio_client::create()
{
    return std::make_shared<lmstudio_client>(make_default_config());
}

} // namespace llm
} // namespace AI
