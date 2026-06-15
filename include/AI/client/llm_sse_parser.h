#pragma once

#include <string>
#include <functional>
#include <nlohmann/json.hpp>
#include "types.h"

namespace AI {
namespace llm {

/**
 * llm_sse_parser — 统一 SSE 解析器
 *
 * 职责:
 *  解析 LLM 后端的流式 SSE 行数据，自动识别 OpenAI / Anthropic / Ollama / MiMo 格式
 *  构造统一的 llm_stream_chunk 供上层使用
 *
 * 用法:
 *  外部循环读取行，逐行调用 parse_line()
 *  或使用 parse_buffer() 一次性传入积累的 buffer
 */

// SSE 事件回调
struct sse_callbacks {
    std::function<void(const llm_stream_chunk&)> on_chunk;
    std::function<void(const std::string&)> on_done;       // [DONE] 或 finish_reason
    std::function<void(const std::string&)> on_error;      // 错误消息
};

// 识别的 SSE 格式
enum class sse_format {
    OPENAI,        // data: {"choices":[{"delta":{"content":"..."}}]}
    ANTHROPIC,     // event: content_block_delta / message_delta
    OLLAMA,        // {"response":"..."} (JSON Lines)
    MIMO,          // data: {"choices":[{"delta":{"content":"...","reasoning_content":"..."}}]}
    UNKNOWN
};

class llm_sse_parser {
public:
    llm_sse_parser();

    // 检测格式 (基于首次接收的数据)
    sse_format detect_format(const std::string& first_data) const;

    // 解析一行 SSE 数据 (不含 "data: " 前缀的纯 data 内容)
    // 内部调用 callbacks.on_chunk / on_done / on_error
    void parse_line(const std::string& data_line, const sse_callbacks& callbacks);

    // 解析累积 buffer (适合 Ollama 等无 SSE 前缀的流)
    void parse_buffer(const std::string& buffer, const sse_callbacks& callbacks);

    // 构造 chunk: 从 JSON choices 中提取 (OpenAI/MiMo 兼容)
    static llm_stream_chunk parse_openai_chunk(const nlohmann::json& j);

    // 构造 chunk: 从 Anthropic 事件中提取
    static llm_stream_chunk parse_anthropic_chunk(const std::string& event_type, const nlohmann::json& j);

    // 构造 chunk: 从 Ollama JSON 行提取
    static llm_stream_chunk parse_ollama_chunk(const nlohmann::json& j);

    // 重置状态 (新流开始)
    void reset();

private:
    std::string m_buffer;          // 累积未完成的 JSON
    std::string m_current_event;  // 当前 SSE event 类型 (Anthropic)
};

} // namespace llm
} // namespace AI
