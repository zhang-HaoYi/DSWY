/**
 * @file tool_call_detector.h
 * @brief v1 SSE 工具调用接缝：命中内部工具时抑制调用片段并给加粗提示（T5）
 *
 * 设计口径（方案 §6 T5 / 用户裁定）：后端不接真实知识库，只在 SSE 增量文本里
 * 识别内部工具调用标记。命中后：外部收不到调用片段（抑制后续 delta），改为
 * 另起一行输出加粗文本提示模型正在查知识库，避免外部误以为卡住。
 * 未命中时原样透传，不改动任何 delta 文本。
 *
 * 纯函数/无外部依赖（C1）：本头只依赖标准库，可直接单测。
 * C3：全部接口返回 bool/字符串，不抛异常逃逸。
 */
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace lingshu {
namespace v1 {

/// 命中结果：hit 表示当前消息已命中；emit_hint 表示本次需要输出提示；hint 是提示文本
struct ToolCallHit {
    bool hit = false;
    bool emit_hint = false;
    std::string hint;
};

/**
 * @brief 无状态单次检测（纯函数）：给定一段文本是否命中内部工具调用标记
 *
 * 用于非流式结果与测试桩；流式跨块场景请用 ToolCallDetector::feed 保留边界状态。
 * @param text 待检测文本
 * @return 命中 true
 */
inline bool tool_call_detected(const std::string& text) {
    static const char* const kMarkers[] = {
        "to=functions.", "to=knowledge", "knowledge_search",
        "tool_calls", "recipient=", "<|tool_call|>",
    };
    for (const char* marker : kMarkers) {
        if (text.find(marker) != std::string::npos) {
            return true;
        }
    }
    return false;
}

/// 命中时输出的加粗提示（另起一行，字符串字面量不受注释规范约束）
inline const char* tool_call_hint() {
    return "\n**模型正在查询知识库，请稍候。**\n";
}

/**
 * @brief 有状态流式检测器：逐块吃 SSE 增量，跨块保留可能被切断的标记前缀
 *
 * 一旦命中，后续 feed 一律返回 hit=true 且不产生文本（调用片段全部抑制），
 * 直到 reset() 开新一轮消息。提示只在命中当次返回一次，避免重复输出。
 */
class ToolCallDetector {
public:
    ToolCallDetector() = default;

    /// 喂入一段 delta；返回本次是否命中、是否该输出提示及其文本
    ToolCallHit feed(const std::string& delta) {
        ToolCallHit result;
        if (hit_) {
            result.hit = true;
            return result;
        }
        buffer_.append(delta);
        if (tool_call_detected(buffer_)) {
            hit_ = true;
            result.hit = true;
            result.emit_hint = true;
            result.hint = tool_call_hint();
            buffer_.clear();
            return result;
        }
        keep_partial_suffix();
        return result;
    }

    /// 开新一轮消息（清空命中状态与缓冲）
    void reset() {
        hit_ = false;
        buffer_.clear();
    }

    bool hit() const { return hit_; }

private:
    /// 只保留可能是某个标记前缀的最长后缀，解决标记被 SSE 分块切断的边界问题
    void keep_partial_suffix() {
        static const char* const kMarkers[] = {
            "to=functions.", "to=knowledge", "knowledge_search",
            "tool_calls", "recipient=", "<|tool_call|>",
        };
        std::size_t keep = 0;
        for (const char* marker : kMarkers) {
            const std::size_t mlen = std::string(marker).size();
            const std::size_t max_cmp = buffer_.size() < mlen ? buffer_.size() : mlen;
            for (std::size_t n = max_cmp; n > keep; --n) {
                if (buffer_.compare(buffer_.size() - n, n, marker, n) == 0) {
                    keep = n;
                    break;
                }
            }
        }
        if (keep < buffer_.size()) {
            buffer_.erase(0, buffer_.size() - keep);
        }
    }

    bool hit_ = false;
    std::string buffer_;
};

} // namespace v1
} // namespace lingshu
