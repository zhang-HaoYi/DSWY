/**
 * lmstudio_backend.cpp — LM Studio 原生后端实现
 *
 * 直接使用 LM Studio 原生 API:
 *   POST /v1/chat/completions — 聊天 (OpenAI 兼容)
 *   POST /v1/embeddings       — 嵌入 (OpenAI 兼容)
 *   GET  /v1/models           — 列出已下载模型
 *   POST /v1/load             — 加载模型
 *   POST /v1/unload           — 卸载模型
 *   GET  /v1/load             — 查询加载状态
 *   POST /v1/config           — 配置 (GPU layers)
 *
 * 不再继承 openai_client，直接继承 llm_client
 */

#include "AI/client/lmstudio_backend.h"

namespace AI {
namespace llm {

// ========== 构造 / 析构 ==========

lmstudio_client::lmstudio_client(const lmstudio_config& config)
    : m_config(config)
{
    m_model = config.default_model;
    // 标准化 base_url: 移除尾部 /v1（构造 http_client 时只保留根地址）
    std::string base = config.base_url;
    if (base.size() >= 3 && base.substr(base.size() - 3) == "/v1")
        base = base.substr(0, base.size() - 3);
    if (!base.empty() && base.back() == '/') base.pop_back();

    m_http = std::make_unique<llm_http_client>(base, config.timeout);
    m_http->set_retry(2, 500);
}

lmstudio_client::~lmstudio_client() = default;

// ========== 能力声明 ==========

uint64_t lmstudio_client::capabilities() const
{
    return CHAT | CHAT_STREAM | EMBEDDING | VISION | LIST_MODELS | MANAGE_MODEL;
}

// ========== Chat ==========

llm_response lmstudio_client::chat(
    const std::vector<llm_message>& messages,
    const llm_options& options)
{
    json body = build_chat_body(messages, options);
    body["stream"] = false;
    json resp = m_http->post("/v1/chat/completions", body);
    return parse_chat_response(resp);
}

void lmstudio_client::chat_stream(
    const std::vector<llm_message>& messages,
    std::function<bool(const llm_stream_chunk&)> callback,
    const llm_options& options)
{
    json body = build_chat_body(messages, options);
    body["stream"] = true;
    m_http->post_stream("/v1/chat/completions", body, std::move(callback));
}

// ========== Embedding ==========

std::vector<std::vector<float>> lmstudio_client::embedding(
    const std::string& model,
    const std::vector<std::string>& input)
{
    json body;
    body["model"] = model.empty() ? m_model : model;
    body["input"] = input.size() == 1 ? json(input[0]) : json(input);

    json resp = m_http->post("/v1/embeddings", body);

    std::vector<std::vector<float>> result;
    if (resp.contains("data")) {
        for (const auto& item : resp["data"]) {
            int idx = item.value("index", static_cast<int>(result.size()));
            if (static_cast<int>(result.size()) <= idx)
                result.resize(idx + 1);
            result[idx] = item["embedding"].get<std::vector<float>>();
        }
    }
    return result;
}

// ========== list_models ==========

std::vector<llm_model_info> lmstudio_client::list_models()
{
    json resp = m_http->get("/v1/models");
    std::vector<llm_model_info> models;
    if (resp.contains("data") && resp["data"].is_array()) {
        for (const auto& item : resp["data"]) {
            models.push_back(llm_model_info::from_lmstudio_json(item));
        }
    }
    return models;
}

// ========== 扩展调用 ==========

nlohmann::json lmstudio_client::extended_call(
    std::string_view method,
    const nlohmann::json& params)
{
    if (method == "list_models") {
        json result = json::array();
        for (const auto& m : list_models()) {
            json j;
            j["id"] = m.id;
            j["loaded"] = m.loaded;
            j["size_bytes"] = m.size_bytes;
            j["context_length"] = m.context_length;
            result.push_back(j);
        }
        return result;
    }
    if (method == "load_model")
        return load_model(params.value("model", ""), params.value("gpu_layers", 0));
    if (method == "unload_model")
        return unload_model();
    if (method == "get_load_status")
        return get_load_status();
    if (method == "set_gpu_layers")
        return set_gpu_layers(params.value("layers", 0));

    return llm_client::extended_call(method, params);
}

// ========== LM Studio 原生方法 ==========

nlohmann::json lmstudio_client::load_model(const std::string& model, int gpu_layers)
{
    json body;
    body["model"] = model;
    if (gpu_layers >= 0) body["gpu_layers"] = gpu_layers;
    else if (m_config.gpu_layers >= 0) body["gpu_layers"] = m_config.gpu_layers;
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

// ========== 服务可用性 ==========

bool lmstudio_client::is_available() const
{
    try {
        json resp = m_http->get("/v1/models");
        return resp.contains("data");
    } catch (...) {
        return false;
    }
}

// ========== 请求构造 ==========

nlohmann::json lmstudio_client::build_chat_body(
    const std::vector<llm_message>& messages,
    const llm_options& options) const
{
    json body;
    std::string model = options.model.empty() ? m_model : options.model;
    body["model"] = model;
    body["temperature"] = options.temperature;
    body["max_tokens"] = options.max_tokens;
    body["top_p"] = options.top_p;
    if (!options.stop.empty()) body["stop"] = options.stop;

    json msgs = json::array();
    for (const auto& msg : messages) {
        json m;
        m["role"] = to_string(msg.role);
        if (msg.has_multimodal()) {
            json parts = json::array();
            for (const auto& p : msg.parts) {
                json pj;
                switch (p.type) {
                case llm_content_part::type_t::text:
                    pj["type"] = "text"; pj["text"] = p.text; break;
                case llm_content_part::type_t::image_url:
                    pj["type"] = "image_url";
                    pj["image_url"] = {{"url", p.image_url}}; break;
                case llm_content_part::type_t::image_base64:
                    pj["type"] = "image_url";
                    pj["image_url"] = {{"url", "data:" + p.media_type + ";base64," + p.image_base64}}; break;
                default: pj["type"] = "text"; pj["text"] = p.text; break;
                }
                parts.push_back(pj);
            }
            m["content"] = parts;
        } else {
            m["content"] = msg.content;
        }
        msgs.push_back(m);
    }
    body["messages"] = msgs;

    if (!options.tools.empty()) {
        json tools_json = json::array();
        for (const auto& tool : options.tools) {
            tools_json.push_back({
                {"type", tool.type},
                {"function", {{"name", tool.function.name},
                              {"description", tool.function.description},
                              {"parameters", tool.function.parameters}}}
            });
        }
        body["tools"] = tools_json;
        body["tool_choice"] = options.tool_choice;
    }

    return body;
}

llm_response lmstudio_client::parse_chat_response(const json& resp) const
{
    llm_response result;
    result.id = resp.value("id", "");
    result.model = resp.value("model", "");
    if (resp.contains("choices") && !resp["choices"].empty()) {
        const auto& msg = resp["choices"][0]["message"];
        result.content = msg.value("content", "");
        result.finish_reason = resp["choices"][0].value("finish_reason", "");
        if (msg.contains("tool_calls")) {
            for (const auto& tc : msg["tool_calls"]) {
                llm_tool_call call;
                call.id = tc.value("id", "");
                call.type = tc.value("type", "function");
                if (tc.contains("function")) {
                    call.function.name = tc["function"].value("name", "");
                    call.function.arguments = tc["function"].value("arguments", "");
                }
                result.tool_calls.push_back(call);
            }
        }
    }
    if (resp.contains("usage")) {
        result.prompt_tokens = resp["usage"].value("prompt_tokens", 0);
        result.completion_tokens = resp["usage"].value("completion_tokens", 0);
        result.total_tokens = resp["usage"].value("total_tokens", 0);
    }
    return result;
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
