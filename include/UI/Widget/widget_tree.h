#pragma once

/**
 * @file widget_tree.h
 * @brief 统一控件树（控件文本）模块 — 后端无关的 UI 控件描述
 *
 * 属于 UI 模块、独立于 终端(Terminal) 与 窗口(Window) 两套 UI 构型：
 *   - widget_node：一个控件节点（标签 + 属性 + 文本 + 子节点），不引用任何
 *     终端或窗口的具体控件类型；
 *   - widget_tree：统一控件树文档（根节点列表），可被翻译为窗口 UI 或终端 UI
 *     两套不同的控件构型；
 *   - 控件文本保存：widget_tree <=> HTML 文本（parse_html / to_html），
 *     供"同空间树解析为终端与 window 两套不同 ui 构型"复用。
 *
 * 目标路由（ui_target）：
 *   - 文本根标签 <window> 默认路由到窗口 UI，<terminal> 默认路由到终端 UI；
 *   - 亦可在根节点上声明 target="window"/"terminal" 强制指定，或调用方
 *     显式传入 ui_target 覆盖（例如把编写为 window 的布局解析为终端 UI）。
 */

#include <string>
#include <string_view>
#include <map>
#include <vector>
#include <memory>
#include <optional>
#include <functional>
#include <cstdint>

#include "mylib/result.hpp"

namespace ui::widget {

// =============================================================================
// 目标 UI 类型
// =============================================================================

/// @brief 目标 UI 类型：统一控件树将被翻译为哪种 UI 构型
enum class ui_target {
    auto_,      ///< 自动推断：<window> -> 窗口，<terminal> -> 终端
    window,     ///< 窗口 UI
    terminal    ///< 终端 UI
};

/// @brief 序列化为字符串（用于控件文本中的 target 属性）
inline const char* to_string(ui_target t) {
    switch (t) {
        case ui_target::window:   return "window";
        case ui_target::terminal: return "terminal";
        case ui_target::auto_:
        default:                  return "auto";
    }
}

/// @brief 从字符串解析 ui_target
inline std::optional<ui_target> target_from_string(const std::string& s) {
    if (s == "window")   return ui_target::window;
    if (s == "terminal") return ui_target::terminal;
    if (s == "auto")     return ui_target::auto_;
    return std::nullopt;
}

// =============================================================================
// 统一控件节点
// =============================================================================

struct widget_node;

using widget_node_ptr = std::shared_ptr<widget_node>;

/// @brief 统一控件树节点（后端无关，始终由 shared_ptr 持有）
struct widget_node : public std::enable_shared_from_this<widget_node> {
    std::string tag;                              ///< 标签名（如 "button"）
    std::map<std::string, std::string> attrs;     ///< 属性表（有序，便于稳定序列化）
    std::string text;                             ///< 内联文本内容
    std::vector<widget_node_ptr> children;        ///< 子控件节点

    widget_node() = default;
    explicit widget_node(std::string tag_name) : tag(std::move(tag_name)) {}

    // ---- 属性访问 ----

    void set_attr(std::string key, std::string value) {
        attrs[std::move(key)] = std::move(value);
    }

    [[nodiscard]] std::optional<std::string> attr(const std::string& key) const {
        auto it = attrs.find(key);
        if (it != attrs.end()) return it->second;
        return std::nullopt;
    }

    [[nodiscard]] bool has_attr(const std::string& key) const {
        return attrs.find(key) != attrs.end();
    }

    [[nodiscard]] std::optional<int> attr_int(const std::string& key) const {
        auto v = attr(key);
        if (!v) return std::nullopt;
        try {
            size_t pos = 0;
            int value = std::stoi(*v, &pos);
            if (pos == v->size()) return value;
        } catch (...) {}
        return std::nullopt;
    }

    [[nodiscard]] std::optional<float> attr_float(const std::string& key) const {
        auto v = attr(key);
        if (!v) return std::nullopt;
        try {
            size_t pos = 0;
            float value = std::stof(*v, &pos);
            if (pos == v->size()) return value;
        } catch (...) {}
        return std::nullopt;
    }

    [[nodiscard]] std::optional<bool> attr_bool(const std::string& key) const {
        auto v = attr(key);
        if (!v) return std::nullopt;
        if (*v == "true" || *v == "1" || *v == "yes") return true;
        if (*v == "false" || *v == "0" || *v == "no") return false;
        return std::nullopt;
    }

    /// @brief 解析 #RGB / #RGBA / #RRGGBB / #RRGGBBAA 颜色，返回 0xRRGGBBAA
    [[nodiscard]] std::optional<uint32_t> attr_color(const std::string& key) const {
        auto v = attr(key);
        if (!v || v->empty() || (*v)[0] != '#') return std::nullopt;
        std::string hex = v->substr(1);
        if (hex.size() == 3 || hex.size() == 4) {
            std::string expanded;
            expanded.reserve(hex.size() * 2);
            for (char ch : hex) { expanded.push_back(ch); expanded.push_back(ch); }
            hex = std::move(expanded);
        }
        if (hex.size() != 6 && hex.size() != 8) return std::nullopt;
        try {
            uint32_t value = static_cast<uint32_t>(std::stoul(hex, nullptr, 16));
            if (hex.size() == 6) value = (value << 8) | 0xFFu;   // RRGGBB -> RRGGBBAA
            return value;
        } catch (...) {}
        return std::nullopt;
    }

    // ---- 子节点 ----

    /// @brief 创建并追加一个子节点
    widget_node_ptr add_child(const std::string& child_tag) {
        auto child = std::make_shared<widget_node>(child_tag);
        children.push_back(child);
        return child;
    }

    void add_child(const widget_node_ptr& child) {
        if (child) children.push_back(child);
    }

    /// @brief 深度优先遍历（含自身）
    void walk(const std::function<void(const widget_node&, int depth)>& fn, int depth = 0) const {
        if (fn) fn(*this, depth);
        for (const auto& c : children)
            if (c) c->walk(fn, depth + 1);
    }

    /// @brief 按 id 属性深度优先查找（返回 shared_ptr）
    widget_node_ptr find_by_id(const std::string& id) const {
        if (auto v = attr("id"); v && *v == id) {
            return std::const_pointer_cast<widget_node>(shared_from_this());
        }
        for (const auto& c : children)
            if (c)
                if (auto r = c->find_by_id(id))
                    return r;
        return nullptr;
    }

    /// @brief 将本节点（含子树）序列化为 HTML 控件文本
    [[nodiscard]] std::string to_html() const {
        std::string out;
        append_html(out);
        return out;
    }

    /// @brief 追加本节点（含子树）到输出流
    void append_html(std::string& out) const {
        if (tag.empty() && !text.empty()) {
            out += escape(text);
            return;
        }
        if (tag.empty()) return;

        out += '<';
        out += tag;
        for (const auto& [k, v] : attrs) {
            out += ' ';
            out += k;
            out += "=\"";
            out += escape(v);
            out += '"';
        }
        if (children.empty() && text.empty()) {
            out += "/>\n";
            return;
        }
        out += '>';
        if (!text.empty()) out += escape(text);
        for (const auto& c : children)
            if (c) c->append_html(out);
        out += "</";
        out += tag;
        out += ">\n";
    }

    /// @brief HTML 文本转义
    static std::string escape(const std::string& s) {
        std::string out;
        out.reserve(s.size());
        for (char ch : s) {
            switch (ch) {
                case '&': out += "&amp;"; break;
                case '<': out += "&lt;"; break;
                case '>': out += "&gt;"; break;
                case '"': out += "&quot;"; break;
                case '\'': out += "&#39;"; break;
                default:  out += ch; break;
            }
        }
        return out;
    }
};

// =============================================================================
// 统一控件树（文档）
// =============================================================================

/// @brief 控件文本错误
enum class widget_error {
    success = 0,
    parse_failed,         ///< HTML 文本解析失败
    invalid_hierarchy,    ///< 非法控件层级
    unknown_target        ///< 无法推断目标 UI 类型
};

/// @brief 统一结果类型
template<typename T>
using widget_result = mylib::result<T, widget_error>;

/// @brief ADL 错误描述
inline std::string error_message(widget_error e) {
    switch (e) {
        case widget_error::success:           return "成功";
        case widget_error::parse_failed:      return "控件文本解析失败";
        case widget_error::invalid_hierarchy: return "非法控件层级";
        case widget_error::unknown_target:    return "无法推断目标 UI 类型";
        default:                              return "未知控件文本错误";
    }
}

/// @brief 统一控件树文档
struct widget_tree {
    std::vector<widget_node_ptr> roots;       ///< 顶层节点列表

    /// @brief 顶层根节点（通常为 <window>/<terminal>/<panel>）
    [[nodiscard]] widget_node_ptr root() const {
        for (const auto& r : roots)
            if (r && !r->tag.empty()) return r;
        return nullptr;
    }

    /// @brief 从根标签 / target 属性推断目标 UI 类型
    [[nodiscard]] ui_target infer_target() const {
        auto r = root();
        if (!r) return ui_target::auto_;

        // 优先读取根节点显式声明的 target 属性
        if (auto t = r->attr("target"); t) {
            if (auto parsed = target_from_string(*t); parsed) return *parsed;
        }
        // 其次依据根标签推断
        if (r->tag == "window")   return ui_target::window;
        if (r->tag == "terminal") return ui_target::terminal;
        return ui_target::auto_;
    }

    /// @brief 节点总数（用于测试/统计）
    [[nodiscard]] size_t node_count() const {
        size_t count = 0;
        for (const auto& r : roots)
            if (r) r->walk([&count](const widget_node&, int) { ++count; });
        return count;
    }

    /// @brief 序列化为 HTML 控件文本
    [[nodiscard]] std::string to_html() const {
        std::string out;
        for (const auto& r : roots)
            if (r) r->append_html(out);
        return out;
    }

    /// @brief 清除根节点的 target 声明（便于在两种 UI 间复用同份文本）
    void clear_target_attribute() {
        auto r = root();
        if (r) r->attrs.erase("target");
    }
};

// =============================================================================
// 解析入口（声明：实现在 src/ui_core/widget_parser.cpp，依赖 parser 模块）
// =============================================================================

/// @brief 从 HTML 控件文本解析为统一控件树
/// @note 需要链接 mylib_parser（通常经 mylib_ui_core 传递）
widget_result<widget_tree> parse_html(std::string_view html);

} // namespace ui::widget
