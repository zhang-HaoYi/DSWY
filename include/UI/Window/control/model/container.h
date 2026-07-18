#pragma once

// 容器控件
// 通用子控件容器，无标题栏（区别于 panel），支持子控件管理、滚动裁剪

#include "../base.h"
#include "layout.h"
#include "../../utils/color.h"
#include "../../core/font_manager.h"
#include "../../core/style.h"
#include <vector>
#include <algorithm>
#include <memory>

namespace ui {
namespace control {

class model;  // 前向声明

// 容器样式结构体
struct container_style : public style {
    color fill_color = color::transparent();  // 默认取 theme.palette.surface

    void apply_container_theme() {
        auto& pal = theme_manager::get().palette();
        if (fill_color.a == 0) fill_color = pal.surface;
        if (bg_color.a == 0) bg_color = color::transparent();  // 使用 bg_color（继承自 style）
        if (border_color.a == 0) border_color = pal.outline_variant;
        border_radius = theme_manager::get().metrics().border_radius_sm;
    }
};

class container : public control_base {
public:
    static constexpr control_type get_static_type() {
        return control_type::container;
    }

    static control_base* create() { return new container(); }

    container() = default;

    ~container() override {
        // children 由场景管理，不在此释放
    }

    control_type get_type() const override {
        return control_type::container;
    }

    // ===== 子控件管理 =====
    void add_child(control_base* child) {
        if (!child) return;
        children_.push_back(child);
        // set_parent 方法暂未实现，子控件通过 children_ 列表管理
    }

    /// @brief 接管子控件 model 的所有权，确保子控件生命周期受容器管理
    void adopt_child_model(std::unique_ptr<model> child_model) {
        if (child_model && child_model->get_control()) {
            child_models_.push_back(std::move(child_model));
        }
    }

    void remove_child(control_base* child) {
        auto it = std::find(children_.begin(), children_.end(), child);
        if (it != children_.end()) {
            children_.erase(it);
        }
    }

    void clear_children() {
        children_.clear();
    }

    const std::vector<control_base*>& children() const override {
        return children_;
    }

    std::vector<control_base*>& children() {
        return children_;
    }

    size_t child_count() const { return children_.size(); }

    // ===== 滚动 =====
    void set_scroll_offset(int x, int y) {
        scroll_x_ = x;
        scroll_y_ = y;
        clamp_scroll();
    }

    int scroll_x() const { return scroll_x_; }
    int scroll_y() const { return scroll_y_; }

    void set_scrollable(bool s) { scrollable_ = s; }
    bool is_scrollable() const { return scrollable_; }

    // ===== 样式设置 =====
    void set_style(const container_style& s) { style_ = s; }
    const container_style& get_style() const { return style_; }
    container_style& get_style() { return style_; }

    // HTML / Mixin 兼容：背景色映射到容器填充色
    void set_background_color(const color& c) override { style_.fill_color = c; }
    color get_background_color() const override { return style_.fill_color; }
    void set_border_color(const color& c) override { style_.border_color = c; }
    color get_border_color() const override { return style_.border_color; }
    void set_border_width(int w) override { style_.border_width = w; }
    int get_border_width() const override { return style_.border_width; }

    // ===== 子控件坐标转换 =====
    void to_child(control_base* child, int* x, int* y) const {
        if (x) *x = (*x) - child->get_bounds().x + scroll_x_;
        if (y) *y = (*y) - child->get_bounds().y + scroll_y_;
    }

    // ===== 布局 =====
    /// 返回内容区边界（子控件可用区域），默认等于 bounds_
    virtual rect get_content_rect() const {
        return bounds_;
    }

    /// 通知所有子控件可用空间变化，触发布局重算
    void layout_children(int depth = 0) {
        if (depth > 32) return;  // 防止无限递归
        rect content = get_content_rect();
        for (auto* child : children_) {
            if (!child) continue;
            child->on_parent_resize(content);
            // 递归传播：如果子控件也是容器，继续向下传播
            if (child->get_type() == control_type::container) {
                static_cast<container*>(child)->layout_children(depth + 1);
            }
        }
    }

    // ===== 子控件迭代（仅遍历，不修改事件处理） =====
    // 由场景负责将事件派发给子控件

    // ===== 渲染 =====
    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer) return;

        style_.apply_container_theme();

        // 绘制容器背景
        if (style_.fill_color.a > 0) {
            renderer->draw_rounded_rect(bounds_, style_.border_radius, style_.fill_color,
                                        style_.border_color, style_.border_width > 0 ? 1 : 0);
        }

        // 裁剪子控件渲染区域
        renderer->push_scissor(bounds_);

        // 渲染子控件
        for (auto* child : children_) {
            if (!child || !child->is_visible()) continue;

            // 调整子控件位置（滚动偏移）
            rect child_bounds = child->get_bounds();
            child_bounds.x -= scroll_x_;
            child_bounds.y -= scroll_y_;
            child->set_bounds(child_bounds);

            // 跳过完全在可见区域外的子控件（优化）
            if (child_bounds.x + child_bounds.width < bounds_.x ||
                child_bounds.x > bounds_.x + bounds_.width ||
                child_bounds.y + child_bounds.height < bounds_.y ||
                child_bounds.y > bounds_.y + bounds_.height) {
                continue;
            }

            child->render(renderer);
        }

        renderer->pop_scissor();
    }

    // ===== 事件处理 =====
    bool on_mouse_down(ui_event& e) override {
        if (!enabled_ || !visible_) return false;
        auto* m = e.mouse();
        if (!m) return false;
        if (!hit_test(m->x, m->y)) return false;

        // 先尝试派发给子控件
        for (auto it = children_.rbegin(); it != children_.rend(); ++it) {
            auto* child = *it;
            if (!child || !child->is_enabled() || !child->is_visible()) continue;
            // 调整事件坐标到子控件空间
            rect cb = child->get_bounds();
            if (m->x >= cb.x && m->x <= cb.x + cb.width &&
                m->y >= cb.y && m->y <= cb.y + cb.height) {
                if (child->on_mouse_down(e)) return true;
            }
        }

        state_ = control_state::pressed;
        return true;
    }

    bool on_mouse_up(ui_event& e) override {
        if (!enabled_ || !visible_) return false;
        auto* m = e.mouse();
        if (!m) return false;

        // 先尝试派发给子控件
        for (auto it = children_.rbegin(); it != children_.rend(); ++it) {
            auto* child = *it;
            if (!child || !child->is_enabled() || !child->is_visible()) continue;
            rect cb = child->get_bounds();
            if (m->x >= cb.x && m->x <= cb.x + cb.width &&
                m->y >= cb.y && m->y <= cb.y + cb.height) {
                if (child->on_mouse_up(e)) return true;
            }
        }

        if (state_ == control_state::pressed) {
            state_ = control_state::hovered;
            return true;
        }
        return false;
    }

    bool on_mouse_move(ui_event& e) override {
        if (!enabled_ || !visible_) return false;
        auto* m = e.mouse();
        if (!m) return false;

        for (auto it = children_.rbegin(); it != children_.rend(); ++it) {
            auto* child = *it;
            if (!child || !child->is_enabled() || !child->is_visible()) continue;
            rect cb = child->get_bounds();
            if (m->x >= cb.x && m->x <= cb.x + cb.width &&
                m->y >= cb.y && m->y <= cb.y + cb.height) {
                if (child->on_mouse_move(e)) return true;
            }
        }
        return false;
    }

    bool on_mouse_enter() override {
        if (!enabled_ || !visible_) return false;
        if (state_ != control_state::pressed) state_ = control_state::hovered;
        return true;
    }

    bool on_mouse_leave() override {
        if (!enabled_ || !visible_) return false;
        if (state_ != control_state::pressed) state_ = control_state::normal;
        return true;
    }

protected:
    void clamp_scroll() {
        scroll_x_ = std::max(0, scroll_x_);
        scroll_y_ = std::max(0, scroll_y_);
    }

    std::vector<control_base*> children_;
    std::vector<std::unique_ptr<model>> child_models_;
    int scroll_x_ = 0;
    int scroll_y_ = 0;
    bool scrollable_ = false;
    container_style style_;
};

} // namespace control
} // namespace ui
