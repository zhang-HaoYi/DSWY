#pragma once

#include "../base.h"
#include "../../core/ui_renderer.h"
#include "../../core/ui_event.h"
#include "../../core/font_manager.h"
#include "../../theme.h"
#include <string>

namespace ui {
namespace control {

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

    void set_bg_color(const color& c) { bg_color_ = c; }
    void set_border_color(const color& c) { border_color_ = c; }
    void set_header_color(const color& c) { header_color_ = c; }
    void set_elevation(int e) { elevation_ = e; }
    void set_border_radius(int r) { border_radius_ = r; }

    rect get_content_rect() const {
        if (show_header_) {
            return rect(bounds_.x, bounds_.y + header_height_, bounds_.width, bounds_.height - header_height_);
        }
        return bounds_;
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

        // 面板主体（圆角+背景+边框）
        if (border_radius_ > 0) {
            renderer->draw_rounded_rect(bounds_, border_radius_, bg, border, 1);
        } else {
            renderer->draw_rect(bounds_, bg, border, 1);
        }

        // 标题栏
        if (show_header_ && !title_.empty()) {
            rect header_rect(bounds_.x, bounds_.y, bounds_.width, header_height_);
            if (border_radius_ > 0) {
                renderer->draw_rounded_rect(header_rect, border_radius_, header_bg, color::transparent(), 0);
            } else {
                renderer->draw_rect(header_rect, header_bg, color::transparent(), 0);
            }
            renderer->draw_text(title_, point(bounds_.x + 10, bounds_.y + 6),
                font_manager::instance().get_default_font(), pal.on_surface);
        }
    }

    bool handle_event(ui_event& e) override {
        if (!enabled_ || !visible_) return false;
        auto* m = e.mouse();
        return m && bounds_.contains(m->x, m->y);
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
    color bg_color_ = color::transparent();    // 运行时取 theme.surface
    color border_color_ = color::transparent(); // 运行时取 theme.outline
    color header_color_ = color::transparent(); // 运行时取 theme.surface_variant

    // 懒初始化获取主题色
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
    void set_split_position(int pos) { split_position_ = pos; }
    int get_split_position() const { return split_position_; }

    void set_first_panel_size(int size) { first_panel_size_ = size; }
    void set_second_panel_size(int size) { second_panel_size_ = size; }

    rect get_first_panel_rect() const {
        if (orientation_ == orientation::horizontal) {
            return rect(bounds_.x, bounds_.y, split_position_ - splitter_width_ / 2, bounds_.height);
        } else {
            return rect(bounds_.x, bounds_.y, bounds_.width, split_position_ - splitter_width_ / 2);
        }
    }

    rect get_second_panel_rect() const {
        if (orientation_ == orientation::horizontal) {
            return rect(bounds_.x + split_position_ + splitter_width_ / 2, bounds_.y,
                       bounds_.width - split_position_ - splitter_width_ / 2, bounds_.height);
        } else {
            return rect(bounds_.x, bounds_.y + split_position_ + splitter_width_ / 2,
                       bounds_.width, bounds_.height - split_position_ - splitter_width_ / 2);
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

private:
    orientation orientation_ = orientation::horizontal;
    int split_position_ = 200;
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
