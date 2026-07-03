#pragma once

// 进度条控件
// 支持确定/不确定模式，主题化颜色，可选百分比文字显示
// 不确定模式：条纹动画循环移动

#include "../base.h"
#include "layout.h"
#include "../../utils/color.h"
#include "../../core/font_manager.h"
#include "../../core/style.h"
#include <string>
#include <cmath>

namespace ui {
namespace control {

// 进度条样式结构体
struct progress_bar_style : public style {
    // 进度条特有颜色
    color track_color = color::transparent();    // 默认取 theme.palette.surface_variant
    color fill_color = color::transparent();     // 默认取 theme.palette.primary
    color text_color = color::transparent();     // 默认取 theme.palette.on_surface
    int track_height = 8;      // 进度条高度（非确定模式时用）
    bool show_text = false;    // 是否显示百分比文字
    int text_size = 12;        // 百分比文字大小
    float indeterminate_speed = 200.0f;  // 不确定模式动画速度（像素/秒）

    // 应用主题默认值
    void apply_progress_bar_theme() {
        auto& pal = theme_manager::get().palette();
        if (track_color.a == 0) track_color = pal.surface_variant;
        if (fill_color.a == 0)   fill_color = pal.primary;
        if (text_color.a == 0)   text_color = pal.on_surface;
        if (bg_color.a == 0) bg_color = color::transparent();  // 使用 bg_color（继承自 style）
        border_radius = theme_manager::get().metrics().border_radius_sm;
    }
};

class progress_bar : public control_base {
public:
    static constexpr control_type get_static_type() {
        return control_type::progress_bar;
    }

    static control_base* create() { return new progress_bar(); }

    progress_bar() = default;

    control_type get_type() const override {
        return control_type::progress_bar;
    }

    // ===== 值管理 =====
    void set_range(int min_val, int max_val) {
        min_ = min_val;
        max_ = max_val;
        if (value_ < min_) value_ = min_;
        if (value_ > max_) value_ = max_;
    }

    int get_min() const { return min_; }
    int get_max() const { return max_; }

    void set_value(int val) {
        value_ = val;
        if (value_ < min_) value_ = min_;
        if (value_ > max_) value_ = max_;
        
        if (!animation_enabled_) {
            animated_value_ = static_cast<float>(value_);
        }
    }

    int value() const { return value_; }

    // 获取 0.0~1.0 范围值
    float progress() const {
        if (max_ <= min_) return 0.0f;
        return static_cast<float>(value_ - min_) / static_cast<float>(max_ - min_);
    }

    // ===== 不确定模式 =====
    void set_indeterminate(bool ind) { indeterminate_ = ind; }
    bool is_indeterminate() const { return indeterminate_; }

    // 更新动画（每帧调用，传入 deltaTime 秒）
    void update(float delta_time) {
        if (!indeterminate_) return;
        // 动画时间累加，循环周期为轨道宽度
        animation_time_ += delta_time * style_.indeterminate_speed;
        // 循环：当超过轨道宽度时重置
        if (bounds_.width > 0) {
            float cycle = static_cast<float>(bounds_.width);
            while (animation_time_ > cycle) {
                animation_time_ -= cycle;
            }
        }
    }

    // ===== 文字显示 =====
    void set_show_text(bool show) { style_.show_text = show; }
    bool show_text() const { return style_.show_text; }

    // ===== 样式设置 =====
    void set_style(const progress_bar_style& s) { style_ = s; }
    const progress_bar_style& get_style() const { return style_; }
    progress_bar_style& get_style() { return style_; }

    void set_font_size(int size) { style_.text_size = size; }
    int get_font_size() const { return style_.text_size; }

    // ===== 渲染（带动画） =====
    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer) return;

        style_.apply_progress_bar_theme();
        
        // 更新动画状态
        update_value_animation();

        // 确定进度条轨道区域
        rect track_rect = bounds_;
        if (style_.show_text) {
            // 显示文字时，进度条占据上半部分
            track_rect.height = style_.track_height;
            track_rect.y = bounds_.y + (bounds_.height - style_.track_height - style_.text_size) / 2;
        } else {
            // 不显示文字时，垂直居中
            int margin = (bounds_.height - style_.track_height) / 2;
            track_rect.y += margin;
            track_rect.height = style_.track_height;
        }

        // 绘制轨道背景
        renderer->draw_rounded_rect(track_rect, style_.border_radius, style_.track_color, color::transparent(), 0);

        // 绘制填充部分（使用动画值）
        if (!indeterminate_) {
            float p = (max_ <= min_) ? 0.0f : animated_value_ / static_cast<float>(max_ - min_);
            p = std::max(0.0f, std::min(1.0f, p));
            if (p > 0.0f) {
                rect fill_rect = track_rect;
                fill_rect.width = static_cast<int>(track_rect.width * p);
                if (fill_rect.width < 2) fill_rect.width = 2;
                renderer->draw_rounded_rect(fill_rect, style_.border_radius, style_.fill_color, color::transparent(), 0);
            }
        } else {
            // 不确定模式：绘制移动的条纹动画
            render_indeterminate(renderer, track_rect);
        }

        // 绘制百分比文字
        if (style_.show_text && !indeterminate_) {
            int pct = static_cast<int>(progress() * 100.0f + 0.5f);
            std::string pct_text = std::to_string(pct) + "%";
            int text_y = track_rect.y + track_rect.height + 2;
            int text_x = bounds_.x + (bounds_.width - static_cast<int>(pct_text.length() * style_.text_size * 0.6f)) / 2;
            point text_pos(text_x, text_y);
            renderer->draw_text(pct_text, text_pos, style_.get_effective_font(), style_.text_color);
        }
    }

protected:
    // 绘制不确定模式动画条纹
    void render_indeterminate(ui_renderer* renderer, const rect& track_rect) {
        // 条纹宽度为轨道的 1/3
        int stripe_width = track_rect.width / 3;
        if (stripe_width < 10) stripe_width = 10;

        // 计算条纹当前位置（从左到右移动）
        int stripe_x = track_rect.x + static_cast<int>(animation_time_);

        // 绘制主条纹
        rect stripe_rect(stripe_x, track_rect.y, stripe_width, track_rect.height);
        renderer->draw_rounded_rect(stripe_rect, style_.border_radius, style_.fill_color, color::transparent(), 0);

        // 绘制尾部渐变效果（可选：绘制较淡的条纹）
        int tail_width = stripe_width / 2;
        if (tail_width > 5 && stripe_x > track_rect.x + tail_width) {
            rect tail_rect(stripe_x - tail_width, track_rect.y, tail_width, track_rect.height);
            color tail_color = style_.fill_color;
            tail_color.a = static_cast<uint8_t>(tail_color.a * 0.5f);  // 半透明
            renderer->draw_rounded_rect(tail_rect, style_.border_radius, tail_color, color::transparent(), 0);
        }
    }

    int min_ = 0;
    int max_ = 100;
    int value_ = 0;
    bool indeterminate_ = false;
    float animation_time_ = 0.0f;  // 不确定模式动画时间
    progress_bar_style style_;

    // 动画相关
    float animated_value_ = 0.0f;        // 动画值
    float animation_speed_ = 3.0f;       // 动画速度
    bool animation_enabled_ = true;      // 是否启用动画

    // 更新动画状态
    void update_value_animation() {
        if (!animation_enabled_) return;
        
        // 更新动画值
        animated_value_ += (static_cast<float>(value_) - animated_value_) * animation_speed_ * 0.016f;
    }
};

} // namespace control
} // namespace ui
