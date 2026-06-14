#pragma once

// 进度条控件
// 支持确定/不确定模式，主题化颜色，可选百分比文字显示

#include "../base.h"
#include "layout.h"
#include "../../utils/color.h"
#include "../../core/font_manager.h"
#include "../../core/style.h"
#include <string>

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

    int min() const { return min_; }
    int max() const { return max_; }

    void set_value(int val) {
        value_ = val;
        if (value_ < min_) value_ = min_;
        if (value_ > max_) value_ = max_;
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

    // ===== 文字显示 =====
    void set_show_text(bool show) { style_.show_text = show; }
    bool show_text() const { return style_.show_text; }

    // ===== 样式设置 =====
    void set_style(const progress_bar_style& s) { style_ = s; }
    const progress_bar_style& get_style() const { return style_; }
    progress_bar_style& get_style() { return style_; }

    void set_font_size(int size) { style_.text_size = size; }
    int get_font_size() const { return style_.text_size; }

    // ===== 渲染 =====
    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer) return;

        style_.apply_progress_bar_theme();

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

        // 绘制填充部分
        if (!indeterminate_) {
            float p = progress();
            if (p > 0.0f) {
                rect fill_rect = track_rect;
                fill_rect.width = static_cast<int>(track_rect.width * p);
                if (fill_rect.width < 2) fill_rect.width = 2;
                renderer->draw_rounded_rect(fill_rect, style_.border_radius, style_.fill_color, color::transparent(), 0);
            }
        } else {
            // 不确定模式：绘制简约的条纹动画（静态位置）
            rect fill_rect = track_rect;
            fill_rect.width = track_rect.width / 3;
            fill_rect.x = track_rect.x + track_rect.width / 4;
            renderer->draw_rounded_rect(fill_rect, style_.border_radius, style_.fill_color, color::transparent(), 0);
        }

        // 绘制百分比文字
        if (style_.show_text) {
            int pct = static_cast<int>(progress() * 100.0f + 0.5f);
            if (indeterminate_) {
                // 不确定模式显示 "--%"
            } else {
                std::string pct_text = std::to_string(pct) + "%";
                int text_y = track_rect.y + track_rect.height + 2;
                int text_x = bounds_.x + (bounds_.width - static_cast<int>(pct_text.length() * style_.text_size * 0.6f)) / 2;
                point text_pos(text_x, text_y);
                renderer->draw_text(pct_text, text_pos, style_.get_effective_font(), style_.text_color);
            }
        }
    }

    // ===== 事件（进度条一般无交互，略过） =====

protected:
    int min_ = 0;
    int max_ = 100;
    int value_ = 0;
    bool indeterminate_ = false;
    progress_bar_style style_;
};

} // namespace control
} // namespace ui
