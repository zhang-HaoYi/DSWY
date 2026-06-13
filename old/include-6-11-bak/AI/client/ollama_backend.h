#pragma once

#include <string>
#include <vector>
#include <map>
#include <sstream>
#include <stdexcept>
#include <httplib.h>
#include <nlohmann/json.hpp>
#include "client_base.h"

namespace AI {
namespace llm {

using json = nlohmann::json;

// ========== Ollama 配置 ==========

struct ollama_config {
    std::string host = "localhost";
    int port = 11434;
    int timeout = 30;
    std::map<std::string, std::string> headers;
};

// ========== Ollama 模型信息（后端特有） ==========

struct ollama_model_info {
    std::string name;
    std::string modified_at;
    uint64_t size = 0;
    std::string digest;
    json details;

    static ollama_model_info from_json(const json& j) {
        ollama_model_info info;
        info.name = j.value("name", "");
        info.modified_at = j.value("modified_at", "");
        info.size = j.value("size", 0);
        info.digest = j.value("digest", "");
        info.details = j.value("details", json{});
        return info;
    }
};

// ========== Ollama 后端实现 ==========

class ollama_client : public llm_client {
public:
    explicit ollama_client(const ollama_config& config) : config_(config) {
        base_url_ = "http://" + config_.host + ":" + std::to_string(config_.port);
    }

    ~ollama_client() override = default;

    // ----- Chat Completion -----

    llm_response chat(
        const std::vector<llm_message>& messages,
        const llm_options& options) override
    {
        json body = build_chat_body(messages, options);
        body["stream"] = false;

        json resp = post("/api/chat", body);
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

        // 真正流式：使用 httplib ContentReceiver 逐 chunk 处理
        auto buffer = std::make_shared<std::string>(); // 用于累积跨 chunk 的 NDJSON 行
        auto done = std::make_shared<bool>(false);

        auto res = client->Post("/api/chat", headers, body_str, "application/json",
            [this, callback, buffer, done](const char* data, size_t data_length) -> bool {
                if (*done) return false;
                buffer->append(data, data_length);

                // 处理 buffer 中完整的行
                size_t pos = 0;
                while (true) {
                    size_t newline_pos = buffer->find('\n', pos);
                    if (newline_pos == std::string::npos) break;

                    std::string line = buffer->substr(pos, newline_pos - pos);
                    pos = newline_pos + 1;

                    // 移除行尾可能残存的 \r
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    if (line.empty()) continue;

                    try {
                        json j = json::parse(line);
                        llm_stream_chunk chunk = parse_stream_chunk(j);
                        if (!callback(chunk)) {
                            *done = true;
                            return false;
                        }
                        if (chunk.done) {
                            *done = true;
                            return false;
                        }
                    } catch (const json::parse_error&) {
                        continue;
                    }
                }

                // 保留未完成的部分行
                buffer->erase(0, pos);
                return true;
            },
            nullptr // 不关心上传进度
        );

        if (!res) {
            throw std::runtime_error("Cannot connect to Ollama: " + base_url_);
        }
        if (res->status != 200) {
            throw std::runtime_error("HTTP " + std::to_string(res->status) + ": " + res->body);
        }

        // 处理 buffer 中剩余的数据（最后一行可能没有换行）
        if (!buffer->empty() && !*done) {
            try {
                json j = json::parse(*buffer);
                llm_stream_chunk chunk = parse_stream_chunk(j);
                callback(chunk);
            } catch (const json::parse_error&) {
                // 忽略不完整的最后一行
            }
        }

        // 确保发送结束信号
        if (!*done) {
            llm_stream_chunk done_chunk;
            done_chunk.done = true;
            callback(done_chunk);
        }
    }

    // ----- Embedding（Ollama 不在本后端实现） -----

    std::vector<std::vector<float>> embedding(
        const std::string& /*model*/,
        const std::vector<std::string>& /*input*/) override
    {
        throw std::runtime_error("Ollama backend does not support Embedding API");
    }

    // ----- 工具方法 -----

    std::string name() const override { return "Ollama"; }

    bool is_available() const override {
        try {
            auto* client = get_client_cached();
            httplib::Headers headers = build_headers();
            auto res = client->Get("/api/tags", headers);
            return res && res->status == 200;
        } catch (...) {
            return false;
        }
    }

    // ----- Ollama 特有方法 -----

    std::vector<ollama_model_info> list() {
        json response = get("/api/tags");

        std::vector<ollama_model_info> models;
        if (response.contains("models")) {
            for (const auto& model_json : response["models"]) {
                models.push_back(ollama_model_info::from_json(model_json));
            }
        }
        return models;
    }

    bool pull(const std::string& model_name,
              std::function<bool(const json&)> stream_callback = nullptr)
    {
        json body;
        body["name"] = model_name;
        body["stream"] = (stream_callback != nullptr);

        auto* client = get_client_cached();
        httplib::Headers headers = build_headers();

        std::string body_str = body.dump();
        auto res = client->Post("/api/pull", headers, body_str, "application/json");

        if (!res) {
            throw std::runtime_error("Cannot connect to Ollama: " + base_url_);
        }
        if (res->status != 200) {
            throw std::runtime_error("HTTP " + std::to_string(res->status) + ": " + res->body);
        }

        if (stream_callback) {
            std::istringstream stream(res->body);
            std::string line;
            while (std::getline(stream, line)) {
                if (line.empty()) continue;
                try {
                    json j = json::parse(line);
                    if (!stream_callback(j)) break;
                } catch (const json::parse_error&) {
                    continue;
                }
            }
        }

        return true;
    }

    llm_response generate(
        const std::string& model,
        const std::string& prompt,
        const llm_options& options = {})
    {
        json body;
        body["model"] = model;
        body["prompt"] = prompt;
        body["stream"] = false;

        json ollama_options = build_ollama_options(options);
        if (!ollama_options.empty()) {
            body["options"] = ollama_options;
        }

        json resp = post("/api/generate", body);
        return parse_generate_response(resp);
    }

    void generate_stream(
        const std::string& model,
        const std::string& prompt,
        std::function<bool(const llm_stream_chunk&)> callback,
        const llm_options& options = {})
    {
        json body;
        body["model"] = model;
        body["prompt"] = prompt;
        body["stream"] = true;

        json ollama_options = build_ollama_options(options);
        if (!ollama_options.empty()) {
            body["options"] = ollama_options;
        }

        auto* client = get_client_cached();
        httplib::Headers headers = build_headers();

        std::string body_str = body.dump();
        auto res = client->Post("/api/generate", headers, body_str, "application/json");

        if (!res) {
            throw std::runtime_error("Cannot connect to Ollama: " + base_url_);
        }
        if (res->status != 200) {
            throw std::runtime_error("HTTP " + std::to_string(res->status) + ": " + res->body);
        }

        parse_ndjson_stream(res->body, callback);
    }

private:
    ollama_config config_;
    std::string base_url_;
    mutable std::unique_ptr<httplib::Client> client_; // 连接池：复用 HTTP 连接

    // ----- HTTP 辅助（连接池版本） -----

    // 获取缓存的 HTTP 客户端
    httplib::Client* get_client_cached() const {
        if (!client_) {
            auto cli = std::make_unique<httplib::Client>(config_.host.c_str(), config_.port);
            cli->set_connection_timeout(config_.timeout);
            cli->set_read_timeout(config_.timeout);
            cli->set_write_timeout(config_.timeout);
            client_ = std::move(cli);
        }
        return client_.get();
    }

    httplib::Headers build_headers() const {
        httplib::Headers h;
        h.insert({"Content-Type", "application/json"});
        for (const auto& [key, value] : config_.headers) {
            h.insert({key, value});
        }
        return h;
    }

    json post(const std::string& endpoint, const json& body) {
        auto* client = get_client_cached();
        httplib::Headers headers = build_headers();

        std::string body_str = body.dump();
        auto res = client->Post(endpoint.c_str(), headers, body_str, "application/json");

        if (!res) {
            throw std::runtime_error("Cannot connect to Ollama: " + base_url_);
        }
        if (res->status != 200) {
            throw std::runtime_error("HTTP " + std::to_string(res->status) + ": " + res->body);
        }

        try {
            return json::parse(res->body);
        } catch (const json::parse_error& e) {
            throw std::runtime_error("JSON parse error: " + std::string(e.what()));
        }
    }

    json get(const std::string& endpoint) {
        auto* client = get_client_cached();
        httplib::Headers headers = build_headers();

        auto res = client->Get(endpoint.c_str(), headers);

        if (!res) {
            throw std::runtime_error("Cannot connect to Ollama: " + base_url_);
        }
        if (res->status != 200) {
            throw std::runtime_error("HTTP " + std::to_string(res->status) + ": " + res->body);
        }

        try {
            return json::parse(res->body);
        } catch (const json::parse_error& e) {
            throw std::runtime_error("JSON parse error: " + std::string(e.what()));
        }
    }

    // ----- 请求构造 -----

    json build_chat_body(const std::vector<llm_message>& messages, const llm_options& options) const {
        json body;
        body["model"] = options.model;

        json messages_json = json::array();
        for (const auto& msg : messages) {
            json m;
            m["role"] = to_string(msg.role);
            m["content"] = msg.content;
            messages_json.push_back(m);
        }
        body["messages"] = messages_json;

        json ollama_options = build_ollama_options(options);
        if (!ollama_options.empty()) {
            body["options"] = ollama_options;
        }

        return body;
    }

    json build_ollama_options(const llm_options& options) const {
        json opts;

        if (options.temperature >= 0.0f && options.temperature != 1.0f)
            opts["temperature"] = options.temperature;
        if (options.max_tokens != 4096)
            opts["num_predict"] = options.max_tokens;
        if (options.top_p > 0.0f && options.top_p != 1.0f)
            opts["top_p"] = options.top_p;
        if (options.top_k > 0)
            opts["top_k"] = options.top_k;
        if (options.frequency_penalty != 0.0f)
            opts["frequency_penalty"] = options.frequency_penalty;
        if (options.presence_penalty != 0.0f)
            opts["presence_penalty"] = options.presence_penalty;
        if (!options.stop.empty()) {
            opts["stop"] = options.stop;  // 修复：传递完整数组而非只取第一个
        }

        return opts;
    }

    // ----- 响应解析 -----

    llm_response parse_chat_response(const json& resp) const {
        llm_response result;
        result.model = resp.value("model", "");

        if (resp.contains("message")) {
            result.content = resp["message"].value("content", "");
        }

        if (resp.value("done", false)) {
            result.finish_reason = resp.value("done_reason", "stop");
        }

        return result;
    }

    llm_response parse_generate_response(const json& resp) const {
        llm_response result;
        result.model = resp.value("model", "");
        result.content = resp.value("response", "");

        if (resp.value("done", false)) {
            result.finish_reason = resp.value("done_reason", "stop");
        }

        return result;
    }

    // ----- NDJSON 流式解析 -----

    void parse_ndjson_stream(
        const std::string& body,
        std::function<bool(const llm_stream_chunk&)> callback) const
    {
        std::istringstream stream(body);
        std::string line;

        while (std::getline(stream, line)) {
            if (line.empty()) continue;

            try {
                json j = json::parse(line);
                llm_stream_chunk chunk = parse_stream_chunk(j);
                if (!callback(chunk)) return;
                if (chunk.done) return;
            } catch (const json::parse_error&) {
                continue;
            }
        }

        llm_stream_chunk done_chunk;
        done_chunk.done = true;
        callback(done_chunk);
    }

    llm_stream_chunk parse_stream_chunk(const json& j) const {
        llm_stream_chunk chunk;
        chunk.model = j.value("model", "");
        chunk.done = j.value("done", false);

        if (j.contains("message")) {
            chunk.delta_content = j["message"].value("content", "");
        } else if (j.contains("response")) {
            chunk.delta_content = j.value("response", "");
        }

        if (chunk.done) {
            chunk.finish_reason = j.value("done_reason", "");
        }

        return chunk;
    }
};

} // namespace llm
} // namespace AI
