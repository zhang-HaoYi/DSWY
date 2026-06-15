/**
 * ollama_backend.cpp — Ollama 后端实现
 *
 * Ollama API 端点: /api/chat, /api/generate, /api/tags, /api/pull
 * 使用 llm_http_client 统一 HTTPS
 * 注: Ollama 默认运行在 HTTP, 用户需要配置 HTTPS 或使用代理
 */

#include "AI/client/ollama_backend.h"
#include "AI/client/llm_sse_parser.h"
#include <stdexcept>

namespace AI {
namespace llm {

ollama_client::ollama_client(const ollama_config& config)
    : m_config(config)
{
    // 构建 base_url: https://host:port
    m_base_url = "https://" + config.host + ":" + std::to_string(config.port <= 0 ? 11434 : config.port);
    m_http = std::make_unique<llm_http_client>(m_base_url, config.timeout);
    m_http->set_retry(2, 500);
    m_model = config.default_model;
}

ollama_client::~ollama_client() = default;

uint64_t ollama_client::capabilities() const
{
    return CHAT | CHAT_STREAM | LIST_MODELS | PULL_MODEL;
}

// ========== Chat ==========

llm_response ollama_client::chat(
    const std::vector<llm_message>& messages,
    const llm_options& options)
{
    std::string cache_key;
    if (m_cache) {
        cache_key = make_cache_key("ollama:" + options.model, messages, options);
        auto cached = try_cache(cache_key);
        if (cached.has_value()) return cached.value();
    }

    json body = build_chat_body(messages, options);
    body["stream"] = false;

    json resp = m_http->post("/api/chat", body);

    llm_response result = parse_chat_response(resp);

    if (m_cache && !cache_key.empty()) {
        store_cache(cache_key, result);
    }

    return result;
}

// ========== Stream ==========

void ollama_client::chat_stream(
    const std::vector<llm_message>& messages,
    std::function<bool(const llm_stream_chunk&)> callback,
    const llm_options& options)
{
    json body = build_chat_body(messages, options);
    body["stream"] = true;

    m_http->post_stream("/api/chat", body, std::move(callback));
}

// ========== Embedding (不支持) ==========

std::vector<std::vector<float>> ollama_client::embedding(
    const std::string& model,
    const std::vector<std::string>& input)
{
    (void)model;
    (void)input;
    return {};
}

// ========== 扩展调用 ==========

nlohmann::json ollama_client::extended_call(
    std::string_view method,
    const nlohmann::json& params)
{
    if (method == "list_models") {
        json resp = m_http->get("/api/tags");
        return resp;
    }

    if (method == "pull_model") {
        std::string name = params.value("name", "");
        if (name.empty()) {
            return {{"error", "model name required"}};
        }
        json body;
        body["name"] = name;
        body["stream"] = false;
        json resp = m_http->post("/api/pull", body);
        return resp;
    }

    if (method == "list_running") {
        json resp = m_http->get("/api/ps");
        return resp;
    }

    return llm_client::extended_call(method, params);
}

// ========== 服务可用性 ==========

bool ollama_client::is_available() const
{
    try {
        json resp = m_http->get("/api/tags");
        return resp.contains("models");
    } catch (...) {
        return false;
    }
}

// ========== 请求构造 ==========

nlohmann::json ollama_client::build_chat_body(
    const std::vector<llm_message>& messages,
    const llm_options& options) const
{
    json body;
    std::string model = options.model.empty() ? m_model : options.model;
    body["model"] = model.empty() ? "llama3.2" : model;

    // 构建消息
    json msgs = json::array();
    for (const auto& msg : messages) {
        json m;
        m["role"] = to_string(msg.role);
        m["content"] = msg.content;
        msgs.push_back(m);
    }
    body["messages"] = msgs;

    if (options.temperature > 0) body["options"]["temperature"] = options.temperature;
    if (options.top_p > 0) body["options"]["top_p"] = options.top_p;
    if (options.max_tokens > 0) body["options"]["num_predict"] = options.max_tokens;
    if (!options.stop.empty()) body["options"]["stop"] = options.stop;
    if (options.top_k > 0) body["options"]["top_k"] = options.top_k;

    return body;
}

// ========== 响应解析 ==========

llm_response ollama_client::parse_chat_response(const json& resp) const
{
    llm_response result;
    result.model = resp.value("model", "");

    // Ollama /api/chat 响应格式: {"message":{"role":"assistant","content":"..."}}
    if (resp.contains("message")) {
        result.content = resp["message"].value("content", "");
    }

    result.finish_reason = resp.value("done", false) ? "stop" : "";

    if (resp.contains("eval_count")) {
        result.completion_tokens = resp["eval_count"].get<int>();
    }
    if (resp.contains("prompt_eval_count")) {
        result.prompt_tokens = resp["prompt_eval_count"].get<int>();
    }
    result.total_tokens = result.prompt_tokens + result.completion_tokens;

    return result;
}

} // namespace llm
} // namespace AI
