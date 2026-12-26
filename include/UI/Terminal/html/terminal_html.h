#pragma once

/**
 * @file terminal_html.h
 * @brief 终端 UI 的 HTML 控件文本解析逻辑
 *
 * 将 ui::widget 统一控件树（控件文本）翻译为终端控件树：
 *   - 根节点 <window> / <terminal> / <panel> / <container> -> terminal_panel；
 *   - 叶子标签 -> 对应终端控件（label/button/checkbox/progress-bar/slider/
 *     dropdown/text-input/list-view/tree-view/status-bar/text-display）。
 *
 * 目标路由（与 ui::widget 统一模块一致）：
 *   - 编写为 <window> 的布局默认路由到窗口 UI；本模块亦可显式以终端方式
 *     解析同一份 window 布局（传入 ui_target::terminal 覆盖）。
 *   - 根节点 target 属性可强制指定。
 *
 * 纯头文件实现，使用需链接 mylib_parser（HTML -> DOM -> 统一控件树）。
 */

#include <UI/Widget/widget_tree.h>
#include <UI/Widget/widget_factory.h>
#include "../control/widget.h"
#include "../control/widgets.h"
#include "../control/tooltip.h"
#include <string>
#include <string_view>
#include <vector>
#include <memory>
#include <functional>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace ui {
namespace terminal {
namespace html {

using namespace ui::widget;

// =============================================================================
// 终端控件文档（渲染 + 事件 + 焦点管理）
// =============================================================================

/// @brief 终端控件文档：持有根控件树，统一渲染 / 按键 / 焦点导航
class terminal_document {
public:
    terminal_widget_ptr root;         ///< 根控件（通常为 panel）
    int width = 80;                   ///< 画布宽度
    int height = 24;                  ///< 画布高度
    TooltipManager tooltip;          ///< 独立悬浮气泡调度器

    /// @brief 设置窗口边界，供气泡左右/上下避让钳制
    void set_window_bounds(int w, int h) {
        width = w;
        height = h;
        tooltip.set_window_bounds(rect{0, 0, w, h});
    }

    /// @brief 帧更新（推进控件动画与悬浮气泡延时）
    void update(int delta_ms) {
        if (root) root->update(delta_ms);
        tooltip.update(delta_ms);
    }

    /// @brief 渲染整棵控件树到画布，最后叠加悬浮气泡
    void render(canvas& cvs) {
        if (root && root->is_visible()) root->render(cvs);
        tooltip.render(cvs);
    }

    /// @brief 鼠标事件入口：驱动 hover 悬浮态与延时气泡
    void handle_mouse(const terminal_mouse_event& m) {
        tooltip.handle_mouse(m, root.get());
        if (root) root->handle_mouse(m, root->get_bounds());
    }

    /// @brief 按键转发：Tab 切换焦点，其余路由到当前焦点控件
    bool handle_key(int key_code) {
        if (key_code == '\t') { next_focus(false); return true; }
        if (key_code == key::esc) { clear_focus(); return true; }
        auto* focused = focused_widget();
        if (focused) return focused->handle_key(key_code);
        return false;
    }

    /// @brief 切换焦点到下一个/上一个可聚焦控件
    void next_focus(bool backward) {
        rebuild_focus_order();
        if (focus_order_.empty()) return;

        int idx = current_focus_index();
        if (backward) {
            idx = (idx - 1 + static_cast<int>(focus_order_.size())) % static_cast<int>(focus_order_.size());
        } else {
            idx = (idx + 1) % static_cast<int>(focus_order_.size());
        }
        set_focus_index(idx);
    }

    /// @brief 聚焦到第一个可聚焦控件
    void focus_first() {
        rebuild_focus_order();
        if (!focus_order_.empty()) set_focus_index(0);
    }

    void clear_focus() {
        if (root) root->for_each([](terminal_widget& w) { w.set_focused(false); });
        focus_index_ = 0;
    }

    terminal_widget* focused_widget() const {
        return root ? root->focused_widget() : nullptr;
    }

    /// @brief 按名称查找控件
    terminal_widget* find_by_name(const std::string& name) const {
        return root ? root->find_by_name(name) : nullptr;
    }

    /// @brief 查找并获得指定类型控件（模板）
    template<typename T>
    T* find_as(const std::string& name) const {
        return dynamic_cast<T*>(find_by_name(name));
    }

private:
    std::vector<terminal_widget*> focus_order_;
    size_t focus_index_ = 0;

    void rebuild_focus_order() {
        focus_order_.clear();
        if (root) root->collect_focusable(focus_order_);
        if (!focus_order_.empty())
            focus_index_ = (std::min)(focus_index_, focus_order_.size() - 1);
    }

    int current_focus_index() const {
        if (focus_order_.empty()) return 0;
        auto* focused = focused_widget();
        for (size_t i = 0; i < focus_order_.size(); ++i)
            if (focus_order_[i] == focused) return static_cast<int>(i);
        return static_cast<int>(focus_index_);
    }

    void set_focus_index(int idx) {
        clear_focus();
        if (idx >= 0 && idx < static_cast<int>(focus_order_.size())) {
            focus_order_[idx]->set_focused(true);
            focus_index_ = static_cast<size_t>(idx);
        }
    }
};

// =============================================================================
// 属性辅助
// =============================================================================

namespace detail {

/// @brief 0xRRGGBBAA -> terminal_color
inline terminal_color color_from_rgba(uint32_t rgba) {
    return terminal_color::from_hex(rgba >> 8);
}

/// @brief 应用通用属性（位置/可见/名称/文本等）
inline void apply_common(terminal_widget* w, const widget_node& node) {
    if (!w) return;
    if (auto v = node.attr("id"); v) w->set_name(*v);

    int x = node.attr_int("x").value_or(0);
    int y = node.attr_int("y").value_or(0);
    int width = node.attr_int("width").value_or(0);
    int height = node.attr_int("height").value_or(0);
    if (width > 0 || height > 0 || x != 0 || y != 0)
        w->set_bounds(x, y, width, height);

    if (auto v = node.attr_bool("visible"); v) w->set_visible(*v);
    if (auto v = node.attr_bool("enabled"); v) w->set_enabled(*v);

    // T6: 与 Window HTML 同名的省略号与悬浮气泡属性
    const auto parsed = ui::widget::parse_text_policy_attributes(node.attrs);
    w->set_text_policy(parsed.policy);
    if (parsed.tooltip_text) w->set_tooltip_text(*parsed.tooltip_text);
}

/// @brief 解析列表值（items="a,b,c" 或 children <item>）
inline std::vector<std::string> parse_items(const widget_node& node) {
    std::vector<std::string> items;
    if (auto it = node.attr("items"); it) {
        std::string cur;
        for (char ch : *it) {
            if (ch == ',') { if (!cur.empty()) items.push_back(cur); cur.clear(); }
            else cur += ch;
        }
        if (!cur.empty()) items.push_back(cur);
    }
    for (const auto& c : node.children) {
        if (!c) continue;
        if (c->tag == "item" || c->tag == "option") {
            std::string text = c->attr("text").value_or(c->text);
            if (text.empty()) text = c->attr("value").value_or("");
            items.push_back(text);
        }
    }
    return items;
}

} // namespace detail

// =============================================================================
// 节点 -> 终端控件
// =============================================================================

/// @brief 从统一控件节点构建终端控件（不含子节点装配）
inline widget_result<terminal_widget_ptr> build_widget(const widget_node& node) {
    const std::string& tag = node.tag;
    auto& pal = terminal_theme_manager::instance().palette();

    if (tag == "label" || tag == "text-display") {
        auto w = std::make_shared<terminal_label>();
        detail::apply_common(w.get(), node);
        if (!node.text.empty()) w->set_text(node.text);
        if (auto v = node.attr("text"); v) w->set_text(*v);
        if (auto c = node.attr_color("text-color"); c) w->set_text_color(detail::color_from_rgba(*c));
        if (auto c = node.attr_color("bg-color"); c) w->set_background_color(detail::color_from_rgba(*c));
        if (tag == "text-display") w->set_multiline(true);
        return widget_result<terminal_widget_ptr>::success(w);
    }

    if (tag == "button") {
        auto w = std::make_shared<terminal_button>();
        detail::apply_common(w.get(), node);
        if (auto v = node.attr("text"); v) w->set_text(*v);
        if (node.text.empty() == false && w->get_text().empty()) w->set_text(node.text);
        if (auto c = node.attr_color("text-color"); c) w->set_text_color(detail::color_from_rgba(*c));
        if (auto c = node.attr_color("bg-color"); c) w->set_background_color(detail::color_from_rgba(*c));
        return widget_result<terminal_widget_ptr>::success(w);
    }

    if (tag == "checkbox") {
        auto w = std::make_shared<terminal_checkbox>();
        detail::apply_common(w.get(), node);
        if (auto v = node.attr("text"); v) w->set_text(*v);
        if (auto v = node.attr_bool("checked"); v) w->set_checked(*v);
        return widget_result<terminal_widget_ptr>::success(w);
    }

    if (tag == "progress-bar") {
        auto w = std::make_shared<terminal_progress_bar>();
        detail::apply_common(w.get(), node);
        if (auto v = node.attr_float("value"); v) w->set_progress(*v / 100.0f);
        else if (auto v = node.attr_float("progress"); v) w->set_progress(*v);
        return widget_result<terminal_widget_ptr>::success(w);
    }

    if (tag == "slider") {
        auto w = std::make_shared<terminal_slider>();
        detail::apply_common(w.get(), node);
        float min = node.attr_float("min").value_or(0.0f);
        float max = node.attr_float("max").value_or(100.0f);
        float step = node.attr_float("step").value_or(1.0f);
        w->set_range(min, max, step);
        if (auto v = node.attr_float("value"); v) w->set_value(*v);
        return widget_result<terminal_widget_ptr>::success(w);
    }

    if (tag == "dropdown") {
        auto w = std::make_shared<terminal_dropdown>();
        detail::apply_common(w.get(), node);
        w->set_options(detail::parse_items(node));
        if (auto v = node.attr_int("selected"); v) w->set_selected_index(*v);
        if (auto v = node.attr("text"); v && w->selected_text().empty()) w->set_text(*v);
        return widget_result<terminal_widget_ptr>::success(w);
    }

    if (tag == "text-input") {
        auto w = std::make_shared<terminal_text_input>();
        detail::apply_common(w.get(), node);
        if (auto v = node.attr("value"); v) w->set_value(*v);
        if (auto v = node.attr("placeholder"); v) w->set_placeholder(*v);
        if (auto v = node.attr_bool("password"); v) w->set_password_mode(*v);
        if (auto v = node.attr("text"); v && w->value().empty()) w->set_value(*v);
        return widget_result<terminal_widget_ptr>::success(w);
    }

    if (tag == "list-view") {
        auto w = std::make_shared<terminal_list_view>();
        detail::apply_common(w.get(), node);
        auto items = detail::parse_items(node);
        std::vector<list_view_item> lv_items;
        int id = 1;
        for (const auto& text : items)
            lv_items.emplace_back(id++, text);
        w->add_items(lv_items);
        return widget_result<terminal_widget_ptr>::success(w);
    }

    if (tag == "tree-view") {
        auto w = std::make_shared<terminal_tree_view>();
        detail::apply_common(w.get(), node);
        // 支持嵌套 <item> 结构 -> 扁平 tree_view_node（parent_id 关联）
        std::vector<tree_view_node> nodes;
        int next_id = 1;
        std::function<int(const widget_node&, int)> add_children =
            [&](const widget_node& n, int parent_id) -> int {
            int my_id = next_id++;
            nodes.push_back(tree_view_node{});
            auto& tvn = nodes.back();
            tvn.id = my_id;
            tvn.parent_id = parent_id;
            tvn.text = n.attr("text").value_or(n.text);
            for (const auto& c : n.children) {
                if (!c) continue;
                if (c->tag == "item" || c->tag == "node") {
                    add_children(*c, my_id);
                }
            }
            return my_id;
        };
        for (const auto& c : node.children) {
            if (!c) continue;
            if (c->tag == "item" || c->tag == "node") {
                add_children(*c, -1);
            }
        }
        w->add_nodes(nodes);
        return widget_result<terminal_widget_ptr>::success(w);
    }

    if (tag == "tooltip") {
        auto w = std::make_shared<terminal::Tooltip>();
        detail::apply_common(w.get(), node);
        if (!node.text.empty()) w->set_text(node.text);
        if (auto v = node.attr("text"); v) w->set_text(*v);
        if (auto v = node.attr_int("tooltip-delay"); v) w->set_delay_ms(*v);
        if (auto ww = node.attr_int("window-width"); ww) {
            const int wh = node.attr_int("window-height").value_or(24);
            w->set_window_bounds(rect{0, 0, *ww, wh});
        }
        return widget_result<terminal_widget_ptr>::success(w);
    }

    if (tag == "status-bar") {
        auto w = std::make_shared<terminal_status_bar>();
        detail::apply_common(w.get(), node);
        if (auto v = node.attr("text"); v) w->set_text(*v);
        if (node.text.empty() == false && w->get_text().empty()) w->set_text(node.text);
        return widget_result<terminal_widget_ptr>::success(w);
    }

    // 容器类
    if (tag == "panel" || tag == "container" || tag == "window" || tag == "terminal" ||
        tag == "split-panel") {
        auto w = std::make_shared<terminal_panel>();
        detail::apply_common(w.get(), node);
        if (auto v = node.attr("title"); v) w->set_title(*v);
        else if (auto v = node.attr("text"); v) w->set_title(*v);
        if (node.text.empty() == false && w->get_text().empty()) w->set_text(node.text);
        if (auto v = node.attr("layout"); v) {
            if (*v == "vertical") w->set_layout(terminal_panel::layout_mode::vertical);
            else if (*v == "horizontal") w->set_layout(terminal_panel::layout_mode::horizontal);
        }
        if (auto v = node.attr_bool("border"); v) w->set_show_border(*v);
        if (auto v = node.attr("border-style"); v) {
            if (*v == "single") w->set_border_style(border_style::single);
            else if (*v == "double") w->set_border_style(border_style::double_line);
            else if (*v == "rounded") w->set_border_style(border_style::rounded);
            else if (*v == "thick") w->set_border_style(border_style::thick);
            else if (*v == "ascii") w->set_border_style(border_style::ascii);
        }
        return widget_result<terminal_widget_ptr>::success(w);
    }

    return widget_result<terminal_widget_ptr>::failure(
        widget_error::parse_failed, "终端 UI 未知标签: " + tag);
}

/// @brief 递归装配子控件到容器
inline widget_result<void> attach_children(terminal_widget* parent, const widget_node& node) {
    if (!parent) return widget_result<void>::failure(widget_error::invalid_hierarchy, "空容器");
    for (const auto& child : node.children) {
        if (!child || child->tag.empty()) continue;
        auto built = build_widget(*child);
        if (!built.ok()) {
            return widget_result<void>::failure(built.error(), built.message());
        }
        auto child_widget = built.value();
        // 文本节点（内联文本）已并入节点 text，这里仅处理元素
        parent->add_child(child_widget);

        // 容器类型递归装配
        if (child->tag == "panel" || child->tag == "container" ||
            child->tag == "window" || child->tag == "terminal" ||
            child->tag == "split-panel") {
            auto r = attach_children(child_widget.get(), *child);
            if (!r.ok()) return r;
        }
    }
    return widget_result<void>::success();
}

// =============================================================================
// 公开接口
// =============================================================================

/// @brief 从统一控件树构建终端控件文档
/// @param tree            统一控件树
/// @param override_target 显式目标（终端解析入口：无论文本写为 window 还是
///                        terminal，均构建为终端 UI；auto_ 表示不覆盖）
inline widget_result<terminal_document> build_document(const widget_tree& tree,
                                                       ui_target override_target = ui_target::auto_) {
    (void)override_target;

    auto root = tree.root();
    if (!root) {
        return widget_result<terminal_document>::failure(
            widget_error::invalid_hierarchy, "控件树缺少根节点");
    }

    // 根节点 target 属性（window 布局 -> 终端解析）不参与控件构建，先移除
    auto doc_root = std::make_shared<widget_node>(*root);
    doc_root->attrs.erase("target");

    // 主题：支持根节点 theme="xxx"
    if (auto theme = root->attr("theme"); theme) {
        terminal_theme_manager::instance().set_theme_by_name(*theme);
    }

    auto built = build_widget(*doc_root);
    if (!built.ok()) {
        return widget_result<terminal_document>::failure(built.error(), built.message());
    }

    auto attach_result = attach_children(built.value().get(), *doc_root);
    if (!attach_result.ok()) {
        return widget_result<terminal_document>::failure(attach_result.error(), attach_result.message());
    }

    terminal_document doc;
    doc.root = built.value();
    doc.set_window_bounds(doc.width, doc.height);

    // 根尺寸：优先取 width/height 属性，否则取终端尺寸
    if (auto w = root->attr_int("width"); w) doc.width = *w;
    else doc.width = terminal_ui_manager::instance().get_terminal_width();
    if (auto h = root->attr_int("height"); h) doc.height = *h;
    else doc.height = terminal_ui_manager::instance().get_terminal_height();

    if (auto panel = std::dynamic_pointer_cast<terminal_panel>(doc.root)) {
        if (panel->get_bounds().is_empty()) {
            panel->set_bounds(0, 0, doc.width, doc.height);
        }
    }

    return widget_result<terminal_document>::success(std::move(doc));
}

/// @brief 从 HTML 控件文本加载终端控件文档
inline widget_result<terminal_document> load_terminal(std::string_view html_content,
                                                      ui_target override_target = ui_target::auto_) {
    auto parse_result = parse_html(html_content);
    if (!parse_result.ok()) {
        return widget_result<terminal_document>::failure(parse_result.error(), parse_result.message());
    }
    return build_document(parse_result.value(), override_target);
}

/// @brief 从文件加载终端控件文档
inline widget_result<terminal_document> load_terminal_file(const std::filesystem::path& path,
                                                           ui_target override_target = ui_target::auto_) {
    std::ifstream file(path, std::ios::in | std::ios::binary);
    if (!file.is_open()) {
        return widget_result<terminal_document>::failure(
            widget_error::parse_failed, "无法打开文件: " + path.string());
    }
    std::ostringstream oss;
    oss << file.rdbuf();
    return load_terminal(oss.str(), override_target);
}

} // namespace html
} // namespace terminal
} // namespace ui
