#pragma once

// 按钮控件 - 重构版本
// 移除对 SDL2 的直接依赖，使用抽象渲染器接口
// v2.1: 引入 button_style 样式结构体，统一颜色/字体/边框属性
// v2.2: S11 字体管理器集成，控件不再直接持有 ui_font*
// v2.3: S13 CSS-like 样式系统，使用共享 style 组合

#include "../base.h"
#include "layout.h"
#include "../../utils/color.h"
#include "../../core/font_manager.h"
#include "../../core/style.h"
#include "../../core/text_metrics.h"
#include "../../../Widget/text_policy.h"
#include "../../../../message/print.hpp"
#include <functional>
#include <string>

namespace ui {
namespace control {

// 按钮样式结构体（S13: 继承共享 style + 主题化）
struct button_style : public style {
    // 按钮特有颜色（跟随 style_variant，默认 filled/primary）
    color normal_bg = color::transparent();   // 默认取 theme.palette.primary
    color hover_bg = color::transparent();    // 默认 primary lighter
    color press_bg = color::transparent();    // 默认 primary darker

    // 应用主题默认值（按钮变体感知）
    void apply_button_theme() {
        auto& pal = theme_manager::get().palette();
        switch (variant) {
            case style_variant::filled:
                if (normal_bg.a == 0) normal_bg = pal.primary;
                if (hover_bg.a == 0)  hover_bg = pal.primary.lighter();
                if (press_bg.a == 0)  press_bg = pal.primary.darker();
                if (text_color.a == 0) text_color = pal.on_primary;
                border_width = 0;
                border_radius = theme_manager::get().metrics().border_radius_sm;
                break;
            case style_variant::outlined:
                if (normal_bg.a == 0) normal_bg = color::transparent();
                if (hover_bg.a == 0)  hover_bg = pal.surface_variant;
                if (press_bg.a == 0)  press_bg = pal.primary_container;
                if (text_color.a == 0) text_color = pal.primary;
                if (border_color.a == 0) border_color = pal.outline;
                if (border_width <= 0) border_width = 1;
                border_radius = theme_manager::get().metrics().border_radius_sm;
                break;
            case style_variant::text:
                if (normal_bg.a == 0) normal_bg = color::transparent();
                if (hover_bg.a == 0)  hover_bg = pal.primary_container;
                if (press_bg.a == 0)  press_bg = pal.primary.darker();
                if (text_color.a == 0) text_color = pal.primary;
                border_width = 0;
                border_radius = 0;
                break;
            default:
                apply_theme_defaults();
                break;
        }
    }
};

class button : public control_base {
public:
    static constexpr control_type get_static_type() {
        return control_type::button;
    }
    
    static control_base* create() { return new button(); }

    button() = default;

    control_type get_type() const override {
        return control_type::button;
    }

    // P3-4: 焦点接口
    bool is_focusable() const override { return true; }
    bool is_focused() const override { return focused_; }
    void set_focused(bool f) override { focused_ = f; }

    // ===== 文本属性 =====
    void set_text(const std::string& text) override {
        text_ = text;
    }

    const std::string& get_text() const override {
        return text_;
    }

    bool is_text_truncated() const override {
        ui_font* font = style_.get_effective_font();
        auto width_of = [font](const std::string& s) {
            return text_metrics::text_width(font, s);
        };
        return ui::widget::is_text_truncated(text_, text_max_width(), text_policy_, width_of);
    }

    // ===== 点击回调 =====
    using click_handler = std::function<void()>;

    void on_click(click_handler handler) {
        on_click_handler_ = handler;
    }

    void do_click() {
        if (on_click_handler_ && enabled_) {
            on_click_handler_();
        }
    }

    // ===== 样式设置（统一入口）=====
    void set_style(const button_style& s) { style_ = s; }
    const button_style& get_style() const { return style_; }
    button_style& get_style() { return style_; }

    // ===== 颜色设置（便捷方法，转发到 style_）=====
    void set_colors(const color& normal_bg, const color& hover_bg, const color& press_bg,
                    const color& text_color = color::white()) {
        style_.normal_bg = normal_bg;
        style_.hover_bg = hover_bg;
        style_.press_bg = press_bg;
        style_.text_color = text_color;
    }

    void set_normal_bg(const color& c) { style_.normal_bg = c; }
    const color& get_normal_bg() const { return style_.normal_bg; }

    // HTML / Mixin 兼容：背景色直接映射到 normal 背景
    void set_background_color(const color& c) override { style_.normal_bg = c; }
    color get_background_color() const override { return style_.normal_bg; }

    void set_hover_bg(const color& c) { style_.hover_bg = c; }
    const color& get_hover_bg() const { return style_.hover_bg; }

    void set_press_bg(const color& c) { style_.press_bg = c; }
    const color& get_press_bg() const { return style_.press_bg; }

    void set_text_color(const color& c) override { style_.text_color = c; }
    color get_text_color() const override { return style_.text_color; }

    // ===== 边框设置 =====
    void set_border_width(int width) override { style_.border_width = width; }
    int get_border_width() const override { return style_.border_width; }

    void set_border_color(const color& c) override { style_.border_color = c; }
    color get_border_color() const override { return style_.border_color; }

    void set_border_radius(int radius) { style_.border_radius = radius; }
    int get_border_radius() const { return style_.border_radius; }

    // ===== 字体设置（S11: 通过 font_manager 管理）=====
    void set_font_family(const std::string& family) { style_.font_family = family; }
    const std::string& get_font_family() const { return style_.font_family; }

    void set_font_size(int size) { style_.font_size = size; }
    int get_font_size() const { return style_.font_size; }

    // 向后兼容：注册自定义字体到 font_manager
    void set_font(ui_font* font) {
        if (font) font_manager::instance().register_font(style_.font_family, style_.font_size, font);
    }
    ui_font* get_font() const { return style_.get_effective_font(); }

    // ===== 内边距设置（S8: layout_margin 类型复用）=====
    void set_padding(const layout::layout_margin& m) { style_.padding = m; }
    // 保留旧接口作为便捷方法
    void set_padding(int left, int top, int right, int bottom) {
        style_.padding = layout::layout_margin(left, top, right, bottom);
    }

    int get_padding_left() const { return style_.padding.left; }
    int get_padding_top() const { return style_.padding.top; }
    int get_padding_right() const { return style_.padding.right; }
    int get_padding_bottom() const { return style_.padding.bottom; }

    // ===== 渲染（主题化 + 圆角 + 动画） =====
    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer) return;

        // 确保主题默认值
        style_.apply_button_theme();

        // 更新动画状态
        update_animation();

        // 根据状态选择背景颜色
        color bg;
        switch (state_) {
            case control_state::pressed: bg = style_.press_bg; break;
            case control_state::hovered: bg = style_.hover_bg; break;
            default: bg = style_.normal_bg; break;
        }

        // 应用缩放动画
        int width = static_cast<int>(bounds_.width * press_scale_);
        int height = static_cast<int>(bounds_.height * press_scale_);
        int x = bounds_.x + (bounds_.width - width) / 2;
        int y = bounds_.y + (bounds_.height - height) / 2;
        rect button_rect(x, y, width, height);

        // 根据变体决定绘制方式
        if (style_.variant == style_variant::elevated) {
            // 带阴影按钮
            renderer->draw_shadow(button_rect, 1, theme_manager::get().palette().shadow);
        }

        // 绘制圆角背景
        if (bg.a > 0) {
            renderer->draw_rounded_rect(button_rect, style_.border_radius, bg,
                style_.border_color, style_.border_width);
        } else if (style_.border_width > 0 && style_.border_color.a > 0) {
            // 只有边框（如 outlined 变体）
            renderer->draw_rounded_rect(button_rect, style_.border_radius,
                color::transparent(), style_.border_color, style_.border_width);
        }

        // 绘制文本
        if (!text_.empty()) {
            draw_text_centered(renderer);
        }
    }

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
            bool inside = hit_test(m->x, m->y);
            state_ = inside ? control_state::hovered : control_state::normal;
            if (inside) do_click();
            return true;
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
    click_handler on_click_handler_;
    bool is_mouse_down_ = false;
    bool focused_ = false;
    button_style style_;

    // 动画相关
    float hover_progress_ = 0.0f;        // hover 进度
    float press_scale_ = 1.0f;           // 按下缩放
    float animation_speed_ = 8.0f;       // 动画速度

    // 更新动画状态
    void update_animation() {
        // 更新 hover 动画
        float target_hover = (state_ == control_state::hovered || state_ == control_state::pressed) ? 1.0f : 0.0f;
        hover_progress_ += (target_hover - hover_progress_) * animation_speed_ * 0.016f;
        
        // 更新 press 动画
        float target_scale = (state_ == control_state::pressed) ? 0.97f : 1.0f;
        press_scale_ += (target_scale - press_scale_) * animation_speed_ * 0.016f;
    }

    int text_max_width() const {
        return (std::max)(0, bounds_.width - style_.padding.left - style_.padding.right);
    }

    // 绘制居中文本
    void draw_text_centered(ui_renderer* renderer) {
        if (!renderer) return;

        ui_font* font = style_.get_effective_font();
        const auto width_of = [font](const std::string& s) {
            return text_metrics::text_width(font, s);
        };
        const std::string display = ui::widget::truncate_with_ellipsis(
            text_, text_max_width(), text_policy_, width_of);
        const int text_width = width_of(display);
        int font_ascent = style_.font_size;
        int font_descent = 0;
        if (font) {
            font_ascent = font->get_ascent();
            font_descent = -font->get_descent();
        }
        int text_height = font_ascent + font_descent;
        int text_x = bounds_.x + style_.padding.left + (bounds_.width - style_.padding.left - style_.padding.right - text_width) / 2;
        int text_y = bounds_.y + style_.padding.top + (bounds_.height - style_.padding.top - style_.padding.bottom - text_height) / 2;

        if (text_x < bounds_.x + style_.padding.left) text_x = bounds_.x + style_.padding.left;
        if (text_y < bounds_.y + style_.padding.top) text_y = bounds_.y + style_.padding.top;

        point text_pos(text_x, text_y);
        renderer->draw_text(display, text_pos, font, style_.text_color);
    }
};

} // namespace control
} // namespace ui
