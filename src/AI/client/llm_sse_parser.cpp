/**
 * llm_sse_parser.cpp — 统一 SSE 解析器实现
 *
 * 支持:
 *  - OpenAI: data: {"choices":[{"delta":{"content":"..."}}]}
 *  - Anthropic: event: + data: 组合
 *  - Ollama: {"response":"..."} (非 SSE，纯 JSON Lines)
 *  - MiMo: data: {"choices":[{"delta":{"content":"...","reasoning_content":"..."}}]}
 */

#include "AI/client/llm_sse_parser.h"
#include <sstream>

namespace AI {
namespace llm {

llm_sse_parser::llm_sse_parser() = default;

void llm_sse_parser::reset()
{
    m_buffer.clear();
    m_current_event.clear();
}

// ========== 格式检测 ==========

sse_format llm_sse_parser::detect_format(const std::string& first_data) const
{
    // Anthropic: 有 "event: " 前缀
    if (first_data.find("event:") == 0) {
        return sse_format::ANTHROPIC;
    }

    // 尝试解析 JSON
    try {
        auto j = nlohmann::json::parse(first_data);

        // Ollama: 有 "response" 字段
        if (j.contains("response") && j["response"].is_string()) {
            return sse_format::OLLAMA;
        }

        // OpenAI / MiMo: 有 "choices" 数组
        if (j.contains("choices") && j["choices"].is_array()) {
            if (j["choices"].size() > 0 && j["choices"][0].contains("delta")) {
                auto& delta = j["choices"][0]["delta"];
                // MiMo 有 reasoning_content
                if (delta.contains("reasoning_content")) {
                    return sse_format::MIMO;
                }
                return sse_format::OPENAI;
            }
        }
    } catch (...) {
        // 无法解析 JSON，大概率是未完成的数据
    }

    return sse_format::UNKNOWN;
}

// ========== OpenAI chunk 解析 ==========

llm_stream_chunk llm_sse_parser::parse_openai_chunk(const nlohmann::json& j)
{
    llm_stream_chunk chunk;
    chunk.done = false;

    if (j.contains("choices") && j["choices"].is_array() && !j["choices"].empty()) {
        auto& choice = j["choices"][0];

        // delta 内容
        if (choice.contains("delta")) {
            auto& delta = choice["delta"];
            if (delta.contains("content") && delta["content"].is_string()) {
                chunk.delta_content = delta["content"].get<std::string>();
            }
            if (delta.contains("reasoning_content") && delta["reasoning_content"].is_string()) {
                chunk.delta_reasoning_content = delta["reasoning_content"].get<std::string>();
            }
            if (delta.contains("role") && delta["role"].is_string()) {
                chunk.delta_role = delta["role"].get<std::string>();
            }
            // 工具调用
            if (delta.contains("tool_calls") && delta["tool_calls"].is_array()) {
                for (auto& tc : delta["tool_calls"]) {
                    llm_tool_call t;
                    if (tc.contains("id")) t.id = tc["id"].get<std::string>();
                    if (tc.contains("type") && tc["type"].is_string()) {
                        t.type = tc["type"].get<std::string>();
                    }
                    if (tc.contains("function")) {
                        if (tc["function"].contains("name") && tc["function"]["name"].is_string()) {
                            t.function.name = tc["function"]["name"].get<std::string>();
                        }
                        if (tc["function"].contains("arguments") && tc["function"]["arguments"].is_string()) {
                            t.function.arguments = tc["function"]["arguments"].get<std::string>();
                        }
                    }
                    chunk.delta_tool_calls.push_back(t);
                }
            }
        }

        // finish_reason
        if (choice.contains("finish_reason") && !choice["finish_reason"].is_null()) {
            chunk.finish_reason = choice["finish_reason"].get<std::string>();
            chunk.done = true;
        }
    }

    // 用法统计 (最后一条)
    if (j.contains("usage") && j["usage"].is_object()) {
        auto& usage = j["usage"];
        if (usage.contains("prompt_tokens")) chunk.prompt_tokens = usage["prompt_tokens"].get<int>();
        if (usage.contains("completion_tokens")) chunk.completion_tokens = usage["completion_tokens"].get<int>();
        if (usage.contains("total_tokens")) chunk.total_tokens = usage["total_tokens"].get<int>();
    }

    return chunk;
}

// ========== Anthropic chunk 解析 ==========

llm_stream_chunk llm_sse_parser::parse_anthropic_chunk(const std::string& event_type, const nlohmann::json& j)
{
    llm_stream_chunk chunk;
    chunk.done = false;

    if (event_type == "content_block_delta") {
        // {"type":"text_delta","text":"..."}
        if (j.contains("delta") && j["delta"].is_object()) {
            auto& delta = j["delta"];
            if (delta.contains("type") && delta["type"] == "text_delta") {
                if (delta.contains("text") && delta["text"].is_string()) {
                    chunk.delta_content = delta["text"].get<std::string>();
                }
            }
            if (delta.contains("type") && delta["type"] == "thinking_delta") {
                if (delta.contains("thinking") && delta["thinking"].is_string()) {
                    chunk.delta_reasoning_content = delta["thinking"].get<std::string>();
                }
            }
        }
    }
    else if (event_type == "content_block_start") {
        if (j.contains("content_block") && j["content_block"].is_object()) {
            auto& cb = j["content_block"];
            if (cb.contains("type") && cb["type"] == "text") {
                if (cb.contains("text") && cb["text"].is_string()) {
                    chunk.delta_content = cb["text"].get<std::string>();
                }
            }
            // thinking 块开始
            if (cb.contains("type") && cb["type"] == "thinking") {
                if (cb.contains("thinking") && cb["thinking"].is_string()) {
                    chunk.delta_reasoning_content = cb["thinking"].get<std::string>();
                }
            }
        }
    }
    else if (event_type == "message_delta") {
        if (j.contains("delta") && j["delta"].is_object()) {
            auto& delta = j["delta"];
            if (delta.contains("stop_reason") && delta["stop_reason"].is_string()) {
                chunk.finish_reason = delta["stop_reason"].get<std::string>();
                chunk.done = true;
            }
        }
    }
    else if (event_type == "error") {
        if (j.contains("error") && j["error"].is_object() && j["error"].contains("message")) {
            chunk.error = j["error"]["message"].get<std::string>();
            chunk.done = true;
        }
    }

    return chunk;
}

// ========== Ollama chunk 解析 ==========

llm_stream_chunk llm_sse_parser::parse_ollama_chunk(const nlohmann::json& j)
{
    llm_stream_chunk chunk;
    chunk.done = false;

    if (j.contains("response") && j["response"].is_string()) {
        chunk.delta_content = j["response"].get<std::string>();
    }

    if (j.contains("done") && j["done"].is_boolean()) {
        chunk.done = j["done"].get<bool>();
        if (chunk.done) {
            // 最后一条可能包含统计信息
        if (j.contains("eval_count")) {
            chunk.completion_tokens = j["eval_count"].get<int>();
        }
        if (j.contains("prompt_eval_count")) {
            chunk.prompt_tokens = j["prompt_eval_count"].get<int>();
        }
            chunk.finish_reason = "stop";
        }
    }

    return chunk;
}

// ========== 单行解析 ==========

void llm_sse_parser::parse_line(const std::string& data_line, const sse_callbacks& callbacks)
{
    // 空行 = event 结束 (Anthropic)
    if (data_line.empty()) {
        m_current_event.clear();
        return;
    }

    // 解析 "event: xxx"
    if (data_line.substr(0, 6) == "event:") {
        m_current_event = data_line.substr(6);
        // 去除前导空格
        auto pos = m_current_event.find_first_not_of(' ');
        if (pos != std::string::npos) {
            m_current_event = m_current_event.substr(pos);
        }
        return;
    }

    // 解析 "data: xxx"
    if (data_line.substr(0, 6) == "data: ") {
        std::string data_str = data_line.substr(6);

        // [DONE] 信号
        if (data_str == "[DONE]") {
            if (callbacks.on_done) callbacks.on_done("stop");
            return;
        }

        // 尝试解析 JSON
        try {
            auto j = nlohmann::json::parse(data_str);

            llm_stream_chunk chunk;
            chunk.done = false;

            // 根据 event type 分派 (Anthropic)
            if (!m_current_event.empty()) {
                chunk = parse_anthropic_chunk(m_current_event, j);
            }
            // OpenAI / MiMo 格式
            else if (j.contains("choices") && j["choices"].is_array()) {
                chunk = parse_openai_chunk(j);
            }
            // Ollama 格式
            else if (j.contains("response") && j["response"].is_string()) {
                chunk = parse_ollama_chunk(j);
            }
            // 通用 fallback
            else if (j.contains("content") && j["content"].is_string()) {
                chunk.delta_content = j["content"].get<std::string>();
            }
            else {
                // 无法识别的格式，尝试提取 content
                if (j.contains("text") && j["text"].is_string()) {
                    chunk.delta_content = j["text"].get<std::string>();
                }
            }

            if (callbacks.on_chunk) callbacks.on_chunk(chunk);

            // 结束信号在 chunk 中
            if (chunk.done && callbacks.on_done) {
                callbacks.on_done(chunk.finish_reason);
            }
        } catch (const nlohmann::json::parse_error&) {
            // 累积 buffer，尝试后续拼接
            m_buffer += data_str;
            try {
                auto j = nlohmann::json::parse(m_buffer);
                m_buffer.clear();

                llm_stream_chunk chunk = parse_openai_chunk(j);
                if (callbacks.on_chunk) callbacks.on_chunk(chunk);
                if (chunk.done && callbacks.on_done) {
                    callbacks.on_done(chunk.finish_reason);
                }
            } catch (...) {
                // 仍无法解析，等待更多数据
            }
        }
        return;
    }

    // 纯 JSON Lines (Ollama / 兼容)
    if (data_line[0] == '{') {
        try {
            auto j = nlohmann::json::parse(data_line);
            llm_stream_chunk chunk = parse_ollama_chunk(j);
            if (callbacks.on_chunk) callbacks.on_chunk(chunk);
            if (chunk.done && callbacks.on_done) {
                callbacks.on_done(chunk.finish_reason);
            }
        } catch (...) {
            // 忽略无法解析的行
        }
    }
}

// ========== Buffer 解析 (更适合 Ollama) ==========

void llm_sse_parser::parse_buffer(const std::string& buffer, const sse_callbacks& callbacks)
{
    std::istringstream stream(buffer);
    std::string line;
    while (std::getline(stream, line)) {
        // 去除尾部 \r
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        parse_line(line, callbacks);
    }
}

} // namespace llm
} // namespace AI
