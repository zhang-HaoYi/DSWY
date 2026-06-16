// SPDX-License-Identifier: MIT
// My_lib Window UI 控件 - 文本输入框
// v3.0: 重构为继承 control_base，统一 color 体系
// 支持占位文本、密码模式、最大长度、键盘导航

#pragma once
#include <string>
#include <functional>
#include <algorithm>
#include "../core/ui_types.h"
#include "../core/font_manager.h"
#include "../core/ui_event.h"
#include "base.h"

namespace ui {
namespace control {

// 文本输入控件的样式
struct text_input_style {
    color bg_color = color::white();
    color text_color = color(0x1F, 0x1F, 0x1F);
    color placeholder_color = color(0x9E, 0x9E, 0x9E);
    color selection_color = color(33, 150, 243, 51); // 半透明蓝
    color cursor_color = color(0x21, 0x96, 0xF3);
    color border_color = color(0xBD, 0xBD, 0xBD);
    color focus_border_color = color(0x21, 0x96, 0xF3);
    color disabled_bg = color(0xF0, 0xF0, 0xF0);
    color disabled_text = color(0x9E, 0x9E, 0x9E);

    int border_radius = 4;
    int padding_x = 8;
    int padding_y = 4;
    int font_size = 16;
    std::string font_family = "default";

    ui_font* get_effective_font() const {
        return font_manager::instance().get_font(font_family, font_size);
    }
};

// 文本输入控件
class text_input : public control_base {
public:
    using change_callback = std::function<void(const std::string&)>;
    using submit_callback = std::function<void(const std::string&)>;
    using validator = std::function<bool(const std::string&)>;

    text_input() {
        background_color_ = style_.bg_color;
        text_color_ = style_.text_color;
        border_color_ = style_.border_color;
        border_width_ = 1;
    }

    explicit text_input(const rect& bounds, const std::string& placeholder = "")
        : text_input() {
        set_position(bounds.x, bounds.y);
        set_size(bounds.width, bounds.height);
        placeholder_ = placeholder;
    }

    // ===== 文本操作 =====
    void set_text(const std::string& text) override {
        std::string filtered = text;
        if (validator_ && !validator_(filtered)) return;
        if (max_length_ > 0 && filtered.length() > max_length_)
            filtered = filtered.substr(0, max_length_);
        text_ = filtered;
        cursor_pos_ = static_cast<int>(text_.length());
        if (on_change_) on_change_(text_);
    }
    const std::string& get_text() const override { return text_; }

    void set_placeholder(const std::string& text) { placeholder_ = text; }
    const std::string& get_placeholder() const { return placeholder_; }

    // ===== 密码模式 =====
    void set_password_mode(bool enable) { password_mode_ = enable; }
    bool is_password_mode() const { return password_mode_; }

    // ===== 约束 =====
    void set_max_length(size_t len) { max_length_ = len; }
    size_t get_max_length() const { return max_length_; }
    void set_read_only(bool ro) { read_only_ = ro; }
    bool is_read_only() const { return read_only_; }
    void set_validator(validator v) { validator_ = std::move(v); }

    // ===== 回调 =====
    void set_on_change(change_callback cb) { on_change_ = std::move(cb); }
    void set_on_submit(submit_callback cb) { on_submit_ = std::move(cb); }

    // ===== 焦点 =====
    // P3-4: 焦点接口（自动 override 基类虚方法）
    bool is_focusable() const override { return true; }
    void set_focused(bool focus) override { focused_ = focus; }
    bool is_focused() const override { return focused_; }
    // ===== 样式 =====
    void set_style(const text_input_style& s) { style_ = s; }
    const text_input_style& get_style() const { return style_; }

    // ===== 字体设置（同 button 风格）=====
    void set_font_family(const std::string& family) { style_.font_family = family; }
    const std::string& get_font_family() const { return style_.font_family; }
    void set_font_size(int size) { style_.font_size = size; }
    int get_font_size() const { return style_.font_size; }
    void set_font(ui_font* font) {
        if (font) font_manager::instance().register_font(style_.font_family, style_.font_size, font);
    }
    ui_font* get_font() const { return style_.get_effective_font(); }

    // ===== 清除 =====
    void clear() {
        text_.clear();
        cursor_pos_ = 0;
        if (on_change_) on_change_("");
    }

    // ===== 渲染 =====
    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer) return;

        const rect& r = bounds_;
        bool has_focus = focused_;
        bool is_disabled = !enabled_;

        // 颜色
        color bg = is_disabled ? style_.disabled_bg : style_.bg_color;
        color border = has_focus ? style_.focus_border_color : style_.border_color;

        // 背景
        if (bg.a > 0)
            renderer->draw_rounded_rect(r, style_.border_radius, bg, color::transparent(), 0);

        // 边框
        if (border.a > 0)
            renderer->draw_rounded_rect(r, style_.border_radius, color::transparent(), border, 1);

        // 文本绘制区域（内边距）
        rect content = {
            r.x + style_.padding_x,
            r.y + style_.padding_y,
            r.width - style_.padding_x * 2,
            r.height - style_.padding_y * 2
        };

        bool empty_text = text_.empty();
        std::string display_text = empty_text && !has_focus ? placeholder_ : text_;
        color display_color;
        if (empty_text && !has_focus)
            display_color = style_.placeholder_color;
        else
            display_color = is_disabled ? style_.disabled_text : style_.text_color;

        // 密码模式
        if (password_mode_ && !display_text.empty()) {
            std::string masked;
            for (size_t i = 0; i < display_text.size(); ++i)
                masked += "\xe2\x97\x8f";  // ● U+25CF in UTF-8
            display_text = masked;
        }

        ui_font* font = style_.get_effective_font();

        // 选中区域背景（简化：高亮整个文本区域）
        if (has_focus && sel_active_ && !display_text.empty()) {
            if (style_.selection_color.a > 0)
                renderer->draw_rect(content, style_.selection_color, color::transparent(), 0);
        }

        // 文本
        if (!display_text.empty() && display_color.a > 0 && font) {
            renderer->draw_text(display_text, {content.x, content.y}, font, display_color);
        }

        // 光标
        if (has_focus && !is_disabled && !read_only_) {
            point cursor_pos = {content.x, content.y};
            rect cursor_rect = {cursor_pos.x, cursor_pos.y, 2, content.height};
            if (style_.cursor_color.a > 0)
                renderer->draw_rect(cursor_rect, style_.cursor_color, color::transparent(), 0);
        }
    }

    // ===== 事件处理 =====
    bool on_mouse_down(ui_event& e) override {
        if (!enabled_ || !visible_) return false;
        auto* m = e.mouse();
        if (!m || !hit_test(m->x, m->y)) return false;
        focused_ = true;
        sel_active_ = false;
        cursor_timer_ = 0;
        return true;
    }

    bool on_key_down(ui_event& e) override {
        if (!enabled_ || !visible_ || !focused_ || read_only_) return false;

        auto* key = e.key();
        if (!key) return false;

        switch (key->key_code) {
        case 0x08: // Backspace
            if (cursor_pos_ > 0) {
                text_.erase(cursor_pos_ - 1, 1);
                cursor_pos_--;
                if (on_change_) on_change_(text_);
            }
            break;

        case 0x7F: case 0x2E: // Delete
            if (cursor_pos_ < (int)text_.length()) {
                text_.erase(cursor_pos_, 1);
                if (on_change_) on_change_(text_);
            }
            break;

        case 0x25: // Left Arrow
            if (cursor_pos_ > 0) cursor_pos_--;
            break;

        case 0x27: // Right Arrow
            if (cursor_pos_ < (int)text_.length()) cursor_pos_++;
            break;

        case 0x24: // Home
            cursor_pos_ = 0;
            break;

        case 0x23: // End
            cursor_pos_ = (int)text_.length();
            break;

        case 0x0D: case 0x0A: // Enter
            if (on_submit_) on_submit_(text_);
            break;

        default:
            return false;
        }
        cursor_timer_ = 0;
        return true;
    }

    bool on_text_input(ui_event& e) override {
        if (!enabled_ || !visible_ || !focused_ || read_only_) return false;

        auto* te = e.text();
        if (!te || te->text.empty()) return false;

        if (max_length_ > 0 && text_.length() >= max_length_) return true;
        if (validator_ && !validator_(te->text)) return true;

        text_.insert(cursor_pos_, te->text);
        cursor_pos_ += (int)te->text.length();
        if (on_change_) on_change_(text_);
        cursor_timer_ = 0;
        return true;
    }

    // ===== 控件类型 =====
    control_type get_type() const override { return control_type::text_input; }
    static constexpr control_type get_static_type() { return control_type::text_input; }
    static control_base* create() { return new text_input(); }

private:
    text_input_style style_;
    std::string text_;
    std::string placeholder_;
    bool password_mode_ = false;
    size_t max_length_ = 0;
    bool read_only_ = false;
    int cursor_pos_ = 0;
    bool sel_active_ = false;
    bool focused_ = false;
    int cursor_timer_ = 0;

    change_callback on_change_;
    submit_callback on_submit_;
    validator validator_;
};

} // namespace control
} // namespace ui
