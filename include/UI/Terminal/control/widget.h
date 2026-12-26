#pragma once

/**
 * @file widget.h
 * @brief 终端 UI 统一控件基类与容器控件（Mixin 组合 + CRTP）
 *
 * 与 Window UI 的 control_base 架构对齐：terminal_widget 采用 Mixin 组合模式，
 * 职责拆分（对齐 Window control/mixin/）：
 *   - property_mixin：基础属性（文本/名称/位置/尺寸/可见/启用/焦点）
 *   - style_mixin：样式管理（背景色/文本色/边框）
 *   - layout_mixin：布局响应（stretch_mode/anchor/on_parent_resize）
 *   - event_handler：按键与鼠标处理、悬浮态
 *   - hierarchy_mixin：层级结构（子控件管理）
 *   - animation_mixin：帧驱动动画
 *
 * 属性 API 命名与 Window 对齐（set_text/get_text、set_position/get_x/get_y、
 * set_size/get_width/get_height、set_bounds/get_bounds、set_visible/is_visible、
 * set_enabled/is_enabled、set_focused/is_focused），便于跨端控件迁移与统一认知。
 *
 * 渲染后端仍各自独立：终端 render(canvas&) 面向字符格画布，与窗口像素渲染异构。
 */

#include "../types.h"
#include "../canvas.h"
#include "../theme.h"
#include "../animation.h"
#include "../primitives.h"
#include "../text_utils.h"
#include "../../Widget/text_policy.h"
#include "mixin/mixin_entry.h"
#include <string>
#include <vector>
#include <memory>
#include <functional>

namespace ui {
namespace terminal {

class terminal_widget;

using terminal_widget_ptr = std::shared_ptr<terminal_widget>;

/// @brief 终端控件统一基类（Mixin 组合 + CRTP，对齐 Window control_base）
class terminal_widget
    : public mixin::property_mixin<terminal_widget>,   // 基础属性
      public mixin::style_mixin<terminal_widget>,      // 样式管理
      public mixin::layout_mixin<terminal_widget>,     // 布局响应
      public mixin::event_handler<terminal_widget>,    // 按键处理
      public mixin::hierarchy_mixin<terminal_widget>,  // 层级结构
      public mixin::animation_mixin<terminal_widget>,  // 动画系统
      public std::enable_shared_from_this<terminal_widget> {

public:
    virtual ~terminal_widget() = default;

    // ===== 行为（核心接口） =====

    /// @brief 帧更新：推进动画（具体控件可重写并调用基类）
    virtual void update(int delta_ms) {
        mixin::animation_mixin<terminal_widget>::update(delta_ms);
    }

    /// @brief 渲染到画布（在 bounds_ 内绘制，字符格后端）
    virtual void render(canvas& cvs) = 0;

    /// @brief 按键处理入口
    /// @return true 表示消费了该按键
    virtual bool handle_key(int key) {
        return mixin::event_handler<terminal_widget>::handle_key(key);
    }

    /// @brief 统一鼠标入口：先命中自身，再按子控件自身绝对矩形逆序分发
    /// @param mouse 屏幕字符格坐标的鼠标事件
    /// @param bounds 控件绘制矩形（绝对坐标，与 render 的 get_bounds() 同坐标系）
    /// @return true 表示自身或子控件消费了该事件
    virtual bool handle_mouse(const terminal_mouse_event& mouse, const rect& bounds) {
        if (mouse.type == terminal_mouse_event::kind::move && !bounds.contains(mouse.x, mouse.y)) {
            set_hovered(false);
            for (const auto& c : children_) {
                if (c) c->handle_mouse(mouse, c->get_bounds());
            }
            return false;
        }
        if (!is_enabled() || !is_visible() || !bounds.contains(mouse.x, mouse.y)) {
            set_hovered(false);
            return false;
        }
        if (mouse.type == terminal_mouse_event::kind::move) {
            set_hovered(true);
            clear_children_hover();
        }
        if (mixin::event_handler<terminal_widget>::handle_mouse(mouse, bounds)) {
            return true;
        }
        for (auto it = children_.rbegin(); it != children_.rend(); ++it) {
            if (*it && (*it)->is_visible() &&
                (*it)->handle_mouse(mouse, (*it)->get_bounds())) {
                return true;
            }
        }
        return mouse.type == terminal_mouse_event::kind::move;
    }

    void set_hovered(bool hovered) override {
        mixin::event_handler<terminal_widget>::set_hovered(hovered);
    }

    // ===== 焦点管理（对齐 Window） =====
    virtual bool is_focusable() const { return false; }

    // ===== 通用省略号与悬浮气泡属性（与 Window 侧对称） =====
    void set_text_policy(const ui::widget::TextPolicy& policy) { text_policy_ = policy; }
    const ui::widget::TextPolicy& get_text_policy() const { return text_policy_; }
    void set_tooltip_text(const std::string& text) { tooltip_text_ = text; }
    const std::string& get_tooltip_text() const { return tooltip_text_; }
    void set_tooltip_enabled(bool enabled) { text_policy_.tooltip_enabled = enabled; }
    bool get_tooltip_enabled() const { return text_policy_.tooltip_enabled; }
    void set_tooltip_delay_ms(int delay_ms) {
        text_policy_.tooltip_delay_ms = (std::max)(0, delay_ms);
    }
    int get_tooltip_delay_ms() const { return text_policy_.tooltip_delay_ms; }
    void set_ellipsis_enabled(bool enabled) { text_policy_.ellipsis_enabled = enabled; }
    bool get_ellipsis_enabled() const { return text_policy_.ellipsis_enabled; }
    void set_ellipsis_text(const std::string& text) { text_policy_.ellipsis_text = text; }
    const std::string& get_ellipsis_text() const { return text_policy_.ellipsis_text; }

    virtual bool is_text_truncated() const { return false; }

    std::string effective_tooltip_text() const {
        if (!get_tooltip_enabled()) return std::string();
        if (!tooltip_text_.empty()) return tooltip_text_;
        if (is_text_truncated()) return get_text();
        return std::string();
    }

    // ===== 层级 / 遍历 / 查找 =====

    /// @brief 子控件列表（真实持有，避免 hierarchy_mixin 的 static-empty 占位）
    std::vector<terminal_widget_ptr>& children() override { return children_; }
    const std::vector<terminal_widget_ptr>& children() const override { return children_; }

    void add_child(const terminal_widget_ptr& child) {
        if (child) children_.push_back(child);
    }

    /// @brief 深度优先查找（按 name）
    terminal_widget* find_by_name(const std::string& name) const {
        if (get_name() == name) return const_cast<terminal_widget*>(this);
        for (const auto& c : children())
            if (c)
                if (auto* r = c->find_by_name(name))
                    return r;
        return nullptr;
    }

    /// @brief 深度优先遍历（含自身）
    void for_each(const std::function<void(terminal_widget&)>& fn) {
        if (fn) fn(*this);
        for (const auto& c : children())
            if (c) c->for_each(fn);
    }

    /// @brief 查找子树中当前获得焦点的控件
    terminal_widget* focused_widget() {
        if (is_focused()) return this;
        for (const auto& c : children())
            if (c)
                if (auto* r = c->focused_widget())
                    return r;
        return nullptr;
    }

    /// @brief 收集所有可聚焦控件（深度优先顺序），用于 Tab 导航
    void collect_focusable(std::vector<terminal_widget*>& out) {
        if (is_focusable()) out.push_back(this);
        for (const auto& c : children())
            if (c) c->collect_focusable(out);
    }

    // ===== 终端专属：主题 =====

    void set_theme_override(const terminal_palette* p) { palette_ = p; }

    /// @brief 获取控件使用的主题调色板（优先覆盖值，否则用全局主题）
    const terminal_palette& palette() const {
        return palette_ ? *palette_ : terminal_theme_manager::instance().palette();
    }

private:
    /// @brief 清除子树悬浮态（move 分发前调用，避免消费即停漏清兄弟）
    void clear_children_hover() {
        for (const auto& c : children_) {
            if (!c) continue;
            c->set_hovered(false);
            c->clear_children_hover();
        }
    }

    const terminal_palette* palette_ = nullptr;
    ui::widget::TextPolicy text_policy_;
    std::string tooltip_text_;
    std::vector<terminal_widget_ptr> children_;   // 真实子控件列表（所有控件共享此基类持有）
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
        terminal_widget::update(delta_ms);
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
