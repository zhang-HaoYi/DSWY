#pragma once

#include "../base.h"
#include "../model.h"   // 完整定义，unique_ptr 析构需要
#include "../../core/ui_renderer.h"
#include "../../core/ui_event.h"
#include "../../core/font_manager.h"
#include "../../theme.h"
#include <string>
#include <memory>

namespace ui {
namespace control {

// class model;  // 已通过 model.h 完整定义

class panel : public control_base {
public:
    static constexpr control_type get_static_type() {
        return control_type::panel;
    }
    
    static control_base* create() { return new panel(); }

    panel() {
        bounds_ = rect(0, 0, 200, 300);
    }

    control_type get_type() const override {
        return control_type::panel;
    }

    void set_title(const std::string& title) { title_ = title; }
    const std::string& get_title() const { return title_; }

    // API 一致性：set_text/get_text 转发到 title
    void set_text(const std::string& text) override { set_title(text); }
    const std::string& get_text() const override { return get_title(); }

    void set_show_header(bool show) { show_header_ = show; }
    bool get_show_header() const { return show_header_; }

    void set_header_height(int height) { header_height_ = height; }
    int get_header_height() const { return header_height_; }

    // HTML / Mixin 兼容：样式属性映射到面板私有成员
    void set_background_color(const color& c) override { bg_color_ = c; }
    color get_background_color() const override { return bg_color_; }
    void set_border_color(const color& c) override { border_color_ = c; }
    color get_border_color() const override { return border_color_; }
    void set_border_width(int w) override { border_width_ = w; }
    int get_border_width() const override { return border_width_; }
    void set_header_color(const color& c) { header_color_ = c; }
    void set_elevation(int e) { elevation_ = e; }
    void set_border_radius(int r) { border_radius_ = r; }
    void set_text_color(const color& /*c*/) override { /* 面板无标题文字颜色覆盖 */ }
    color get_text_color() const override { return color::transparent(); }

    rect get_content_rect() const {
        if (show_header_ && !collapsed_) {
            return rect(bounds_.x, bounds_.y + header_height_, bounds_.width, bounds_.height - header_height_);
        }
        if (collapsed_) {
            return rect(bounds_.x, bounds_.y, bounds_.width, header_height_);
        }
        return bounds_;
    }

    // ===== 子控件管理 =====
    void add_child(control_base* child) {
        if (!child) return;
        children_.push_back(child);
    }

    /// @brief 接管子控件 model 的所有权，确保子控件生命周期受面板管理
    void adopt_child_model(std::unique_ptr<model> child_model) {
        if (child_model && child_model->get_control()) {
            child_models_.push_back(std::move(child_model));
        }
    }

    void remove_child(control_base* child) {
        children_.erase(
            std::remove(children_.begin(), children_.end(), child),
            children_.end());
    }

    void clear_children() {
        children_.clear();
    }

    const std::vector<control_base*>& children() const override {
        return children_;
    }

    size_t child_count() const {
        return children_.size();
    }

    // ===== 折叠功能 =====
    void set_collapsible(bool enabled) { collapsible_ = enabled; }
    bool is_collapsible() const { return collapsible_; }

    void set_collapsed(bool collapsed) {
        if (collapsible_ && collapsed_ != collapsed) {
            collapsed_ = collapsed;
            if (on_collapse_changed_) on_collapse_changed_(collapsed_);
        }
    }

    bool is_collapsed() const { return collapsed_; }
    bool is_expanded() const { return !collapsed_; }

    void toggle_collapsed() {
        if (collapsible_) {
            set_collapsed(!collapsed_);
        }
    }

    void set_on_collapse_changed(std::function<void(bool)> callback) {
        on_collapse_changed_ = std::move(callback);
    }

    /// 面板 resize 后，将内容区变化传播给子控件
    void on_parent_resize(const rect& available) override {
        control_base::on_parent_resize(available);
        // 面板自身被 resize 后，通知子控件使用新的内容区
        rect content = get_content_rect();
        for (auto* child : children_) {
            if (!child) continue;
            child->on_parent_resize(content);
        }
    }

    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer) return;

        auto& pal = theme_manager::get().palette();
        color bg = effective_bg();
        color border = effective_border();
        color header_bg = effective_header();

        // 阴影（elevation 层级）
        if (elevation_ > 0) {
            renderer->draw_shadow(bounds_, elevation_, pal.shadow, 0, static_cast<int>(elevation_ * 0.5f));
        }

        if (collapsed_) {
            // 折叠模式：只渲染标题栏
            rect collapsed_rect(bounds_.x, bounds_.y, bounds_.width, header_height_);
            if (border_radius_ > 0) {
                renderer->draw_rounded_rect(collapsed_rect, border_radius_, header_bg, border, border_width_);
            } else {
                renderer->draw_rect(collapsed_rect, header_bg, border, border_width_);
            }

            // 折叠指示器
            if (collapsible_) {
                std::string arrow = collapsed_ ? "\u25B6" : "\u25BC"; // ▶ / ▼
                renderer->draw_text(arrow,
                    point(bounds_.x + 6, bounds_.y + (header_height_ - 14) / 2),
                    font_manager::instance().get_default_font(), pal.on_surface_variant);
            }

            // 标题文字
            if (!title_.empty()) {
                int text_x = bounds_.x + (collapsible_ ? 24 : 10);
                renderer->draw_text(title_,
                    point(text_x, bounds_.y + (header_height_ - 14) / 2),
                    font_manager::instance().get_default_font(), pal.on_surface);
            }
            return;
        }

        // 正常模式：面板主体（圆角+背景+边框）
        if (border_radius_ > 0) {
            renderer->draw_rounded_rect(bounds_, border_radius_, bg, border, border_width_);
        } else {
            renderer->draw_rect(bounds_, bg, border, border_width_);
        }

        // 标题栏
        if (show_header_ && !title_.empty()) {
            rect header_rect(bounds_.x, bounds_.y, bounds_.width, header_height_);
            if (border_radius_ > 0) {
                renderer->draw_rounded_rect(header_rect, border_radius_, header_bg, color::transparent(), 0);
            } else {
                renderer->draw_rect(header_rect, header_bg, color::transparent(), 0);
            }

            // 折叠指示器
            int text_x = bounds_.x + 10;
            if (collapsible_) {
                std::string arrow = collapsed_ ? "\u25B6" : "\u25BC";
                renderer->draw_text(arrow,
                    point(bounds_.x + 6, bounds_.y + (header_height_ - 14) / 2),
                    font_manager::instance().get_default_font(), pal.on_surface_variant);
                text_x = bounds_.x + 24;
            }

            renderer->draw_text(title_,
                point(text_x, bounds_.y + (header_height_ - 14) / 2),
                font_manager::instance().get_default_font(), pal.on_surface);
        }

        // 渲染子控件
        if (!collapsed_) {
            rect content = get_content_rect();
            renderer->push_scissor(content);
            for (auto* child : children_) {
                if (child) child->render(renderer);
            }
            renderer->pop_scissor();
        }
    }

    bool handle_event(ui_event& e) override {
        if (!enabled_ || !visible_) return false;

        // 只处理标题栏点击（折叠/展开）
        if (e.type == ui_event_type::mouse_button_down) {
            auto* m = e.mouse();
            if (!m) return false;

            // 折叠指示器/标题栏点击 → 切换折叠
            if (collapsible_ && show_header_) {
                rect header_rect(bounds_.x, bounds_.y, bounds_.width, header_height_);
                if (header_rect.contains(m->x, m->y)) {
                    toggle_collapsed();
                    return true;  // 标题栏点击阻止事件传递
                }
            }
        }

        // 其他事件不阻止，让 scene 继续传递到其他控件
        // 注意：panel 作为容器，其子控件应该通过 scene 的控件列表管理
        return false;
    }

    void set_font(ui_font* font) {
        if (font) font_manager::instance().register_font("default", 16, font);
    }
    ui_font* get_font() const { return font_manager::instance().get_default_font(); }

private:
    std::string title_;
    bool show_header_ = true;
    int header_height_ = 28;
    int elevation_ = 0;
    int border_radius_ = 4;
    int border_width_ = 1;
    color bg_color_ = color::transparent();
    color border_color_ = color::transparent();
    color header_color_ = color::transparent();

    // 子控件（非拥有，control_base* 用于遍历）
    std::vector<control_base*> children_;
    // 子控件 model 所有权（由面板接管，防止加载时子控件悬空）
    std::vector<std::unique_ptr<model>> child_models_;

    // 折叠
    bool collapsible_ = false;
    bool collapsed_ = false;
    std::function<void(bool)> on_collapse_changed_;

    color effective_bg() const {
        return bg_color_.a > 0 ? bg_color_ : theme_manager::get().palette().surface;
    }
    color effective_border() const {
        return border_color_.a > 0 ? border_color_ : theme_manager::get().palette().outline;
    }
    color effective_header() const {
        return header_color_.a > 0 ? header_color_ : theme_manager::get().palette().surface_variant;
    }
};

class split_panel : public control_base {
public:
    enum class orientation {
        horizontal,
        vertical
    };

    static constexpr control_type get_static_type() {
        return control_type::split_panel;
    }
    
    static control_base* create() { return new split_panel(); }

    split_panel() {
        bounds_ = rect(0, 0, 400, 300);
    }

    control_type get_type() const override {
        return control_type::split_panel;
    }

    void set_orientation(orientation o) { orientation_ = o; }
    void set_split_position(int pos) { 
        split_position_ = pos; 
        split_ratio_ = 0.0f;  // 手动设置时清除比例
    }
    int get_split_position() const { 
        if (split_ratio_ > 0.0f) {
            // 比例模式：根据当前尺寸计算
            return static_cast<int>(bounds_.width * split_ratio_);
        }
        return split_position_; 
    }

    void set_split_ratio(float ratio) { split_ratio_ = std::clamp(ratio, 0.05f, 0.95f); }
    float get_split_ratio() const { return split_ratio_; }

    void set_first_panel_size(int size) { first_panel_size_ = size; }
    void set_second_panel_size(int size) { second_panel_size_ = size; }

    rect get_first_panel_rect() const {
        int pos = get_split_position();
        if (orientation_ == orientation::horizontal) {
            return rect(bounds_.x, bounds_.y, pos - splitter_width_ / 2, bounds_.height);
        } else {
            return rect(bounds_.x, bounds_.y, bounds_.width, pos - splitter_width_ / 2);
        }
    }

    rect get_second_panel_rect() const {
        int pos = get_split_position();
        if (orientation_ == orientation::horizontal) {
            return rect(bounds_.x + pos + splitter_width_ / 2, bounds_.y,
                       bounds_.width - pos - splitter_width_ / 2, bounds_.height);
        } else {
            return rect(bounds_.x, bounds_.y + pos + splitter_width_ / 2,
                       bounds_.width, bounds_.height - pos - splitter_width_ / 2);
        }
    }

    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer) return;

        auto& pal = theme_manager::get().palette();
        rect first_rect = get_first_panel_rect();
        rect second_rect = get_second_panel_rect();

        renderer->draw_rect(first_rect, pal.surface, pal.outline, 1);
        renderer->draw_rect(second_rect, pal.surface, pal.outline, 1);

        rect splitter_rect;
        if (orientation_ == orientation::horizontal) {
            splitter_rect = rect(bounds_.x + split_position_ - splitter_width_ / 2, bounds_.y, splitter_width_, bounds_.height);
        } else {
            splitter_rect = rect(bounds_.x, bounds_.y + split_position_ - splitter_width_ / 2, bounds_.width, splitter_width_);
        }
        renderer->draw_rect(splitter_rect, is_dragging_ ? pal.primary : pal.outline, color::transparent(), 0);
    }

    bool handle_event(ui_event& e) override {
        if (!enabled_ || !visible_) return false;

        auto* m = e.mouse();
        if (!m) return false;

        if (e.type == ui_event_type::mouse_button_down) {
            rect splitter_rect = get_splitter_rect();
            if (splitter_rect.contains(m->x, m->y)) {
                is_dragging_ = true;
                drag_start_pos_ = orientation_ == orientation::horizontal ? m->x : m->y;
                drag_start_split_ = split_position_;
                return true;
            }
        }

        if (e.type == ui_event_type::mouse_button_up) {
            is_dragging_ = false;
        }

        if (e.type == ui_event_type::mouse_motion && is_dragging_) {
            int current_pos = orientation_ == orientation::horizontal ? m->x : m->y;
            int delta = current_pos - drag_start_pos_;
            split_position_ = std::clamp(drag_start_split_ + delta, min_split_, max_split_);
            return true;
        }

        return bounds_.contains(m->x, m->y);
    }

    /// 比例模式下 resize 时自动重算 split_position
    void on_parent_resize(const rect& available) override {
        control_base::on_parent_resize(available);
        if (split_ratio_ > 0.0f) {
            // 比例保持：split_position 由 get_split_position() 动态计算
            // 无需显式更新，get_first/second_panel_rect 已使用 get_split_position()
        }
    }

private:
    orientation orientation_ = orientation::horizontal;
    int split_position_ = 200;
    float split_ratio_ = 0.0f;  // >0 时使用比例模式（resize 时自动重算）
    int splitter_width_ = 6;
    int min_split_ = 50;
    int max_split_ = 350;
    bool is_dragging_ = false;
    int drag_start_pos_ = 0;
    int drag_start_split_ = 0;
    int first_panel_size_ = 0;
    int second_panel_size_ = 0;

    rect get_splitter_rect() const {
        if (orientation_ == orientation::horizontal) {
            return rect(bounds_.x + split_position_ - splitter_width_ / 2, bounds_.y, splitter_width_, bounds_.height);
        } else {
            return rect(bounds_.x, bounds_.y + split_position_ - splitter_width_ / 2, bounds_.width, splitter_width_);
        }
    }
};

}
}
