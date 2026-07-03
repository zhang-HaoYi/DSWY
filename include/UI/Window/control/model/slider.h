#pragma once

// 滑块控件
// 支持水平拖动选择值，可设定范围、步长，on_change 回调

#include "../base.h"
#include "layout.h"
#include "../../utils/color.h"
#include "../../core/font_manager.h"
#include "../../core/style.h"
#include <functional>
#include <string>
#include <algorithm>

namespace ui {
namespace control {

// 滑块样式结构体
struct slider_style : public style {
    // 滑块特有颜色
    color track_color = color::transparent();       // 默认取 theme.palette.surface_variant
    color active_color = color::transparent();      // 默认取 theme.palette.primary
    color thumb_color = color::transparent();       // 默认取 theme.palette.primary
    color thumb_border = color::transparent();      // 默认取 theme.palette.outline
    color hover_active_color = color::transparent();// 默认取 theme.palette.primary_container
    int track_height = 4;          // 轨道高度
    int thumb_radius = 8;          // 滑块半径
    int thumb_hover_scale = 12;    // hover 时显示半径

    // 应用主题默认值
    void apply_slider_theme() {
        auto& pal = theme_manager::get().palette();
        if (track_color.a == 0)    track_color = pal.surface_variant;
        if (active_color.a == 0)   active_color = pal.primary;
        if (thumb_color.a == 0)    thumb_color = pal.primary;
        if (thumb_border.a == 0)   thumb_border = pal.outline;
        if (hover_active_color.a == 0) hover_active_color = pal.primary_container;
        border_radius = theme_manager::get().metrics().border_radius_lg;  // 使用大圆角近似圆形
    }
};

class slider : public control_base {
public:
    static constexpr control_type get_static_type() {
        return control_type::slider;
    }

    static control_base* create() { return new slider(); }

    slider() = default;

    control_type get_type() const override {
        return control_type::slider;
    }

    // ===== 值管理 =====
    void set_range(int min_val, int max_val) {
        min_ = min_val;
        max_ = max_val;
        if (value_ < min_) value_ = min_;
        if (value_ > max_) value_ = max_;
        step_ = std::max(1, (max_ - min_) / 100);
    }

    int get_min() const { return min_; }
    int get_max() const { return max_; }

    void set_value(int val) {
        int old = value_;
        value_ = clamp(val);
        if (old != value_ && on_change_handler_) on_change_handler_(value_);
    }

    int value() const { return value_; }

    void set_step(int step) { step_ = std::max(1, step); }
    int step() const { return step_; }

    // 获取 0.0~1.0 范围值
    float normalized_value() const {
        if (max_ <= min_) return 0.0f;
        return static_cast<float>(value_ - min_) / static_cast<float>(max_ - min_);
    }

    // ===== 回调 =====
    using change_handler = std::function<void(int value)>;

    void on_change(change_handler handler) {
        on_change_handler_ = handler;
    }

    // ===== 样式设置 =====
    void set_style(const slider_style& s) { style_ = s; }
    const slider_style& get_style() const { return style_; }
    slider_style& get_style() { return style_; }

    // ===== 渲染（带动画） =====
    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer) return;

        style_.apply_slider_theme();
        
        // 更新动画状态
        update_animation();

        int cx = bounds_.x + bounds_.width / 2;
        int cy = bounds_.y + bounds_.height / 2;

        // 轨道区域
        int track_width = bounds_.width - style_.thumb_radius * 2 - 4;
        if (track_width < 2) track_width = 2;
        int track_x = bounds_.x + style_.thumb_radius + 2;
        int track_y = cy - style_.track_height / 2;

        rect track_rect(track_x, track_y, track_width, style_.track_height);

        // 绘制轨道背景
        renderer->draw_rounded_rect(track_rect, track_rect.height / 2, style_.track_color, color::transparent(), 0);

        // 计算滑块位置
        float norm = normalized_value();
        int thumb_x = track_x + static_cast<int>(track_width * norm);
        int thumb_y = cy;
        
        // 应用缩放动画
        int thumb_r = static_cast<int>(style_.thumb_radius * thumb_scale_);
        if (state_ == control_state::hovered || is_dragging_) {
            thumb_r = static_cast<int>(style_.thumb_hover_scale * thumb_scale_);
        }

        // 绘制激活轨道
        if (norm > 0.0f) {
            rect active_rect(track_x, track_y, thumb_x - track_x, style_.track_height);
            renderer->draw_rounded_rect(active_rect, active_rect.height / 2, style_.active_color, color::transparent(), 0);
        }

        // 绘制滑块（圆形，带边框）
        renderer->draw_circle(point(thumb_x, thumb_y), thumb_r, style_.thumb_color, style_.thumb_border);
    }

    // ===== 事件处理 =====
    bool on_mouse_down(ui_event& e) override {
        if (!enabled_ || !visible_) return false;
        auto* m = e.mouse();
        if (!m) return false;
        if (!hit_test(m->x, m->y)) return false;
        is_dragging_ = true;
        update_value_from_pos(m->x);
        return true;
    }

    bool on_mouse_up(ui_event& e) override {
        if (!enabled_ || !visible_) return false;
        if (is_dragging_) {
            is_dragging_ = false;
            auto* m = e.mouse();
            if (m && hit_test(m->x, m->y)) {
                state_ = control_state::hovered;
            } else {
                state_ = control_state::normal;
            }
            return true;
        }
        return false;
    }

    bool on_mouse_move(ui_event& e) override {
        if (!enabled_ || !visible_) return false;
        auto* m = e.mouse();
        if (!m) return false;
        if (is_dragging_) {
            update_value_from_pos(m->x);
            return true;
        }
        return false;
    }

    bool on_mouse_enter() override {
        if (!enabled_ || !visible_) return false;
        if (!is_dragging_) state_ = control_state::hovered;
        return true;
    }

    bool on_mouse_leave() override {
        if (!enabled_ || !visible_) return false;
        if (!is_dragging_) state_ = control_state::normal;
        return true;
    }

protected:
    int clamp(int val) const {
        return std::max(min_, std::min(max_, val));
    }

    void update_value_from_pos(int mx) {
        int track_width = bounds_.width - style_.thumb_radius * 2 - 4;
        if (track_width < 2) return;
        int track_x = bounds_.x + style_.thumb_radius + 2;
        float norm = static_cast<float>(mx - track_x) / static_cast<float>(track_width);
        norm = std::max(0.0f, std::min(1.0f, norm));
        int raw_val = min_ + static_cast<int>(norm * (max_ - min_));
        // 步长对齐
        if (step_ > 1) {
            raw_val = ((raw_val + step_ / 2) / step_) * step_;
        }
        set_value(clamp(raw_val));
    }

    int min_ = 0;
    int max_ = 100;
    int value_ = 50;
    int step_ = 1;
    bool is_dragging_ = false;
    slider_style style_;
    change_handler on_change_handler_;

    // 动画相关
    float thumb_scale_ = 1.0f;           // 滑块缩放
    float animation_speed_ = 10.0f;      // 动画速度

    // 更新动画状态
    void update_animation() {
        // 更新滑块缩放动画
        float target_scale = is_dragging_ ? 1.2f : 1.0f;
        thumb_scale_ += (target_scale - thumb_scale_) * animation_speed_ * 0.016f;
    }
};

} // namespace control
} // namespace ui
