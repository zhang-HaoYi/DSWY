/**
 * openai_backend.cpp — OpenAI 兼容后端实现
 *
 * 基于 llm_http_client 统一 HTTPS 连接
 * 支持 chat, stream, embedding, vision, tools, reasoning 模式
 */

#include "AI/client/openai_backend.h"
#include "AI/client/llm_sse_parser.h"
#include <sstream>
#include <stdexcept>

namespace AI {
namespace llm {

// ========== 构造 / 析构 ==========

openai_client::openai_client(const openai_config& config)
    : m_config(config)
{
    m_model = config.default_model;
    if (m_config.api_key.empty()) {
        throw std::runtime_error("OpenAI: api_key 不能为空");
    }

    // 构造统一 HTTPS 客户端
    std::string base = config.base_url;
    // 去除尾部 /v1 或 /v1/ 避免重复
    if (base.size() >= 3 && base.substr(base.size() - 3) == "/v1") {
        base = base.substr(0, base.size() - 3);
    }
    if (!base.empty() && base.back() == '/') base.pop_back();

    m_http = std::make_unique<llm_http_client>(base, config.timeout);
    m_http->set_retry(3, 1000);
    // 设置认证头（Bearer token）
    if (!config.api_key.empty()) {
        m_http->set_default_header("Authorization", "Bearer " + config.api_key);
    }
}

openai_client::~openai_client() = default;

// ========== 能力声明 ==========

uint64_t openai_client::capabilities() const
{
    return CHAT | CHAT_STREAM | EMBEDDING | VISION | TOOLS | STRUCTURED_OUTPUT;
}

// ========== Chat ==========

llm_response openai_client::chat(
    const std::vector<llm_message>& messages,
    const llm_options& options)
{
    // 缓存检查
    std::string cache_key;
    if (m_cache) {
        cache_key = make_cache_key("openai:" + options.model, messages, options);
        auto cached = try_cache(cache_key);
        if (cached.has_value()) return cached.value();
    }

    // 构建请求
    json body = build_chat_body(messages, options);
    body["stream"] = false;

    // 发送请求
    json resp = m_http->post("/v1/chat/completions", body);

    // 解析响应
    llm_response result = parse_chat_response(resp);

    // 存入缓存
    if (m_cache && !cache_key.empty()) {
        store_cache(cache_key, result);
    }

    return result;
}

// ========== Stream ==========

void openai_client::chat_stream(
    const std::vector<llm_message>& messages,
    std::function<bool(const llm_stream_chunk&)> callback,
    const llm_options& options)
{
    // 构建请求
    json body = build_chat_body(messages, options);
    body["stream"] = true;

    // 流式响应通过 llm_http_client 的 post_stream 处理
    // SSE 解析在 llm_http_client 内部完成
    m_http->post_stream("/v1/chat/completions", body, std::move(callback));
}

// ========== Embedding ==========

std::vector<std::vector<float>> openai_client::embedding(
    const std::string& model,
    const std::vector<std::string>& input)
{
    // 缓存检查
    std::string cache_key;
    if (m_cache) {
        cache_key = llm_cache::make_key("openai:" + model, input);
        llm_response cached;
        if (m_cache->get(cache_key, cached)) {
            // 从缓存的 llm_response 解析 embedding (存为 JSON)
            try {
                auto j = nlohmann::json::parse(cached.content);
                return j.get<std::vector<std::vector<float>>>();
            } catch (...) {}
        }
    }

    json body;
    body["model"] = model;
    if (input.size() == 1) {
        body["input"] = input[0];
    } else {
        body["input"] = input;
    }

    json resp = m_http->post("/v1/embeddings", body);

    std::vector<std::vector<float>> result;
    if (resp.contains("data")) {
        for (const auto& item : resp["data"]) {
            int idx = item.value("index", static_cast<int>(result.size()));
            if (static_cast<int>(result.size()) <= idx) {
                result.resize(idx + 1);
            }
            result[idx] = item["embedding"].get<std::vector<float>>();
        }
    }

    // 存入缓存
    if (m_cache && !cache_key.empty()) {
        llm_response cached;
        cached.content = nlohmann::json(result).dump();
        cached.model = model;
        // embedding 使用更长的 TTL
        m_cache->put(cache_key, cached, std::chrono::hours(24));
    }

    return result;
}

// ========== 扩展调用 ==========

nlohmann::json openai_client::extended_call(
    std::string_view method,
    const nlohmann::json& params)
{
    if (method == "list_models") {
        json result = json::array();
        for (const auto& m : list_models()) {
            json j;
            j["id"] = m.id;
            j["owned_by"] = m.owned_by;
            result.push_back(j);
        }
        return result;
    }
    if (method == "embedding") {
        std::string model = params.value("model", m_model);
        std::vector<std::string> inputs;
        if (params.contains("input") && params["input"].is_array()) {
            inputs = params["input"].get<std::vector<std::string>>();
        }
        auto emb = embedding(model, inputs);
        json j;
        j["embeddings"] = emb;
        return j;
    }

    return llm_client::extended_call(method, params);
}

// ========== 模型列表 ==========

std::vector<llm_model_info> openai_client::list_models() {
    json resp = m_http->get("/v1/models");
    std::vector<llm_model_info> models;
    if (resp.contains("data") && resp["data"].is_array()) {
        for (const auto& item : resp["data"]) {
            models.push_back(llm_model_info::from_openai_json(item));
        }
    }
    return models;
}

// ========== 服务可用性 ==========

bool openai_client::is_available() const
{
    try {
        json resp = m_http->get("/v1/models");
        return resp.contains("data");
    } catch (...) {
        return false;
    }
}

// ========== 请求构造 ==========

nlohmann::json openai_client::build_chat_body(
    const std::vector<llm_message>& messages,
    const llm_options& options) const
{
    json body;
    std::string model = options.model.empty() ? m_model : options.model;
    body["model"] = model.empty() ? "gpt-4" : model;
    body["temperature"] = options.temperature;
    body["max_tokens"] = options.max_tokens;
    body["top_p"] = options.top_p;

    if (options.frequency_penalty != 0.0f)
        body["frequency_penalty"] = options.frequency_penalty;
    if (options.presence_penalty != 0.0f)
        body["presence_penalty"] = options.presence_penalty;

    // response_format
    if (!options.response_format.empty()) {
        if (options.response_format == "json_object") {
            body["response_format"] = {{"type", "json_object"}};
        } else if (options.response_format == "json_schema") {
            body["response_format"] = {{"type", "json_object"}};
        }
    }

    if (!options.stop.empty())
        body["stop"] = options.stop;

    // 思考链 (reasoning) — OpenAI o1/o3 系列
    if (options.reasoning_budget > 0) {
        body["reasoning_effort"] = "high";
        body["max_completion_tokens"] = options.max_tokens;
    }

    // 工具
    if (!options.tools.empty()) {
        json tools_json = json::array();
        for (const auto& tool : options.tools) {
            tools_json.push_back({
                {"type", tool.type},
                {"function", {
                    {"name", tool.function.name},
                    {"description", tool.function.description},
                    {"parameters", tool.function.parameters}
                }}
            });
        }
        body["tools"] = tools_json;
        body["tool_choice"] = options.tool_choice;
    }

    // 消息
    body["messages"] = build_messages_json(messages);

    return body;
}

nlohmann::json openai_client::build_messages_json(
    const std::vector<llm_message>& messages) const
{
    json arr = json::array();
    for (const auto& msg : messages) {
        json m;
        m["role"] = to_string(msg.role);

        if (msg.role == llm_role::tool) {
            m["content"] = msg.content;
            m["tool_call_id"] = msg.tool_call_id;
        } else if (msg.has_multimodal()) {
            m["content"] = build_content_parts(msg.parts);
        } else {
            m["content"] = msg.content;
        }

        arr.push_back(m);
    }
    return arr;
}

nlohmann::json openai_client::build_content_parts(
    const std::vector<llm_content_part>& parts) const
{
    json arr = json::array();
    for (const auto& part : parts) {
        json p;
        switch (part.type) {
        case llm_content_part::type_t::text:
            p["type"] = "text";
            p["text"] = part.text;
            break;
        case llm_content_part::type_t::image_url:
            p["type"] = "image_url";
            p["image_url"] = {{"url", part.image_url}};
            break;
        case llm_content_part::type_t::image_base64:
            p["type"] = "image_url";
            p["image_url"] = {
                {"url", "data:" + part.media_type + ";base64," + part.image_base64}
            };
            break;
        case llm_content_part::type_t::audio_input:
            // OpenAI 支持音频输入 (whisper/gpt-4o-audio-preview)
            p["type"] = "input_audio";
            p["input_audio"] = {
                {"data", part.audio_data},
                {"format", part.audio_format}
            };
            break;
        case llm_content_part::type_t::tool_result:
            p["type"] = "text";
            p["text"] = "[tool result: " + part.tool_call_id + "] " + part.text;
            break;
        }
        arr.push_back(p);
    }
    return arr;
}

// ========== 响应解析 ==========

llm_response openai_client::parse_chat_response(const json& resp) const
{
    llm_response result;
    result.id = resp.value("id", "");
    result.model = resp.value("model", "");

    if (resp.contains("choices") && !resp["choices"].empty()) {
        const auto& choice = resp["choices"][0];
        const auto& message = choice["message"];

        result.content = message.value("content", "");
        result.reasoning_content = message.value("reasoning_content", "");
        result.finish_reason = choice.value("finish_reason", "");

        if (message.contains("tool_calls")) {
            for (const auto& tc : message["tool_calls"]) {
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

// ========== 流式 Chunk 解析 ==========

llm_stream_chunk openai_client::parse_stream_chunk(const json& j)
{
    llm_stream_chunk chunk;
    chunk.id = j.value("id", "");
    chunk.model = j.value("model", "");

    if (j.contains("choices") && !j["choices"].empty()) {
        const auto& choice = j["choices"][0];
        chunk.finish_reason = choice.value("finish_reason", "");

        if (choice.contains("delta")) {
            const auto& delta = choice["delta"];
            chunk.delta_content = delta.value("content", "");
            chunk.delta_reasoning_content = delta.value("reasoning_content", "");
            chunk.delta_role = delta.value("role", "");

            if (delta.contains("tool_calls")) {
                for (const auto& tc : delta["tool_calls"]) {
                    llm_tool_call call;
                    call.id = tc.value("id", "");
                    call.type = tc.value("type", "function");
                    if (tc.contains("function")) {
                        call.function.name = tc["function"].value("name", "");
                        call.function.arguments = tc["function"].value("arguments", "");
                    }
                    chunk.delta_tool_calls.push_back(call);
                }
            }
        }
    }

    return chunk;
}

} // namespace llm
} // namespace AI
