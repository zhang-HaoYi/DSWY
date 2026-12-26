#pragma once

// 双侧 UI 通用的文本省略与悬浮气泡策略
// 供 Window UI 与 Terminal UI 对称复用，保证统一 HTML 描述层下属性与默认口径一致。

#include <algorithm>
#include <map>
#include <optional>
#include <string>

namespace ui {
namespace widget {

// 默认省略号为 ASCII 三点（不是表情）；延时 450ms 落在建议的 400-500ms 区间。
inline constexpr const char* kDefaultEllipsisText = "...";
inline constexpr int kDefaultTooltipDelayMs = 450;

// 双侧对称的 HTML 属性名
inline constexpr const char* kAttrEllipsis = "ellipsis";
inline constexpr const char* kAttrEllipsisText = "ellipsis-text";
inline constexpr const char* kAttrTooltip = "tooltip";
inline constexpr const char* kAttrTooltipEnabled = "tooltip-enabled";
inline constexpr const char* kAttrTooltipDelay = "tooltip-delay";

struct TextPolicy {
    bool ellipsis_enabled = true;              // 超宽自动省略号截断
    std::string ellipsis_text = kDefaultEllipsisText;  // 可覆盖；空串表示仅截断不加省略号
    bool tooltip_enabled = true;               // 已截断文本悬浮气泡开关
    int tooltip_delay_ms = kDefaultTooltipDelayMs;     // 静止延时阈值
};

struct TextPolicyAttributes {
    TextPolicy policy;
    std::optional<std::string> tooltip_text;   // 显式全文；缺省用控件全文
};

inline bool parse_bool_value(const std::string& s, bool fallback) {
    if (s == "true" || s == "1" || s == "yes") return true;
    if (s == "false" || s == "0" || s == "no") return false;
    return fallback;
}

inline int parse_int_value(const std::string& s, int fallback) {
    if (s.empty()) return fallback;
    try {
        size_t pos = 0;
        int v = std::stoi(s, &pos);
        if (pos == s.size()) return v;
    } catch (...) {}
    return fallback;
}

inline TextPolicyAttributes parse_text_policy_attributes(
    const std::map<std::string, std::string>& attrs)
{
    TextPolicyAttributes out;
    auto it = attrs.find(kAttrEllipsis);
    if (it != attrs.end())
        out.policy.ellipsis_enabled = parse_bool_value(it->second, true);
    it = attrs.find(kAttrEllipsisText);
    if (it != attrs.end())
        out.policy.ellipsis_text = it->second;
    it = attrs.find(kAttrTooltipEnabled);
    if (it != attrs.end())
        out.policy.tooltip_enabled = parse_bool_value(it->second, true);
    it = attrs.find(kAttrTooltipDelay);
    if (it != attrs.end())
        out.policy.tooltip_delay_ms = (std::max)(0, parse_int_value(it->second,
                                                                    kDefaultTooltipDelayMs));
    it = attrs.find(kAttrTooltip);
    if (it != attrs.end())
        out.tooltip_text = it->second;
    return out;
}

// 返回 UTF-8 下一个码点的字节长度；非法续字节按 1 字节处理，避免切坏多字节序列。
inline size_t utf8_codepoint_length(const char* s, size_t remaining) {
    if (!s || remaining == 0) return 0;
    const unsigned char lead = static_cast<unsigned char>(s[0]);
    size_t len = 1;
    if ((lead & 0xE0) == 0xC0) len = 2;
    else if ((lead & 0xF0) == 0xE0) len = 3;
    else if ((lead & 0xF8) == 0xF0) len = 4;
    if (len > remaining) return 1;
    for (size_t i = 1; i < len; ++i) {
        if ((static_cast<unsigned char>(s[i]) & 0xC0) != 0x80) return 1;
    }
    return len;
}

// 按码点安全截断；WidthFn 接收单个 UTF-8 码点子串，返回像素宽度或终端显示宽度。
// ellipsis_enabled 为 false 时原样返回全文（关闭自动截断）。
template<typename WidthFn>
inline std::string truncate_with_ellipsis(const std::string& text, int max_width,
                                          const TextPolicy& policy, WidthFn width_of)
{
    if (max_width <= 0) return std::string();
    if (!policy.ellipsis_enabled) return text;
    if (width_of(text) <= max_width) return text;

    const std::string ellipsis = policy.ellipsis_text;
    const int ellipsis_w = width_of(ellipsis);
    if (ellipsis_w > max_width) return std::string();

    std::string out;
    int used = 0;
    size_t i = 0;
    while (i < text.size()) {
        const size_t len = utf8_codepoint_length(text.data() + i, text.size() - i);
        const int cw = width_of(text.substr(i, len));
        if (used + cw + ellipsis_w > max_width) break;
        out.append(text, i, len);
        used += cw;
        i += len;
    }
    return out + ellipsis;
}

template<typename WidthFn>
inline bool is_text_truncated(const std::string& text, int max_width,
                              const TextPolicy& policy, WidthFn width_of)
{
    return max_width > 0 && policy.ellipsis_enabled && width_of(text) > max_width;
}

} // namespace widget
} // namespace ui
