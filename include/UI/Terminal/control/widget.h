#pragma once

/**
 * @file widget.h
 * @brief 终端 UI 统一控件基类与容器控件
 *
 * 对齐 Window UI 的 control_base 设计，为终端 HTML 解析提供统一的控件抽象：
 *   - terminal_widget：属性（name/text/bounds/visible/enabled/focused）+ 行为
 *     （update 动画推进 / render 绘制 / handle_key 按键），并持有子控件；
 *   - terminal_panel：带可选边框与标题的容器，递归渲染子控件。
 *
 * 颜色从 terminal_theme_manager 全局主题解析，支持运行时切换主题，
 * 与 Window UI 的 theme_manager 使用方式一致。
 */

#include "../types.h"
#include "../canvas.h"
#include "../theme.h"
#include "../animation.h"
#include "../primitives.h"
#include "../text_utils.h"
#include <string>
#include <vector>
#include <memory>
#include <functional>

namespace ui {
namespace terminal {

class terminal_widget;

using terminal_widget_ptr = std::shared_ptr<terminal_widget>;

/// @brief 终端控件统一基类
class terminal_widget : public std::enable_shared_from_this<terminal_widget> {
public:
    virtual ~terminal_widget() = default;

    // ---- 属性 ----

    void set_name(const std::string& n) { name_ = n; }
    const std::string& get_name() const { return name_; }

    virtual void set_text(const std::string& t) { text_ = t; }
    virtual const std::string& get_text() const { return text_; }

    void set_bounds(const rect& r) { bounds_ = r; }
    void set_bounds(int x, int y, int w, int h) { bounds_ = rect{x, y, w, h}; }
    const rect& get_bounds() const { return bounds_; }

    void set_visible(bool v) { visible_ = v; }
    bool is_visible() const { return visible_; }

    void set_enabled(bool e) { enabled_ = e; }
    bool is_enabled() const { return enabled_; }

    void set_focused(bool f) { focused_ = f; }
    bool is_focused() const { return focused_; }

    void set_theme_override(const terminal_palette* p) { palette_ = p; }

    /// @brief 获取控件使用的主题调色板（优先覆盖值，否则用全局主题）
    const terminal_palette& palette() const {
        return palette_ ? *palette_ : terminal_theme_manager::instance().palette();
    }

    // ---- 行为 ----

    /// @brief 帧更新：推进动画等
    virtual void update(int delta_ms) { (void)delta_ms; }

    /// @brief 渲染到画布（在 bounds_ 内绘制）
    virtual void render(canvas& cvs) = 0;

    /// @brief 按键处理
    /// @return true 表示消费了该按键
    virtual bool handle_key(int key) { (void)key; return false; }

    // ---- 子控件 ----

    void add_child(const terminal_widget_ptr& child) {
        if (child) children_.push_back(child);
    }

    const std::vector<terminal_widget_ptr>& children() const { return children_; }
    std::vector<terminal_widget_ptr>& children() { return children_; }

    /// @brief 深度优先查找（按 name）
    terminal_widget* find_by_name(const std::string& name) const {
        if (name_ == name) return const_cast<terminal_widget*>(this);
        for (const auto& c : children_)
            if (c)
                if (auto* r = c->find_by_name(name))
                    return r;
        return nullptr;
    }

    /// @brief 深度优先遍历（含自身）
    void for_each(const std::function<void(terminal_widget&)>& fn) {
        if (fn) fn(*this);
        for (const auto& c : children_)
            if (c) c->for_each(fn);
    }

    /// @brief 查找子树中当前获得焦点的控件
    terminal_widget* focused_widget() {
        if (focused_) return this;
        for (const auto& c : children_)
            if (c)
                if (auto* r = c->focused_widget())
                    return r;
        return nullptr;
    }

    /// @brief 收集所有可聚焦控件（深度优先顺序），用于 Tab 导航
    void collect_focusable(std::vector<terminal_widget*>& out) {
        if (focusable()) out.push_back(this);
        for (const auto& c : children_)
            if (c) c->collect_focusable(out);
    }

    /// @brief 是否可获得焦点
    virtual bool focusable() const { return false; }

private:
    std::string name_;
    std::string text_;
    rect bounds_;
    bool visible_ = true;
    bool enabled_ = true;
    bool focused_ = false;
    const terminal_palette* palette_ = nullptr;
    std::vector<terminal_widget_ptr> children_;
};

// =============================================================================
// 容器控件：terminal_panel
// =============================================================================

/// @brief 面板/容器：可选边框与标题，递归渲染子控件
class terminal_panel : public terminal_widget {
public:
    enum class layout_mode { absolute, vertical, horizontal };

    terminal_panel() = default;
    explicit terminal_panel(const rect& r) { set_bounds(r); }

    void set_title(const std::string& t) { title_ = t; set_text(t); }
    const std::string& title() const { return title_; }

    void set_border_style(border_style b) { border_style_ = b; }
    border_style get_border_style() const { return border_style_; }

    void set_show_border(bool b) { show_border_ = b; }
    bool show_border() const { return show_border_; }

    void set_layout(layout_mode m) { layout_ = m; }
    layout_mode layout() const { return layout_; }

    /// @brief 内容区（扣除边框）
    rect content_rect() const {
        if (!show_border_ || border_style_ == border_style::none)
            return get_bounds();
        const rect& b = get_bounds();
        return rect{b.x + 1, b.y + 1, (std::max)(0, b.width - 2), (std::max)(0, b.height - 2)};
    }

    void update(int delta_ms) override {
        for (auto& c : children())
            if (c) c->update(delta_ms);
    }

    void render(canvas& cvs) override {
        if (!is_visible()) return;
        const auto& pal = palette();
        const rect& b = get_bounds();
        if (b.is_empty()) return;

        if (show_border_ && border_style_ != border_style::none) {
            if (!title_.empty())
                primitives::draw_titled_border(cvs, b, title_, border_style_,
                                               pal.border, pal.bg, pal.title, pal.bg);
            else
                cvs.draw_border(b, border_style_, pal.border, pal.bg);
        }

        // 按布局模式渲染子控件
        if (layout_ == layout_mode::vertical || layout_ == layout_mode::horizontal) {
            render_linear_layout(cvs);
        } else {
            render_absolute_children(cvs);
        }
    }

    bool focusable() const override { return false; }

private:
    std::string title_;
    border_style border_style_ = border_style::rounded;
    bool show_border_ = true;
    layout_mode layout_ = layout_mode::absolute;

    void render_absolute_children(canvas& cvs) const {
        for (const auto& c : children())
            if (c && c->is_visible()) c->render(cvs);
    }

    void render_linear_layout(canvas& cvs) {
        const rect& content = content_rect();
        if (content.is_empty()) return;
        // 将显式未设置 bounds 的子控件按线性布局分配
        int cursor = (layout_ == layout_mode::vertical) ? content.y : content.x;
        for (const auto& c : children()) {
            if (!c || !c->is_visible()) continue;
            rect cb = c->get_bounds();
            if (layout_ == layout_mode::vertical) {
                if (cb.height <= 0) cb.height = 1;
                cb.x = content.x;
                cb.width = content.width;
                cb.y = cursor;
                cursor += cb.height;
            } else {
                if (cb.width <= 0) cb.width = 1;
                cb.y = content.y;
                cb.height = content.height;
                cb.x = cursor;
                cursor += cb.width;
            }
            c->set_bounds(cb);
            c->render(cvs);
        }
    }
};

} // namespace terminal
} // namespace ui
