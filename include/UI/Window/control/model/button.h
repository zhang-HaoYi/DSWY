#pragma once

// 按钮控件 - 重构版本
// 移除对 SDL2 的直接依赖，使用抽象渲染器接口

#include "../base.h"
#include "../../utils/color.h"
#include "../../../../message/print.hpp"
#include <functional>
#include <string>
#include <unordered_map>

namespace ui {
namespace control {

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

    // ===== 文本属性 =====
    void set_text(const std::string& text) override {
        text_ = text;
    }

    const std::string& get_text() const override {
        return text_;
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

    // ===== 颜色设置 =====
    void set_colors(const color& normal_bg, const color& hover_bg, const color& press_bg,
                    const color& text_color = color::white()) {
        normal_bg_ = normal_bg;
        hover_bg_ = hover_bg;
        press_bg_ = press_bg;
        text_color_ = text_color;
    }

    void set_normal_bg(const color& c) { normal_bg_ = c; }
    const color& get_normal_bg() const { return normal_bg_; }

    void set_hover_bg(const color& c) { hover_bg_ = c; }
    const color& get_hover_bg() const { return hover_bg_; }

    void set_press_bg(const color& c) { press_bg_ = c; }
    const color& get_press_bg() const { return press_bg_; }

    void set_text_color(const color& c) { text_color_ = c; }
    const color& get_text_color() const { return text_color_; }

    // ===== 边框设置 =====
    void set_border_width(int width) { border_width_ = width; }
    int get_border_width() const { return border_width_; }

    void set_border_color(const color& c) { border_color_ = c; }
    const color& get_border_color() const { return border_color_; }

    void set_border_radius(int radius) { border_radius_ = radius; }
    int get_border_radius() const { return border_radius_; }

    // ===== 字体设置 =====
    void set_font_family(const std::string& family) { font_family_ = family; }
    const std::string& get_font_family() const { return font_family_; }

    void set_font_size(int size) { font_size_ = size; }
    int get_font_size() const { return font_size_; }

    void set_font(ui_font* font) { font_ = font; }
    ui_font* get_font() const { return font_; }

    // ===== 内边距设置 =====
    void set_padding(int left, int top, int right, int bottom) {
        padding_left_ = left;
        padding_top_ = top;
        padding_right_ = right;
        padding_bottom_ = bottom;
    }

    int get_padding_left() const { return padding_left_; }
    int get_padding_top() const { return padding_top_; }
    int get_padding_right() const { return padding_right_; }
    int get_padding_bottom() const { return padding_bottom_; }

    // ===== 数据存储 =====
    void set_data(const std::string& key, const std::string& value) override {
        custom_data_[key] = value;
    }

    std::string get_data(const std::string& key) const override {
        auto it = custom_data_.find(key);
        return (it != custom_data_.end()) ? it->second : "";
    }

    const std::unordered_map<std::string, std::string>& get_data_map() const {
        return custom_data_;
    }

    // ===== 渲染（核心改动：使用抽象渲染器） =====
    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer) return;

        // 根据状态选择背景颜色
        color bg;
        switch (state_) {
            case control_state::pressed: bg = press_bg_; break;
            case control_state::hovered: bg = hover_bg_; break;
            default: bg = normal_bg_; break;
        }

        // 绘制背景矩形
        renderer->draw_rect(bounds_, bg, border_color_, border_width_);

        // 绘制文本（使用渲染器的文本绘制功能）
        if (!text_.empty()) {
            draw_text_centered(renderer);
        }
    }

    // ===== 事件处理 =====
    bool on_mouse_down(ui_event& e) override {
        if (!enabled_ || !visible_) return false;
        if (!hit_test(e.mouse.x, e.mouse.y)) return false;
        state_ = control_state::pressed;
        is_mouse_down_ = true;
        return true;
    }

    bool on_mouse_up(ui_event& e) override {
        if (!enabled_ || !visible_) return false;
        if (is_mouse_down_) {
            is_mouse_down_ = false;
            if (hit_test(e.mouse.x, e.mouse.y)) {
                state_ = control_state::hovered;
                do_click();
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
    click_handler on_click_handler_;
    bool is_mouse_down_ = false;

    color normal_bg_ = color::from_hex(0x404040);
    color hover_bg_ = color::from_hex(0x606060);
    color press_bg_ = color::from_hex(0x303030);
    color text_color_ = color::white();

    int border_width_ = 0;
    color border_color_ = color::transparent();
    int border_radius_ = 0;

    std::string font_family_;
    int font_size_ = 16;
    ui_font* font_ = nullptr;

    int padding_left_ = 4;
    int padding_top_ = 4;
    int padding_right_ = 4;
    int padding_bottom_ = 4;

    std::unordered_map<std::string, std::string> custom_data_;

    // 绘制居中文本
    void draw_text_centered(ui_renderer* renderer) {
        if (!renderer) return;

        int text_width = static_cast<int>(text_.length() * 8);
        int text_height = font_size_;
        int text_x = bounds_.x + padding_left_ + (bounds_.width - padding_left_ - padding_right_ - text_width) / 2;
        int text_y = bounds_.y + padding_top_ + (bounds_.height - padding_top_ - padding_bottom_ - text_height) / 2;

        if (text_x < bounds_.x + padding_left_) text_x = bounds_.x + padding_left_;
        if (text_y < bounds_.y + padding_top_) text_y = bounds_.y + padding_top_;

        point text_pos(text_x, text_y);
        renderer->draw_text(text_, text_pos, font_, text_color_);
    }
};

} // namespace control
} // namespace ui
