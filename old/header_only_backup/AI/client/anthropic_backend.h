#pragma once

#include <string>
#include <vector>
#include <sstream>
#include <stdexcept>
#include <httplib.h>
#include <nlohmann/json.hpp>
#include "client_base.h"

namespace AI {
namespace llm {

using json = nlohmann::json;

// ========== Anthropic 配置 ==========

struct anthropic_config {
    std::string api_key;
    std::string base_url = "https://api.anthropic.com";
    std::string api_version = "2023-06-01";
    int timeout = 60;
};

// ========== Anthropic 后端实现 ==========

class anthropic_client : public llm_client {
public:
    explicit anthropic_client(const anthropic_config& config) : config_(config) {
        if (config_.api_key.empty()) {
            throw std::runtime_error("Anthropic api_key 不能为空");
        }
    }

    ~anthropic_client() override = default;

    // ----- Chat Completion -----

    llm_response chat(
        const std::vector<llm_message>& messages,
        const llm_options& options) override
    {
        json body = build_chat_body(messages, options);
        body["stream"] = false;

        json resp = post("/v1/messages", body);
        return parse_chat_response(resp);
    }

    void chat_stream(
        const std::vector<llm_message>& messages,
        std::function<bool(const llm_stream_chunk&)> callback,
        const llm_options& options) override
    {
        json body = build_chat_body(messages, options);
        body["stream"] = true;

        auto client = get_client();
        httplib::Headers headers = build_headers();

        std::string body_str = body.dump();
        auto res = client->Post("/v1/messages", headers, body_str, "application/json");

        if (!res) {
            throw std::runtime_error("无法连接 Anthropic: " + config_.base_url);
        }
        if (res->status != 200) {
            throw std::runtime_error("HTTP " + std::to_string(res->status) + ": " + res->body);
        }

        parse_sse_stream(res->body, callback);
    }

    // ----- Embedding（Anthropic 不支持） -----

    std::vector<std::vector<float>> embedding(
        const std::string& /*model*/,
        const std::vector<std::string>& /*input*/) override
    {
        throw std::runtime_error("Anthropic 不提供 Embedding API");
    }

    // ----- 工具方法 -----

    std::string name() const override { return "Anthropic"; }

    bool is_available() const override {
        try {
            auto client = get_client();
            httplib::Headers headers = build_headers();
            auto res = client->Get("/v1/models", headers);
            return res && res->status == 200;
        } catch (...) {
            return false;
        }
    }

private:
    anthropic_config config_;

    // ----- HTTP 辅助 -----

    std::unique_ptr<httplib::Client> get_client() const {
        auto url = parse_url(config_.base_url);
        auto client = std::make_unique<httplib::Client>(url.host.c_str(), url.port);
        client->set_connection_timeout(config_.timeout);
        client->set_read_timeout(config_.timeout);
        client->set_write_timeout(config_.timeout);
        return client;
    }

    httplib::Headers build_headers() const {
        httplib::Headers h;
        h.insert({"x-api-key", config_.api_key});
        h.insert({"anthropic-version", config_.api_version});
        h.insert({"Content-Type", "application/json"});
        return h;
    }

    json post(const std::string& endpoint, const json& body) {
        auto client = get_client();
        httplib::Headers headers = build_headers();

        std::string body_str = body.dump();
        auto res = client->Post(endpoint.c_str(), headers, body_str, "application/json");

        if (!res) {
            throw std::runtime_error("无法连接 Anthropic: " + config_.base_url);
        }
        if (res->status != 200) {
            throw std::runtime_error("HTTP " + std::to_string(res->status) + ": " + res->body);
        }

        try {
            return json::parse(res->body);
        } catch (const json::parse_error& e) {
            throw std::runtime_error("JSON 解析失败: " + std::string(e.what()));
        }
    }

    // ----- 请求构造 -----

    json build_chat_body(const std::vector<llm_message>& messages, const llm_options& options) const {
        json body;
        body["model"] = options.model;
        body["max_tokens"] = options.max_tokens;

        if (options.temperature >= 0.0f)
            body["temperature"] = options.temperature;
        if (options.top_p > 0.0f)
            body["top_p"] = options.top_p;
        if (options.top_k > 0)
            body["top_k"] = options.top_k;
        if (!options.stop.empty())
            body["stop_sequences"] = options.stop;

        // 从 messages 中提取 system 消息
        std::vector<std::string> system_texts;
        std::vector<llm_message> filtered_messages;

        for (const auto& msg : messages) {
            if (msg.role == llm_role::system) {
                system_texts.push_back(msg.content);
            } else {
                filtered_messages.push_back(msg);
            }
        }

        if (!system_texts.empty()) {
            if (system_texts.size() == 1) {
                body["system"] = system_texts[0];
            } else {
                json sys_arr = json::array();
                for (const auto& t : system_texts) {
                    sys_arr.push_back({{"type", "text"}, {"text", t}});
                }
                body["system"] = sys_arr;
            }
        }

        // 工具
        if (!options.tools.empty()) {
            json tools_json = json::array();
            for (const auto& tool : options.tools) {
                tools_json.push_back({
                    {"name", tool.function.name},
                    {"description", tool.function.description},
                    {"input_schema", tool.function.parameters}
                });
            }
            body["tools"] = tools_json;
        }

        // 消息
        body["messages"] = build_messages_json(filtered_messages);

        return body;
    }

    json build_messages_json(const std::vector<llm_message>& messages) const {
        json arr = json::array();
        for (const auto& msg : messages) {
            json m;
            m["role"] = to_string(msg.role);

            if (msg.role == llm_role::tool) {
                // tool 结果转为 Anthropic 的 tool_result content block
                json content = json::array();
                content.push_back({
                    {"type", "tool_result"},
                    {"tool_use_id", msg.tool_call_id},
                    {"content", msg.content}
                });
                m["content"] = content;
            } else if (msg.has_multimodal()) {
                m["content"] = build_content_blocks(msg.parts);
            } else {
                m["content"] = msg.content;
            }

            arr.push_back(m);
        }
        return arr;
    }

    json build_content_blocks(const std::vector<llm_content_part>& parts) const {
        json arr = json::array();
        for (const auto& part : parts) {
            json block;
            switch (part.type) {
            case llm_content_part::type_t::text:
                block["type"] = "text";
                block["text"] = part.text;
                break;
            case llm_content_part::type_t::image_url:
                block["type"] = "image";
                block["source"] = {
                    {"type", "url"},
                    {"url", part.image_url}
                };
                break;
            case llm_content_part::type_t::image_base64:
                block["type"] = "image";
                block["source"] = {
                    {"type", "base64"},
                    {"media_type", part.media_type},
                    {"data", part.image_base64}
                };
                break;
            case llm_content_part::type_t::tool_result:
                block["type"] = "tool_result";
                block["tool_use_id"] = part.tool_call_id;
                block["content"] = part.text;
                break;
            }
            arr.push_back(block);
        }
        return arr;
    }

    // ----- 响应解析 -----

    llm_response parse_chat_response(const json& resp) const {
        llm_response result;
        result.id = resp.value("id", "");
        result.model = resp.value("model", "");
        result.finish_reason = resp.value("stop_reason", "");

        // Anthropic 的 content 是 content block 数组
        if (resp.contains("content")) {
            for (const auto& block : resp["content"]) {
                std::string type = block.value("type", "");
                if (type == "text") {
                    result.content += block.value("text", "");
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

        if (resp.contains("usage")) {
            result.prompt_tokens = resp["usage"].value("input_tokens", 0);
            result.completion_tokens = resp["usage"].value("output_tokens", 0);
            result.total_tokens = result.prompt_tokens + result.completion_tokens;
        }

        return result;
    }

    // ----- SSE 流式解析 -----

    void parse_sse_stream(
        const std::string& body,
        std::function<bool(const llm_stream_chunk&)> callback) const
    {
        std::istringstream stream(body);
        std::string line;
        std::string current_event;

        llm_stream_chunk current_chunk;

        while (std::getline(stream, line)) {
            // Anthropic SSE 使用 event: 和 data: 两行一组
            if (line.substr(0, 7) == "event: ") {
                current_event = line.substr(7);
                continue;
            }

            if (line.substr(0, 6) == "data: ") {
                std::string data = line.substr(6);
                if (data.empty()) continue;

                try {
                    json j = json::parse(data);
                    process_sse_event(current_event, j, current_chunk, callback);
                } catch (const json::parse_error&) {
                    continue;
                }

                current_event.clear();
            }
        }
    }

    void process_sse_event(
        const std::string& event,
        const json& j,
        llm_stream_chunk& chunk,
        std::function<bool(const llm_stream_chunk&)> callback) const
    {
        if (event == "message_start") {
            chunk = llm_stream_chunk();
            if (j.contains("message")) {
                chunk.id = j["message"].value("id", "");
                chunk.model = j["message"].value("model", "");
            }
        } else if (event == "content_block_delta") {
            if (j.contains("delta")) {
                const auto& delta = j["delta"];
                std::string type = delta.value("type", "");

                if (type == "text_delta") {
                    chunk.delta_content = delta.value("text", "");
                    if (!callback(chunk)) return;
                    chunk.delta_content.clear();
                } else if (type == "input_json_delta") {
                    llm_tool_call call;
                    call.function.arguments = delta.value("partial_json", "");
                    chunk.delta_tool_calls.push_back(call);
                    if (!callback(chunk)) return;
                    chunk.delta_tool_calls.clear();
                }
            }
        } else if (event == "content_block_start") {
            if (j.contains("content_block")) {
                const auto& block = j["content_block"];
                if (block.value("type", "") == "tool_use") {
                    llm_tool_call call;
                    call.id = block.value("id", "");
                    call.function.name = block.value("name", "");
                    chunk.delta_tool_calls.push_back(call);
                }
            }
        } else if (event == "message_delta") {
            if (j.contains("delta")) {
                chunk.finish_reason = j["delta"].value("stop_reason", "");
            }
        } else if (event == "message_stop") {
            chunk.done = true;
            callback(chunk);
        }
    }

    // ----- URL 解析 -----

    struct parsed_url {
        std::string host;
        int port;
    };

    parsed_url parse_url(const std::string& url) const {
        std::string u = url;

        if (u.find("https://") == 0) {
            u = u.substr(8);
        } else if (u.find("http://") == 0) {
            u = u.substr(7);
        }

        if (!u.empty() && u.back() == '/') {
            u.pop_back();
        }

        int default_port = 443;
        size_t colon_pos = u.find(':');
        if (colon_pos != std::string::npos) {
            default_port = std::stoi(u.substr(colon_pos + 1));
            u = u.substr(0, colon_pos);
        }

        return {u, default_port};
    }
};

} // namespace llm
} // namespace AI
