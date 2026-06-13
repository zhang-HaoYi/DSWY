#pragma once

#include <string>
#include <vector>
#include <sstream>
#include <stdexcept>

// httplib条件编译
#ifdef __has_include
#if __has_include(<httplib.h>)
#define MYLIB_HTTPLIB_AVAILABLE
#include <httplib.h>
#endif
#endif

#include <nlohmann/json.hpp>
#include "client_base.h"

namespace AI {
namespace llm {

using json = nlohmann::json;

// ========== OpenAI 配置 ==========

struct openai_config {
    std::string api_key;
    std::string base_url = "https://api.openai.com";
    std::string org_id;
    int timeout = 60;
};

// ========== OpenAI 后端实现 ==========

#ifdef MYLIB_HTTPLIB_AVAILABLE
// httplib可用时的完整实现
class openai_client : public llm_client {
public:
    explicit openai_client(const openai_config& config) : config_(config) {
        if (config_.api_key.empty()) {
            throw std::runtime_error("OpenAI api_key 不能为空");
        }
    }

    ~openai_client() override = default;

    // ----- Chat Completion -----

    llm_response chat(
        const std::vector<llm_message>& messages,
        const llm_options& options) override
    {
        json body = build_chat_body(messages, options);
        body["stream"] = false;

        json resp = post("/v1/chat/completions", body);
        return parse_chat_response(resp);
    }

    void chat_stream(
        const std::vector<llm_message>& messages,
        std::function<bool(const llm_stream_chunk&)> callback,
        const llm_options& options) override
    {
        json body = build_chat_body(messages, options);
        body["stream"] = true;

        auto* client = get_client_cached();
        httplib::Headers headers = build_headers();

        std::string body_str = body.dump();
        auto res = client->Post("/v1/chat/completions", headers, body_str, "application/json");

        if (!res) {
            throw std::runtime_error("无法连接 OpenAI: " + config_.base_url);
        }
        if (res->status != 200) {
            throw std::runtime_error("HTTP " + std::to_string(res->status) + ": " + res->body);
        }

        parse_sse_stream(res->body, callback);
    }

    // ----- Embedding -----

    std::vector<std::vector<float>> embedding(
        const std::string& model,
        const std::vector<std::string>& input) override
    {
        json body;
        body["model"] = model;
        if (input.size() == 1) {
            body["input"] = input[0];
        } else {
            body["input"] = input;
        }

        json resp = post("/v1/embeddings", body);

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
        return result;
    }

    // ----- 工具方法 -----

    std::string name() const override { return "OpenAI"; }

    bool is_available() const override {
        try {
            auto* client = get_client_cached();
            httplib::Headers headers = build_headers();
            auto res = client->Get("/v1/models", headers);
            return res && res->status == 200;
        } catch (...) {
            return false;
        }
    }

private:
    openai_config config_;
    mutable std::unique_ptr<httplib::Client> client_; // 连接池：复用 HTTP 连接

    // ----- HTTP 辅助（连接池版本） -----

    // 获取缓存的 HTTP 客户端（连接池复用）
    httplib::Client* get_client_cached() const {
        if (!client_) {
            auto url = parse_url(config_.base_url);
            auto cli = std::make_unique<httplib::Client>(url.host.c_str(), url.port);
            cli->set_connection_timeout(config_.timeout);
            cli->set_read_timeout(config_.timeout);
            cli->set_write_timeout(config_.timeout);
            // 注意：httplib::Client不支持禁用证书验证，仅SSLClient支持
            client_ = std::move(cli);
        }
        return client_.get();
    }

    httplib::Headers build_headers() const {
        httplib::Headers h;
        h.insert({"Authorization", "Bearer " + config_.api_key});
        h.insert({"Content-Type", "application/json"});
        if (!config_.org_id.empty()) {
            h.insert({"OpenAI-Organization", config_.org_id});
        }
        return h;
    }

    json post(const std::string& endpoint, const json& body) {
        auto* client = get_client_cached();
        httplib::Headers headers = build_headers();

        std::string body_str = body.dump();
        auto res = client->Post(endpoint.c_str(), headers, body_str, "application/json");

        if (!res) {
            throw std::runtime_error("无法连接 OpenAI: " + config_.base_url);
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
        body["temperature"] = options.temperature;
        body["max_tokens"] = options.max_tokens;
        body["top_p"] = options.top_p;

        if (options.frequency_penalty != 0.0f)
            body["frequency_penalty"] = options.frequency_penalty;
        if (options.presence_penalty != 0.0f)
            body["presence_penalty"] = options.presence_penalty;
        if (!options.response_format.empty())
            body["response_format"] = {{"type", options.response_format}};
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

    json build_messages_json(const std::vector<llm_message>& messages) const {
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

    json build_content_parts(const std::vector<llm_content_part>& parts) const {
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
            case llm_content_part::type_t::tool_result:
                p["type"] = "text";
                p["text"] = "[tool result: " + part.tool_call_id + "] " + part.text;
                break;
            }
            arr.push_back(p);
        }
        return arr;
    }

    // ----- 响应解析 -----

    llm_response parse_chat_response(const json& resp) const {
        llm_response result;
        result.id = resp.value("id", "");
        result.model = resp.value("model", "");

        if (resp.contains("choices") && !resp["choices"].empty()) {
            const auto& choice = resp["choices"][0];
            const auto& message = choice["message"];

            result.content = message.value("content", "");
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

    // ----- SSE 流式解析 -----

    void parse_sse_stream(
        const std::string& body,
        std::function<bool(const llm_stream_chunk&)> callback) const
    {
        std::istringstream stream(body);
        std::string line;

        while (std::getline(stream, line)) {
            if (line.empty()) continue;

            std::string data = parse_sse_data_line(line);
            if (data.empty()) continue;

            if (data == "[DONE]") {
                llm_stream_chunk done_chunk;
                done_chunk.done = true;
                callback(done_chunk);
                return;
            }

            try {
                json j = json::parse(data);
                llm_stream_chunk chunk = parse_stream_chunk(j);
                if (!callback(chunk)) return;
            } catch (const json::parse_error&) {
                continue;
            }
        }
    }

    llm_stream_chunk parse_stream_chunk(const json& j) const {
        llm_stream_chunk chunk;
        chunk.id = j.value("id", "");
        chunk.model = j.value("model", "");

        if (j.contains("choices") && !j["choices"].empty()) {
            const auto& choice = j["choices"][0];
            chunk.finish_reason = choice.value("finish_reason", "");

            if (choice.contains("delta")) {
                const auto& delta = choice["delta"];
                chunk.delta_content = delta.value("content", "");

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

    // ----- URL 解析 -----

    struct parsed_url {
        std::string host;
        int port;
    };

    parsed_url parse_url(const std::string& url) const {
        std::string u = url;

        // 去除协议前缀
        if (u.find("https://") == 0) {
            u = u.substr(8);
        } else if (u.find("http://") == 0) {
            u = u.substr(7);
        }

        // 去除尾部斜杠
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

#else
// httplib不可用时的占位实现
namespace AI {
namespace llm {

class openai_client : public llm_client {
public:
    explicit openai_client(const openai_config& config) : config_(config) {
        throw std::runtime_error("OpenAI客户端不可用：httplib未安装");
    }
    
    llm_response chat(
        const std::vector<llm_message>&,
        const llm_options&) override { return {}; }
    
    void chat_stream(
        const std::vector<llm_message>&,
        std::function<bool(const llm_stream_chunk&)>,
        const llm_options&) override {}
    
    std::vector<std::vector<float>> embedding(
        const std::string&,
        const std::vector<std::string>&) override { return {}; }
    
    std::string name() const override { return "OpenAI (不可用)"; }
    bool is_available() const override { return false; }

private:
    openai_config config_;
};

} // namespace llm
} // namespace AI
#endif
