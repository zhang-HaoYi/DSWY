#pragma once

// 复选框控件 - 重构版本
// 使用抽象渲染器接口，主题化颜色，S13 CSS-like 样式系统
// v1.0: 三态支持（unchecked/checked/partial），on_change 回调

#include "../base.h"
#include "layout.h"
#include "../../utils/color.h"
#include "../../core/font_manager.h"
#include "../../core/style.h"
#include "../../../../message/print.hpp"
#include <functional>
#include <string>

namespace ui {
namespace control {

// 复选框样式结构体（S13: 继承共享 style + 主题化）
struct checkbox_style : public style {
    // 复选框特有颜色
    color unchecked_bg = color::transparent();     // 默认取 theme.palette.surface
    color checked_bg = color::transparent();       // 默认取 theme.palette.primary
    color partial_bg = color::transparent();       // 默认取 theme.palette.primary_container
    color hover_bg = color::transparent();         // 默认取 theme.palette.surface_variant
    color check_mark_color = color::transparent(); // 默认取 theme.palette.on_primary
    color border_color_unchecked = color::transparent(); // 默认取 theme.palette.outline
    int box_size = 18;

    // 应用主题默认值
    void apply_checkbox_theme() {
        auto& pal = theme_manager::get().palette();
        if (unchecked_bg.a == 0)  unchecked_bg = pal.surface;
        if (checked_bg.a == 0)    checked_bg = pal.primary;
        if (partial_bg.a == 0)    partial_bg = pal.primary_container;
        if (hover_bg.a == 0)      hover_bg = pal.surface_variant;
        if (check_mark_color.a == 0) check_mark_color = pal.on_primary;
        if (border_color_unchecked.a == 0) border_color_unchecked = pal.outline;
        if (text_color.a == 0)    text_color = pal.on_surface;
        if (border_color.a == 0)  border_color = pal.outline;
        border_radius = theme_manager::get().metrics().border_radius_sm;
    }
};

class checkbox : public control_base {
public:
    static constexpr control_type get_static_type() {
        return control_type::checkbox;
    }

    static control_base* create() { return new checkbox(); }

    checkbox() = default;

    control_type get_type() const override {
        return control_type::checkbox;
    }

    // ===== 文本属性（标签） =====
    void set_text(const std::string& text) override {
        text_ = text;
    }

    const std::string& get_text() const override {
        return text_;
    }

    // ===== 选中状态管理 =====
    void set_checked(bool checked) {
        if (is_checked_ != checked) {
            is_checked_ = checked;
            is_partial_ = false;
            
            if (animation_enabled_) {
                // 重置动画状态
                check_progress_ = 0.0f;
                check_rotation_ = checked ? 0.0f : 90.0f;
            }
            
            if (on_change_handler_) on_change_handler_(is_checked_, is_partial_);
        }
    }

    bool is_checked() const { return is_checked_; }

    void set_partial(bool partial) {
        if (is_partial_ != partial) {
            is_partial_ = partial;
            is_checked_ = false;
            if (on_change_handler_) on_change_handler_(is_checked_, is_partial_);
        }
    }

    bool is_partial() const { return is_partial_; }

    void toggle() {
        if (is_partial_) {
            is_partial_ = false;
            is_checked_ = true;
        } else {
            is_checked_ = !is_checked_;
            is_partial_ = false;
        }
        if (on_change_handler_) on_change_handler_(is_checked_, is_partial_);
    }

    // ===== 状态变化回调 =====
    using change_handler = std::function<void(bool checked, bool partial)>;

    void on_change(change_handler handler) {
        on_change_handler_ = handler;
    }

    // ===== 样式设置 =====
    void set_style(const checkbox_style& s) { style_ = s; }
    const checkbox_style& get_style() const { return style_; }
    checkbox_style& get_style() { return style_; }

    // ===== 字体设置 =====
    void set_font_size(int size) { style_.font_size = size; }
    int get_font_size() const { return style_.font_size; }

    void set_font(ui_font* font) {
        if (font) font_manager::instance().register_font(style_.font_family, style_.font_size, font);
    }
    ui_font* get_font() const { return style_.get_effective_font(); }

    void set_font_family(const std::string& family) { style_.font_family = family; }
    const std::string& get_font_family() const { return style_.font_family; }

    // ===== 渲染（带动画） =====
    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer) return;

        style_.apply_checkbox_theme();
        
        // 更新动画状态
        update_animation();

        // 计算复选框方框位置
        int box_x = bounds_.x + 4;
        int box_y = bounds_.y + (bounds_.height - style_.box_size) / 2;
        rect box_rect(box_x, box_y, style_.box_size, style_.box_size);

        // 根据状态选择背景和边框颜色
        color bg;
        color border;

        if (is_partial_) {
            bg = style_.partial_bg;
            border = style_.border_color;
        } else if (is_checked_) {
            bg = style_.checked_bg;
            border = style_.checked_bg;
        } else {
            bg = style_.unchecked_bg;
            border = style_.border_color_unchecked;
        }

        // hover 状态覆盖
        if (state_ == control_state::hovered && !is_checked_ && !is_partial_) {
            bg = style_.hover_bg;
        }

        // 绘制方框（带圆角）
        renderer->draw_rounded_rect(box_rect, style_.border_radius, bg, border, 1);

        // 绘制勾选标记（带旋转动画）
        if (is_checked_ && check_progress_ > 0.01f) {
            // 计算勾号位置和大小
            int check_size = style_.box_size;
            int check_x = box_rect.x;
            int check_y = box_rect.y;
            
            // 应用旋转
            float rotation = check_rotation_ * 3.14159f / 180.0f;
            float cos_r = std::cos(rotation);
            float sin_r = std::sin(rotation);
            
            // 绘制勾号线条
            int m = check_size / 4;
            float points[3][2] = {
                {static_cast<float>(m), static_cast<float>(check_size / 2)},
                {static_cast<float>(check_size / 3), static_cast<float>(check_size - m)},
                {static_cast<float>(check_size - m), static_cast<float>(m)}
            };
            
            // 绘制勾号线条
            for (int i = 0; i < 2; ++i) {
                float x1 = points[i][0] + check_x;
                float y1 = points[i][1] + check_y;
                float x2 = points[i + 1][0] + check_x;
                float y2 = points[i + 1][1] + check_y;
                
                // 应用旋转
                float center_x = check_x + check_size / 2.0f;
                float center_y = check_y + check_size / 2.0f;
                float rx1 = (x1 - center_x) * cos_r - (y1 - center_y) * sin_r + center_x;
                float ry1 = (x1 - center_x) * sin_r + (y1 - center_y) * cos_r + center_y;
                float rx2 = (x2 - center_x) * cos_r - (y2 - center_y) * sin_r + center_x;
                float ry2 = (x2 - center_x) * sin_r + (y2 - center_y) * cos_r + center_y;
                
                renderer->draw_line(point(static_cast<int>(rx1), static_cast<int>(ry1)), 
                                   point(static_cast<int>(rx2), static_cast<int>(ry2)), 
                                   style_.check_mark_color, 2);
            }
        } else if (is_partial_) {
            // 绘制横线表示部分选中
            int m = 3;
            rect dash_rect(box_rect.x + m, box_rect.y + (style_.box_size - 2) / 2,
                           style_.box_size - m * 2, 2);
            renderer->draw_rect(dash_rect, style_.check_mark_color, color::transparent(), 0);
        }

        // 绘制标签文本
        if (!text_.empty()) {
            int text_x = box_rect.x + style_.box_size + 8;
            int font_ascent = style_.font_size;
            int font_descent = 0;
            if (auto* font = style_.get_effective_font()) {
                font_ascent = font->get_ascent();
                font_descent = -font->get_descent();
            }
            int text_y = bounds_.y + (bounds_.height - (font_ascent + font_descent)) / 2;
            point text_pos(text_x, text_y);
            renderer->draw_text(text_, text_pos, style_.get_effective_font(), style_.text_color);
        }
    }

    // ===== 事件处理 =====
    bool on_mouse_down(ui_event& e) override {
        if (!enabled_ || !visible_) return false;
        auto* m = e.mouse();
        if (!m) return false;
        if (!hit_test(m->x, m->y)) return false;
        state_ = control_state::pressed;
        is_mouse_down_ = true;
        return true;
    }

    bool on_mouse_up(ui_event& e) override {
        if (!enabled_ || !visible_) return false;
        auto* m = e.mouse();
        if (!m) return false;
        if (is_mouse_down_) {
            is_mouse_down_ = false;
            if (hit_test(m->x, m->y)) {
                state_ = control_state::hovered;
                toggle();
                return true;
            }
            state_ = control_state::normal;
        }
        return false;
    }

    bool on_mouse_enter() override {
        if (!enabled_ || !visible_) return false;
        if (state_ != control_state::pressed) {
            state_ = control_state::hovered;
        }
        return true;
    }

    bool on_mouse_leave() override {
        if (!enabled_ || !visible_) return false;
        if (state_ != control_state::pressed) {
            state_ = control_state::normal;
        }
        return true;
    }

protected:
    bool is_checked_ = false;
    bool is_partial_ = false;
    bool is_mouse_down_ = false;
    checkbox_style style_;
    change_handler on_change_handler_;

    // 动画相关
    float check_progress_ = 0.0f;        // 勾号出现进度
    float check_rotation_ = 0.0f;        // 勾号旋转角度
    bool animation_enabled_ = true;      // 是否启用动画
    float animation_speed_ = 6.0f;       // 动画速度

    // 更新动画状态
    void update_animation() {
        if (!animation_enabled_) return;
        
        // 更新勾号动画
        float target_progress = is_checked_ ? 1.0f : 0.0f;
        check_progress_ += (target_progress - check_progress_) * animation_speed_ * 0.016f;
        
        // 更新旋转角度
        float target_rotation = is_checked_ ? 0.0f : 90.0f;
        check_rotation_ += (target_rotation - check_rotation_) * animation_speed_ * 0.016f;
    }
};

} // namespace control
} // namespace ui
