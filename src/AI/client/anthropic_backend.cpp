/**
 * anthropic_backend.cpp — Anthropic 后端实现
 *
 * 使用 llm_http_client + llm_sse_parser
 * 处理 Anthropic 特有的事件类型: content_block_delta, message_delta 等
 */

#include "AI/client/anthropic_backend.h"
#include "AI/client/llm_sse_parser.h"
#include <stdexcept>

namespace AI {
namespace llm {

anthropic_client::anthropic_client(const anthropic_config& config)
    : m_config(config)
{
    if (m_config.api_key.empty()) {
        throw std::runtime_error("Anthropic: api_key 不能为空");
    }

    std::string base = config.base_url;
    if (!base.empty() && base.back() == '/') base.pop_back();
    m_http = std::make_unique<llm_http_client>(base, config.timeout);
    m_http->set_retry(3, 1000);
    // Anthropic 使用 x-api-key 头认证
    if (!config.api_key.empty()) {
        m_http->set_default_header("x-api-key", config.api_key);
    }
}

anthropic_client::~anthropic_client() = default;

uint64_t anthropic_client::capabilities() const
{
    return CHAT | CHAT_STREAM | VISION | TOOLS | THINKING | STRUCTURED_OUTPUT;
}

// ========== Chat ==========

llm_response anthropic_client::chat(
    const std::vector<llm_message>& messages,
    const llm_options& options)
{
    std::string cache_key;
    if (m_cache) {
        cache_key = make_cache_key("anthropic:" + options.model, messages, options);
        auto cached = try_cache(cache_key);
        if (cached.has_value()) return cached.value();
    }

    json body = build_chat_body(messages, options);
    // Anthropic 的 stream 在 header 中设置
    json resp = m_http->post("/v1/messages", body);

    llm_response result = parse_chat_response(resp);

    if (m_cache && !cache_key.empty()) {
        store_cache(cache_key, result);
    }

    return result;
}

// ========== Stream ==========

void anthropic_client::chat_stream(
    const std::vector<llm_message>& messages,
    std::function<bool(const llm_stream_chunk&)> callback,
    const llm_options& options)
{
    json body = build_chat_body(messages, options);

    // Anthropic 流式请求: 设置 stream header
    // 使用 post_stream 但需要自定义 header
    // 由于 llm_http_client 默认 headers 包含 stream, 我们在 body 中标记
    body["stream"] = true;

    m_http->post_stream("/v1/messages", body, std::move(callback));
}

// ========== Embedding (不支持) ==========

std::vector<std::vector<float>> anthropic_client::embedding(
    const std::string& model,
    const std::vector<std::string>& input)
{
    (void)model;
    (void)input;
    // Anthropic 不支持 embedding, 返回空
    return {};
}

// ========== 扩展调用 ==========

nlohmann::json anthropic_client::extended_call(
    std::string_view method,
    const nlohmann::json& params)
{
    if (method == "chat_thinking") {
        // Anthropic 的 extended thinking 模式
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
        auto resp = chat(messages, opts);
        return {{"content", resp.content}, {"reasoning", resp.reasoning_content}};
    }

    return llm_client::extended_call(method, params);
}

// ========== 模型列表 ==========

std::vector<llm_model_info> anthropic_client::list_models() {
    // Anthropic 无官方 models API
    return {};
}

// ========== 服务可用性 ==========

bool anthropic_client::is_available() const
{
    try {
        json body;
        body["model"] = m_config.default_model.empty() ? "claude-3-haiku-20240307" : m_config.default_model;
        body["max_tokens"] = 1;
        body["messages"] = {{{"role", "user"}, {"content", "ping"}}};
        auto resp = m_http->post("/v1/messages", body);
        return resp.contains("id");
    } catch (...) {
        return false;
    }
}

// ========== 请求构造 ==========

nlohmann::json anthropic_client::build_chat_body(
    const std::vector<llm_message>& messages,
    const llm_options& options) const
{
    json body;
    body["model"] = options.model.empty() ? (m_config.default_model.empty() ? "claude-3-haiku-20240307" : m_config.default_model) : options.model;
    body["max_tokens"] = options.max_tokens;

    if (options.reasoning_budget > 0) {
        // Anthropic extended thinking
        body["thinking"] = {
            {"type", "enabled"},
            {"budget_tokens", options.reasoning_budget}
        };
    }

    if (!options.stop.empty())
        body["stop_sequences"] = options.stop;

    if (options.temperature > 0) body["temperature"] = options.temperature;
    if (options.top_p > 0) body["top_p"] = options.top_p;

    // Anthropic metadata header 在 llm_http_client 的默认 headers 中设置
    // 工具
    if (!options.tools.empty()) {
        json tools_json = json::array();
        for (const auto& tool : options.tools) {
            json t;
            t["name"] = tool.function.name;
            t["description"] = tool.function.description;
            t["input_schema"] = tool.function.parameters;
            tools_json.push_back(t);
        }
        body["tools"] = tools_json;
    }

    // 构建消息
    body["messages"] = build_messages_json(messages);

    // 系统消息 (Anthropic 有单独的 system 参数)
    std::string system_str;
    for (const auto& msg : messages) {
        if (msg.role == llm_role::system) {
            system_str += msg.content + "\n";
        }
    }
    if (!system_str.empty()) {
        body["system"] = system_str;
    }

    return body;
}

nlohmann::json anthropic_client::build_messages_json(
    const std::vector<llm_message>& messages) const
{
    json arr = json::array();
    for (const auto& msg : messages) {
        if (msg.role == llm_role::system) continue; // system 已单独处理

        json m;
        if (msg.role == llm_role::assistant) m["role"] = "assistant";
        else m["role"] = "user";

        if (msg.has_multimodal()) {
            m["content"] = build_content_parts(msg.parts);
        } else {
            m["content"] = msg.content;
        }
        arr.push_back(m);
    }
    return arr;
}

nlohmann::json anthropic_client::build_content_parts(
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
            p["type"] = "image";
            p["source"] = {
                {"type", "url"},
                {"url", part.image_url}
            };
            break;
        case llm_content_part::type_t::image_base64:
            p["type"] = "image";
            p["source"] = {
                {"type", "base64"},
                {"media_type", part.media_type},
                {"data", part.image_base64}
            };
            break;
        default:
            p["type"] = "text";
            p["text"] = part.text;
            break;
        }
        arr.push_back(p);
    }
    return arr;
}

// ========== 响应解析 ==========

llm_response anthropic_client::parse_chat_response(const json& resp) const
{
    llm_response result;
    result.id = resp.value("id", "");
    result.model = resp.value("model", "");

    // Anthropic 响应格式: {"content":[{"type":"text","text":"..."}],"usage":{...}}
    if (resp.contains("content") && resp["content"].is_array()) {
        for (const auto& block : resp["content"]) {
            std::string type = block.value("type", "");
            if (type == "text") {
                result.content += block.value("text", "");
            } else if (type == "thinking") {
                result.reasoning_content += block.value("thinking", "");
            } else if (type == "tool_use") {
                llm_tool_call call;
                call.id = block.value("id", "");
                call.type = "function";
                call.function.name = block.value("name", "");
                if (block.contains("input")) {
                    call.function.arguments = block["input"].dump();
                }
                result.tool_calls.push_back(call);
            }
        }
    }

    if (resp.contains("stop_reason")) {
        result.finish_reason = resp["stop_reason"].get<std::string>();
    }

    if (resp.contains("usage")) {
        result.prompt_tokens = resp["usage"].value("input_tokens", 0);
        result.completion_tokens = resp["usage"].value("output_tokens", 0);
        result.total_tokens = result.prompt_tokens + result.completion_tokens;
    }

    return result;
}

} // namespace llm
} // namespace AI
