#pragma once

#include <string>
#include <vector>
#include <functional>
#include <memory>
#include "types.h"

namespace AI {
namespace llm {

// ========== LLM 客户端抽象基类 ==========

class llm_client {
public:
    virtual ~llm_client() = default;

    // 对话补全
    virtual llm_response chat(
        const std::vector<llm_message>& messages,
        const llm_options& options = {}) = 0;

    // 流式对话补全
    // callback 返回 true 继续，false 中断
    virtual void chat_stream(
        const std::vector<llm_message>& messages,
        std::function<bool(const llm_stream_chunk&)> callback,
        const llm_options& options = {}) = 0;

    // 文本向量化
    virtual std::vector<std::vector<float>> embedding(
        const std::string& model,
        const std::vector<std::string>& input) = 0;

    // 后端名称
    virtual std::string name() const = 0;

    // 服务是否可用
    virtual bool is_available() const = 0;
};

} // namespace llm
} // namespace AI
