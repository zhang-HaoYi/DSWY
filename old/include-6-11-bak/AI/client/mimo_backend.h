#pragma once

#include <string>
#include <vector>
#include <sstream>
#include <stdexcept>

// httplib条件编译 - 检测httplib是否真正可用
#undef CPPHTTPLIB_OPENSSL_SUPPORT  // 先清除可能的外部定义

#ifdef __has_include
#if __has_include(<httplib.h>)
#define MYLIB_HTTPLIB_AVAILABLE
#include <httplib.h>
#ifdef CPPHTTPLIB_OPENSSL_SUPPORT
#define MYLIB_HTTPLIB_SSL
#endif
#endif
#endif

#include <nlohmann/json.hpp>
#include "client_base.h"

namespace AI {
namespace llm {

using json = nlohmann::json;

// ========== MiMo 配置 ==========

struct mimo_config {
    std::string api_key;
    std::string base_url = "https://api.xiaomimimo.com";
    int timeout = 60;
    std::string default_model = "mimo-v2.5-pro";
};

// ========== MiMo 预置音色 ==========

namespace mimo_voices {

inline std::vector<std::string> v2_voices() {
    return {"mimo_default", "default_en", "default_zh"};
}

inline std::vector<std::string> v25_voices() {
    return {"mimo_default", "冰糖", "茉莉", "苏打", "白桦", "Mia", "Chloe", "Milo", "Dean"};
}

inline bool is_valid_v2_voice(const std::string& voice) {
    auto voices = v2_voices();
    return std::find(voices.begin(), voices.end(), voice) != voices.end();
}

inline bool is_valid_v25_voice(const std::string& voice) {
    auto voices = v25_voices();
    return std::find(voices.begin(), voices.end(), voice) != voices.end();
}

} // namespace mimo_voices

// ========== MiMo 模型分类 ==========

namespace mimo_models {

inline bool is_tts_model(const std::string& model) {
    return model == "mimo-v2.5-tts" ||
           model == "mimo-v2.5-tts-voicedesign" ||
           model == "mimo-v2.5-tts-voiceclone" ||
           model == "mimo-v2-tts";
}

inline bool is_thinking_model(const std::string& model) {
    return model == "mimo-v2.5-pro" ||
           model == "mimo-v2.5" ||
           model == "mimo-v2-pro" ||
           model == "mimo-v2-omni" ||
           model == "mimo-v2-flash";
}

inline bool supports_audio_input(const std::string& model) {
    return model == "mimo-v2-omni";
}

inline bool supports_vision(const std::string& model) {
    return model == "mimo-v2.5-pro" ||
           model == "mimo-v2.5" ||
           model == "mimo-v2-pro" ||
           model == "mimo-v2-omni";
}

inline int default_max_tokens(const std::string& model) {
    if (model == "mimo-v2-flash") return 65536;
    if (model == "mimo-v2.5-pro" || model == "mimo-v2-pro") return 131072;
    if (model == "mimo-v2.5" || model == "mimo-v2-omni") return 32768;
    if (is_tts_model(model)) return 8192;
    return 4096;
}

} // namespace mimo_models

// ========== MiMo 后端实现 ==========

#ifdef MYLIB_HTTPLIB_AVAILABLE
// httplib可用时的完整实现
class mimo_client : public llm_client {
public:
    explicit mimo_client(const mimo_config& config) : config_(config) {
        if (config_.api_key.empty()) {
            throw std::runtime_error("MiMo api_key 不能为空");
        }
    }

    ~mimo_client() override = default;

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

#ifdef MYLIB_HTTPLIB_SSL
        auto client = get_ssl_client();
#else
        auto client = get_client();
#endif
        httplib::Headers headers = build_headers();

        std::string body_str = body.dump();
        auto res = client->Post("/v1/chat/completions", headers, body_str, "application/json");

        if (!res) {
            throw std::runtime_error("无法连接 MiMo: " + config_.base_url);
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

    std::string name() const override { return "MiMo"; }

    bool is_available() const override {
        try {
#ifdef CPPHTTPLIB_OPENSSL_SUPPORT
            auto client = get_ssl_client();
#else
            auto client = get_client();
#endif
            httplib::Headers headers = build_headers();
            auto res = client->Get("/v1/models", headers);
            return res && res->status == 200;
        } catch (...) {
            return false;
        }
    }

    // ----- MiMo 特有方法：深度思考对话 -----

    llm_response chat_with_thinking(
        const std::vector<llm_message>& messages,
        const llm_options& options,
        mimo::thinking_type thinking = mimo::thinking_type::enabled)
    {
        json body = build_chat_body(messages, options);
        body["stream"] = false;
        body["thinking"] = {{"type", to_string(thinking)}};

        json resp = post("/v1/chat/completions", body);
        return parse_chat_response(resp);
    }

    void chat_stream_with_thinking(
        const std::vector<llm_message>& messages,
        std::function<bool(const llm_stream_chunk&)> callback,
        const llm_options& options,
        mimo::thinking_type thinking = mimo::thinking_type::enabled)
    {
        json body = build_chat_body(messages, options);
        body["stream"] = true;
        body["thinking"] = {{"type", to_string(thinking)}};

#ifdef MYLIB_HTTPLIB_SSL
        auto client = get_ssl_client();
#else
        auto client = get_client();
#endif
        httplib::Headers headers = build_headers();

        std::string body_str = body.dump();
        auto res = client->Post("/v1/chat/completions", headers, body_str, "application/json");

        if (!res) {
            throw std::runtime_error("无法连接 MiMo: " + config_.base_url);
        }
        if (res->status != 200) {
            throw std::runtime_error("HTTP " + std::to_string(res->status) + ": " + res->body);
        }

        parse_sse_stream(res->body, callback);
    }

    // ----- MiMo 特有方法：TTS 语音合成 -----

    mimo_response tts(
        const std::string& text,
        const std::string& model = "mimo-v2.5-tts",
        const mimo::audio_config& audio_cfg = {})
    {
        std::vector<llm_message> messages;
        messages.push_back(llm_message::assistant(text));

        return chat_tts(messages, model, audio_cfg);
    }

    mimo_response tts_stream(
        const std::string& text,
        std::function<bool(const llm_stream_chunk&)> callback,
        const std::string& model = "mimo-v2.5-tts",
        const mimo::audio_config& audio_cfg = {})
    {
        std::vector<llm_message> messages;
        messages.push_back(llm_message::assistant(text));

        return chat_tts_stream(messages, callback, model, audio_cfg);
    }

    mimo_response chat_tts(
        const std::vector<llm_message>& messages,
        const std::string& model = "mimo-v2.5-tts",
        const mimo::audio_config& audio_cfg = {})
    {
        json body;
        body["model"] = model;
        body["stream"] = false;

        body["audio"] = build_audio_config(audio_cfg, model);

        body["messages"] = build_messages_json(messages);

        json resp = post("/v1/chat/completions", body);
        return parse_mimo_response(resp);
    }

    mimo_response chat_tts_stream(
        const std::vector<llm_message>& messages,
        std::function<bool(const llm_stream_chunk&)> callback,
        const std::string& model = "mimo-v2.5-tts",
        const mimo::audio_config& audio_cfg = {})
    {
        json body;
        body["model"] = model;
        body["stream"] = true;

        body["audio"] = build_audio_config(audio_cfg, model);

        body["messages"] = build_messages_json(messages);

#ifdef MYLIB_HTTPLIB_SSL
        auto client = get_ssl_client();
#else
        auto client = get_client();
#endif
        httplib::Headers headers = build_headers();

        std::string body_str = body.dump();
        auto res = client->Post("/v1/chat/completions", headers, body_str, "application/json");

        if (!res) {
            throw std::runtime_error("无法连接 MiMo: " + config_.base_url);
        }
        if (res->status != 200) {
            throw std::runtime_error("HTTP " + std::to_string(res->status) + ": " + res->body);
        }

        mimo_response result;
        parse_sse_stream_with_mimo(res->body, callback, result);
        return result;
    }

    // ----- MiMo 特有方法：语音克隆 TTS -----

    mimo_response tts_voice_clone(
        const std::string& text,
        const std::string& audio_sample_base64,
        const std::string& model = "mimo-v2.5-tts-voiceclone")
    {
        mimo::audio_config audio_cfg;
        audio_cfg.voice = audio_sample_base64;
        audio_cfg.format = mimo::audio_format::wav;

        return tts(text, model, audio_cfg);
    }

    // ----- MiMo 特有方法：语音设计 TTS -----

    mimo_response tts_voice_design(
        const std::string& text,
        bool optimize_text = true,
        const std::string& model = "mimo-v2.5-tts-voicedesign")
    {
        mimo::audio_config audio_cfg;
        audio_cfg.optimize_text_preview = optimize_text;
        audio_cfg.format = mimo::audio_format::wav;

        std::vector<llm_message> messages;
        if (!optimize_text) {
            messages.push_back(llm_message::assistant(text));
        }

        json body;
        body["model"] = model;
        body["stream"] = false;
        body["audio"] = build_audio_config(audio_cfg, model);
        body["messages"] = build_messages_json(messages);

        json resp = post("/v1/chat/completions", body);
        return parse_mimo_response(resp);
    }

    // ----- MiMo 特有方法：完整功能对话 -----

    mimo_response chat_mimo(
        const std::vector<llm_message>& messages,
        const llm_options& options,
        const mimo_options& mimo_opts)
    {
        json body = build_chat_body_mimo(messages, options, mimo_opts);
        body["stream"] = false;

        json resp = post("/v1/chat/completions", body);
        return parse_mimo_response(resp);
    }

    mimo_response chat_mimo_stream(
        const std::vector<llm_message>& messages,
        std::function<bool(const llm_stream_chunk&)> callback,
        const llm_options& options,
        const mimo_options& mimo_opts)
    {
        json body = build_chat_body_mimo(messages, options, mimo_opts);
        body["stream"] = true;

#ifdef MYLIB_HTTPLIB_SSL
        auto client = get_ssl_client();
#else
        auto client = get_client();
#endif
        httplib::Headers headers = build_headers();

        std::string body_str = body.dump();
        auto res = client->Post("/v1/chat/completions", headers, body_str, "application/json");

        if (!res) {
            throw std::runtime_error("无法连接 MiMo: " + config_.base_url);
        }
        if (res->status != 200) {
            throw std::runtime_error("HTTP " + std::to_string(res->status) + ": " + res->body);
        }

        mimo_response result;
        parse_sse_stream_with_mimo(res->body, callback, result);
        return result;
    }

    // ----- MiMo 特有方法：多模态输入 -----

    llm_response chat_with_image(
        const std::vector<llm_message>& messages,
        const std::string& image_url,
        const llm_options& options)
    {
        std::vector<llm_message> msgs = messages;
        if (!msgs.empty() && msgs.back().role == llm_role::user) {
            llm_message& last = msgs.back();
            last.parts.push_back(llm_content_part::make_image_url(image_url));
        }

        return chat(msgs, options);
    }

    llm_response chat_with_image_base64(
        const std::vector<llm_message>& messages,
        const std::string& image_base64,
        const std::string& media_type,
        const llm_options& options)
    {
        std::vector<llm_message> msgs = messages;
        if (!msgs.empty() && msgs.back().role == llm_role::user) {
            llm_message& last = msgs.back();
            last.parts.push_back(llm_content_part::make_image_base64(image_base64, media_type));
        }

        return chat(msgs, options);
    }

private:
    mimo_config config_;

    // ----- HTTP 辅助 -----

#ifdef MYLIB_HTTPLIB_SSL
    std::unique_ptr<httplib::SSLClient> get_ssl_client() const {
        std::string host_port = config_.base_url;
        
        // 移除scheme前缀
        if (host_port.find("https://") == 0) {
            host_port = host_port.substr(8);
        } else if (host_port.find("http://") == 0) {
            host_port = host_port.substr(7);
        }
        
        // 移除末尾斜杠
        while (!host_port.empty() && host_port.back() == '/') {
            host_port.pop_back();
        }
        
        auto client = std::make_unique<httplib::SSLClient>(host_port);
        
        // 禁用证书验证（用于测试）
        client->enable_server_certificate_verification(false);
        client->enable_server_hostname_verification(false);
        
        client->set_connection_timeout(config_.timeout);
        client->set_read_timeout(config_.timeout);
        client->set_write_timeout(config_.timeout);
        
        return client;
    }
#endif

    std::unique_ptr<httplib::Client> get_client() const {
        std::string scheme_host_port = config_.base_url;
        
        // 确保有scheme前缀
        if (scheme_host_port.find("://") == std::string::npos) {
            scheme_host_port = "https://" + scheme_host_port;
        }
        
        // 移除末尾斜杠
        while (!scheme_host_port.empty() && scheme_host_port.back() == '/') {
            scheme_host_port.pop_back();
        }
        
        // 使用Client的Universal interface，自动处理https://
        auto client = std::make_unique<httplib::Client>(scheme_host_port);
        
        client->set_connection_timeout(config_.timeout);
        client->set_read_timeout(config_.timeout);
        client->set_write_timeout(config_.timeout);
        
        return client;
    }

    httplib::Headers build_headers() const {
        httplib::Headers h;
        h.insert({"api-key", config_.api_key});
        h.insert({"Content-Type", "application/json"});
        return h;
    }

    json post(const std::string& endpoint, const json& body) {
#ifdef MYLIB_HTTPLIB_SSL
        auto client = get_ssl_client();
#else
        auto client = get_client();
#endif
        httplib::Headers headers = build_headers();

        std::string body_str = body.dump();
        
        auto res = client->Post(endpoint.c_str(), headers, body_str, "application/json");

        if (!res) {
            std::string err_msg = "无法连接 MiMo: " + config_.base_url + endpoint;
            err_msg += " (httplib error: " + std::to_string(static_cast<int>(res.error())) + ")";
            throw std::runtime_error(err_msg);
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
        body["model"] = options.model.empty() ? config_.default_model : options.model;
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

        body["messages"] = build_messages_json(messages);

        return body;
    }

    json build_chat_body_mimo(
        const std::vector<llm_message>& messages,
        const llm_options& options,
        const mimo_options& mimo_opts) const
    {
        json body = build_chat_body(messages, options);

        std::string model = options.model.empty() ? config_.default_model : options.model;

        if (mimo_models::is_thinking_model(model)) {
            body["thinking"] = {{"type", to_string(mimo_opts.thinking)}};
        }

        if (mimo_opts.max_completion_tokens > 0) {
            body["max_completion_tokens"] = mimo_opts.max_completion_tokens;
        }

        if (!mimo_opts.audio.voice.empty() || mimo_models::is_tts_model(model)) {
            body["audio"] = build_audio_config(mimo_opts.audio, model);
        }

        return body;
    }

    json build_audio_config(const mimo::audio_config& audio_cfg, const std::string& model) const {
        json audio;
        audio["format"] = to_string(audio_cfg.format);

        if (model == "mimo-v2.5-tts-voicedesign") {
            audio["optimize_text_preview"] = audio_cfg.optimize_text_preview;
        } else if (model == "mimo-v2.5-tts-voiceclone") {
            if (!audio_cfg.voice.empty()) {
                audio["voice"] = audio_cfg.voice;
            }
        } else {
            if (!audio_cfg.voice.empty()) {
                audio["voice"] = audio_cfg.voice;
            } else {
                audio["voice"] = "mimo_default";
            }
        }

        return audio;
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

    mimo_response parse_mimo_response(const json& resp) const {
        mimo_response result;

        if (resp.contains("choices") && !resp["choices"].empty()) {
            const auto& choice = resp["choices"][0];
            const auto& message = choice["message"];

            result.reasoning_content = message.value("reasoning_content", "");
            result.final_text_preview = message.value("final_text_preview", "");
            result.error_message = message.value("error_message", "");

            if (message.contains("audio")) {
                const auto& audio = message["audio"];
                result.audio.id = audio.value("id", "");
                result.audio.data = audio.value("data", "");
                result.audio.transcript = audio.value("transcript", "");
                result.audio.expires_at = audio.value("expires_at", 0.0);
            }

            if (message.contains("annotations")) {
                for (const auto& ann : message["annotations"]) {
                    result.annotations.push_back(mimo::web_search_annotation::from_json(ann));
                }
            }
        }

        if (resp.contains("usage")) {
            const auto& usage = resp["usage"];
            result.usage_details.prompt_tokens = usage.value("prompt_tokens", 0);
            result.usage_details.completion_tokens = usage.value("completion_tokens", 0);
            result.usage_details.total_tokens = usage.value("total_tokens", 0);

            if (usage.contains("completion_tokens_details")) {
                const auto& details = usage["completion_tokens_details"];
                result.usage_details.reasoning_tokens = details.value("reasoning_tokens", 0);
            }

            if (usage.contains("prompt_tokens_details")) {
                const auto& details = usage["prompt_tokens_details"];
                result.usage_details.cached_tokens = details.value("cached_tokens", 0);
                result.usage_details.audio_tokens = details.value("audio_tokens", 0);
                result.usage_details.image_tokens = details.value("image_tokens", 0);
                result.usage_details.video_tokens = details.value("video_tokens", 0);
            }

            if (usage.contains("web_search_usage")) {
                const auto& ws = usage["web_search_usage"];
                result.usage_details.web_search_tool_usage = ws.value("tool_usage", 0);
                result.usage_details.web_search_page_usage = ws.value("page_usage", 0);
            }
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

    void parse_sse_stream_with_mimo(
        const std::string& body,
        std::function<bool(const llm_stream_chunk&)> callback,
        mimo_response& mimo_result) const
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

                if (j.contains("choices") && !j["choices"].empty()) {
                    const auto& choice = j["choices"][0];
                    if (choice.contains("delta")) {
                        const auto& delta = choice["delta"];

                        if (delta.contains("audio") && !delta["audio"].is_null()) {
                            const auto& audio = delta["audio"];
                            chunk.audio_id = audio.value("id", "");
                            chunk.audio_data = audio.value("data", "");
                        }

                        chunk.final_text_preview = delta.value("final_text_preview", "");
                        mimo_result.error_message = delta.value("error_message", "");

                        if (delta.contains("annotations")) {
                            for (const auto& ann : delta["annotations"]) {
                                mimo_result.annotations.push_back(mimo::web_search_annotation::from_json(ann));
                            }
                        }
                    }
                }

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
                chunk.delta_reasoning_content = delta.value("reasoning_content", "");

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
        std::string scheme;
        std::string host;
        int port;
    };

    parsed_url parse_url(const std::string& url) const {
        std::string u = url;
        std::string scheme = "https";

        if (u.find("https://") == 0) {
            scheme = "https";
            u = u.substr(8);
        } else if (u.find("http://") == 0) {
            scheme = "http";
            u = u.substr(7);
        }

        if (!u.empty() && u.back() == '/') {
            u.pop_back();
        }

        int default_port = (scheme == "https") ? 443 : 80;
        size_t colon_pos = u.find(':');
        if (colon_pos != std::string::npos) {
            default_port = std::stoi(u.substr(colon_pos + 1));
            u = u.substr(0, colon_pos);
        }

        return {scheme, u, default_port};
    }
};

} // namespace llm
} // namespace AI

#else
// httplib不可用时的占位实现
namespace AI {
namespace llm {

class mimo_client : public llm_client {
public:
    explicit mimo_client(const mimo_config& config) : config_(config) {
        throw std::runtime_error("MiMo客户端不可用：httplib未安装");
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
    
    std::string name() const override { return "MiMo (不可用)"; }
    bool is_available() const override { return false; }

private:
    mimo_config config_;
};

} // namespace llm
} // namespace AI
#endif
