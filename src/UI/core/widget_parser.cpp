/// @file widget_parser.cpp
/// @brief 统一控件树（控件文本）解析实现
///
/// 使用 parser::html 的宽容 HTML 解析器，将 HTML 控件文本转换为后端无关的
/// ui::widget::widget_tree。该树可被 Window / Terminal 两套 UI 分别翻译。

#include <UI/Widget/widget_tree.h>
#include <parser/html/html_parser.h>

#include <cctype>

namespace ui::widget {

namespace {

/// @brief 去除字符串首尾空白
std::string trim(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return s.substr(start, end - start);
}

/// @brief 将 DOM 节点转换为统一控件节点（递归）
widget_node_ptr dom_to_widget(const parser::html::dom_ptr& node) {
    if (!node) return nullptr;

    switch (node->type()) {
        case parser::html::node_type::element: {
            auto w = std::make_shared<widget_node>(node->tag_name());
            for (const auto& [k, v] : node->attributes()) {
                w->set_attr(k, v);
            }
            for (const auto& child : node->children()) {
                if (!child) continue;
                if (child->type() == parser::html::node_type::text) {
                    std::string text = trim(child->text_content());
                    if (!text.empty()) {
                        if (!w->text.empty()) w->text += text;
                        else w->text = text;
                    }
                    continue;
                }
                if (child->type() == parser::html::node_type::comment) continue;
                if (auto cw = dom_to_widget(child)) {
                    w->children.push_back(cw);
                }
            }
            return w;
        }
        case parser::html::node_type::text: {
            std::string text = trim(node->text_content());
            if (text.empty()) return nullptr;
            auto w = std::make_shared<widget_node>();
            w->text = text;
            return w;
        }
        default:
            // document / comment 不生成控件节点，仅展开其子节点
            for (const auto& child : node->children()) {
                if (auto cw = dom_to_widget(child)) {
                    return cw;   // 文档根只含一个根元素
                }
            }
            return nullptr;
    }
}

} // namespace

// =============================================================================
// 公开接口
// =============================================================================

widget_result<widget_tree> parse_html(std::string_view html) {
    parser::html::html_parser parser;
    auto parse_result = parser.parse(html);
    if (!parse_result.is_success()) {
        return widget_result<widget_tree>::failure(
            widget_error::parse_failed, parse_result.message().empty()
                ? "控件文本解析失败" : parse_result.message());
    }

    parser::html::dom_ptr doc = parse_result.value();
    if (!doc) {
        return widget_result<widget_tree>::failure(
            widget_error::parse_failed, "控件文本缺少文档根节点");
    }

    widget_tree tree;
    // 文档根的子元素即顶层控件
    for (const auto& child : doc->children()) {
        if (!child) continue;
        if (child->type() == parser::html::node_type::comment) continue;
        auto w = dom_to_widget(child);
        if (w) tree.roots.push_back(w);
    }

    if (tree.roots.empty()) {
        return widget_result<widget_tree>::failure(
            widget_error::invalid_hierarchy, "控件文本缺少根控件");
    }

    return widget_result<widget_tree>::success(std::move(tree));
}

} // namespace ui::widget
