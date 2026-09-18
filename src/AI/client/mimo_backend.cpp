/**
 * mimo_backend.cpp — MiMo 后端实现
 *
 * MiMo 拥有最广泛的能力集, 包括 chat, stream, embedding, vision,
 * audio input, TTS, tools, thinking.
 * 使用 llm_http_client 统一 HTTPS 连接
 */

#include "AI/client/mimo_backend.h"
#include "AI/client/llm_sse_parser.h"
#include <stdexcept>

namespace AI {
namespace llm {

mimo_client::mimo_client(const mimo_config& config)
    : m_config(config)
{
    if (m_config.api_key.empty()) {
        throw std::runtime_error("MiMo: api_key 不能为空");
    }

    std::string base = config.base_url;
    if (!base.empty() && base.back() == '/') base.pop_back();
    m_http = std::make_unique<llm_http_client>(base, config.timeout);
    m_http->set_retry(3, 1000);
    if (!config.api_key.empty()) {
        m_http->set_default_header("Authorization", "Bearer " + config.api_key);
    }
    m_model = config.default_model;
}

mimo_client::~mimo_client() = default;

uint64_t mimo_client::capabilities() const
{
    return CHAT | CHAT_STREAM | EMBEDDING | VISION
         | AUDIO_INPUT | TTS | TOOLS | THINKING;
}

// ========== Chat ==========

llm_response mimo_client::chat(
    const std::vector<llm_message>& messages,
    const llm_options& options)
{
    std::string cache_key;
    if (m_cache) {
        cache_key = make_cache_key("mimo:" + options.model, messages, options);
        auto cached = try_cache(cache_key);
        if (cached.has_value()) return cached.value();
    }

    json body = build_chat_body(messages, options);
    body["stream"] = false;
    // 思考链
    if (options.reasoning_budget > 0) {
        body["reasoning"] = {{"budget", options.reasoning_budget}};
    }

    json resp = m_http->post("/v1/chat/completions", body);
    llm_response result = parse_chat_response(resp);

    if (m_cache && !cache_key.empty()) {
        store_cache(cache_key, result);
    }

    return result;
}

// ========== Stream ==========

void mimo_client::chat_stream(
    const std::vector<llm_message>& messages,
    std::function<bool(const llm_stream_chunk&)> callback,
    const llm_options& options)
{
    json body = build_chat_body(messages, options);
    body["stream"] = true;
    if (options.reasoning_budget > 0) {
        body["reasoning"] = {{"budget", options.reasoning_budget}};
    }

    m_http->post_stream("/v1/chat/completions", body, std::move(callback));
}

// ========== Embedding ==========

std::vector<std::vector<float>> mimo_client::embedding(
    const std::string& model,
    const std::vector<std::string>& input)
{
    json body;
    body["model"] = model.empty() ? m_config.default_model : model;
    body["input"] = input;

    json resp = m_http->post("/v1/embeddings", body);

    std::vector<std::vector<float>> result;
    if (resp.contains("data")) {
        for (const auto& item : resp["data"]) {
            int idx = item.value("index", static_cast<int>(result.size()));
            if (static_cast<int>(result.size()) <= idx) result.resize(idx + 1);
            result[idx] = item["embedding"].get<std::vector<float>>();
        }
    }
    return result;
}

// ========== 扩展调用 ==========

nlohmann::json mimo_client::extended_call(
    std::string_view method,
    const nlohmann::json& params)
{
    if (method == "tts") return handle_tts(params);
    if (method == "chat_thinking") return handle_chat_thinking(params);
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
        std::string model = params.value("model", m_config.default_model);
        std::vector<std::string> inputs = params["input"].get<std::vector<std::string>>();
        auto emb = embedding(model, inputs);
        return {{"embeddings", emb}};
    }
    return llm_client::extended_call(method, params);
}

// ========== 模型列表 ==========

std::vector<llm_model_info> mimo_client::list_models() {
    try {
        json resp = m_http->get("/v1/models");
        std::vector<llm_model_info> models;
        if (resp.contains("data") && resp["data"].is_array()) {
            for (const auto& item : resp["data"]) {
                models.push_back(llm_model_info::from_openai_json(item));
            }
        }
        return models;
    } catch (...) {
        return {};
    }
}

// ========== 服务可用性 ==========

bool mimo_client::is_available() const
{
    try {
        json resp = m_http->get("/v1/models");
        return resp.contains("data");
    } catch (...) {
        return false;
    }
}

// ========== 请求构造 ==========

nlohmann::json mimo_client::build_chat_body(
    const std::vector<llm_message>& messages,
    const llm_options& options) const
{
    json body;
    body["model"] = options.model.empty() ? m_config.default_model : options.model;
    body["temperature"] = options.temperature;
    body["max_tokens"] = options.max_tokens;
    body["top_p"] = options.top_p;

    if (options.frequency_penalty != 0.0f)
        body["frequency_penalty"] = options.frequency_penalty;
    if (options.presence_penalty != 0.0f)
        body["presence_penalty"] = options.presence_penalty;

    if (!options.stop.empty())
        body["stop"] = options.stop;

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

nlohmann::json mimo_client::build_messages_json(
    const std::vector<llm_message>& messages) const
{
    json arr = json::array();
    for (const auto& msg : messages) {
        json m;
        m["role"] = to_string(msg.role);

        if (msg.has_multimodal()) {
            json content_arr = json::array();
            for (const auto& part : msg.parts) {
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
                    p["image_url"] = {{"url", "data:" + part.media_type + ";base64," + part.image_base64}};
                    break;
                case llm_content_part::type_t::audio_input:
                    p["type"] = "audio";
                    p["audio"] = {{"data", part.audio_data}, {"format", part.audio_format}};
                    break;
                default:
                    p["type"] = "text";
                    p["text"] = part.text;
                    break;
                }
                content_arr.push_back(p);
            }
            m["content"] = content_arr;
        } else {
            m["content"] = msg.content;
        }
        arr.push_back(m);
    }
    return arr;
}

// ========== 响应解析 ==========

llm_response mimo_client::parse_chat_response(const json& resp) const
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

// ========== TTS ==========

nlohmann::json mimo_client::handle_tts(const nlohmann::json& params)
{
    json body;
    body["input"] = params.value("input", "");
    body["voice"] = params.value("voice", "xiaoyan");
    body["format"] = params.value("format", "wav");

    json resp = m_http->post("/v1/audio/speech", body);
    // 响应可能是二进制音频数据, 以 JSON 形式返回 base64
    if (resp.contains("audio_data")) {
        return {{"audio_data", resp["audio_data"]}};
    }
    // 如果响应是纯二进制, 直接返回原始数据
    return {{"audio_data", resp.dump()}};
}

// ========== 思考链 ==========

nlohmann::json mimo_client::handle_chat_thinking(const nlohmann::json& params)
{
    std::vector<llm_message> messages;
    if (params.contains("messages")) {
        for (const auto& mj : params["messages"]) {
            llm_message msg;
            msg.role = role_from_string(mj.value("role", "user"));
            msg.content = mj.value("content", "");
            messages.push_back(msg);
        }
    }

    llm_options opts;
    opts.reasoning_budget = params.value("budget", 4096);
    opts.include_reasoning = true;
    opts.max_tokens = params.value("max_tokens", 8192);

    auto resp = chat(messages, opts);
    return {{"content", resp.content}, {"reasoning", resp.reasoning_content}};
}

} // namespace llm
} // namespace AI
