// SPDX-License-Identifier: MIT
// My_lib Window UI 控件 - 文本输入框
// v3.1: 添加闪烁光标、修复中文输入支持
// 支持占位文本、密码模式、最大长度、键盘导航、UTF-8字符计数

#pragma once
#include <string>
#include <functional>
#include <algorithm>
#include "../core/ui_types.h"
#include "../core/font_manager.h"
#include "../core/ui_event.h"
#include "base.h"
#include <SDL2/SDL.h>

namespace ui {
namespace control {

// UTF-8 辅助函数：计算字符串中的 Unicode 字符数
inline size_t utf8_char_count(const std::string& str) {
    size_t count = 0;
    size_t i = 0;
    while (i < str.size()) {
        unsigned char c = static_cast<unsigned char>(str[i]);
        // 根据首字节判断字符长度
        if ((c & 0x80) == 0) i += 1;       // 单字节 ASCII
        else if ((c & 0xE0) == 0xC0) i += 2; // 双字节
        else if ((c & 0xF0) == 0xE0) i += 3; // 三字节（中文）
        else if ((c & 0xF8) == 0xF0) i += 4; // 四字节
        else i += 1; // 无效字节，跳过
        count++;
    }
    return count;
}

// UTF-8 辅助函数：将字符索引转换为字节索引
inline size_t utf8_char_to_byte_index(const std::string& str, size_t char_index) {
    size_t char_count = 0;
    size_t i = 0;
    while (i < str.size() && char_count < char_index) {
        unsigned char c = static_cast<unsigned char>(str[i]);
        if ((c & 0x80) == 0) i += 1;
        else if ((c & 0xE0) == 0xC0) i += 2;
        else if ((c & 0xF0) == 0xE0) i += 3;
        else if ((c & 0xF8) == 0xF0) i += 4;
        else i += 1;
        char_count++;
    }
    return i;
}

// UTF-8 辅助函数：获取指定字节位置处的字符字节长度
inline size_t utf8_char_byte_length_at(const std::string& str, size_t byte_index) {
    if (byte_index >= str.size()) return 0;
    unsigned char c = static_cast<unsigned char>(str[byte_index]);
    if ((c & 0x80) == 0) return 1;
    else if ((c & 0xE0) == 0xC0) return 2;
    else if ((c & 0xF0) == 0xE0) return 3;
    else if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}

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

    // 光标闪烁参数
    float cursor_blink_interval = 0.5f; // 闪烁周期（秒）
    int cursor_width = 2;               // 光标宽度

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
        // max_length_ 现在按字符数限制
        if (max_length_ > 0) {
            size_t char_count = utf8_char_count(filtered);
            if (char_count > max_length_) {
                // 截断到 max_length_ 个字符
                size_t byte_idx = utf8_char_to_byte_index(filtered, max_length_);
                filtered = filtered.substr(0, byte_idx);
            }
        }
        text_ = filtered;
        cursor_char_pos_ = static_cast<int>(utf8_char_count(text_));
        reset_cursor_blink();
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
    bool is_focusable() const override { return true; }
    void set_focused(bool focus) override {
        focused_ = focus;
        if (focus) {
            reset_cursor_blink(); // 获得焦点时重置光标闪烁
        }
    }
    bool is_focused() const override { return focused_; }

    // ===== 样式 =====
    void set_style(const text_input_style& s) { style_ = s; }
    const text_input_style& get_style() const { return style_; }

    // ===== 字体设置 =====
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
        cursor_char_pos_ = 0;
        reset_cursor_blink();
        if (on_change_) on_change_("");
    }

    // ===== 更新（光标闪烁） =====
    void update(float delta_time) override {
        if (!focused_ || !enabled_ || read_only_) return;

        // 更新光标闪烁计时器
        cursor_blink_timer_ += delta_time;
        if (cursor_blink_timer_ >= style_.cursor_blink_interval) {
            cursor_blink_timer_ = 0.0f;
            cursor_visible_ = !cursor_visible_; // 切换可见性
        }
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

        // 密码模式：生成遮罩字符（按字符数）
        if (password_mode_ && !display_text.empty()) {
            size_t char_count = utf8_char_count(display_text);
            std::string masked;
            for (size_t i = 0; i < char_count; ++i)
                masked += "\xe2\x97\x8f";  // ● U+25CF in UTF-8
            display_text = masked;
        }

        ui_font* font = style_.get_effective_font();

        // 选中区域背景（简化：高亮整个文本区域）
        if (has_focus && sel_active_ && !display_text.empty()) {
            if (style_.selection_color.a > 0)
                renderer->draw_rect(content, style_.selection_color, color::transparent(), 0);
        }

        // 计算光标 X 坐标（基于光标位置前的文本宽度）
        int cursor_x = content.x;
        if (font && cursor_char_pos_ > 0 && !text_.empty()) {
            // 获取光标位置前的文本（字节索引）
            size_t byte_idx = utf8_char_to_byte_index(text_, cursor_char_pos_);
            std::string text_before_cursor = text_.substr(0, byte_idx);
            
            // 密码模式下需要计算遮罩文本宽度
            if (password_mode_) {
                size_t char_count = utf8_char_count(text_before_cursor);
                std::string masked;
                for (size_t i = 0; i < char_count; ++i)
                    masked += "\xe2\x97\x8f";
                text_before_cursor = masked;
            }
            
            // 使用字体测量文本宽度（假设有 measure_text 方法）
            // 如果没有，则估算：每个字符大约 font_size 宽度
            cursor_x = content.x + static_cast<int>(text_before_cursor.length() * style_.font_size * 0.6f);
        }

        // 文本
        if (!display_text.empty() && display_color.a > 0 && font) {
            renderer->draw_text(display_text, {content.x, content.y}, font, display_color);
        }

        // 光标（闪烁）
        if (has_focus && !is_disabled && !read_only_ && cursor_visible_) {
            rect cursor_rect = {cursor_x, content.y, style_.cursor_width, content.height};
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
        reset_cursor_blink();
        return true;
    }

    bool on_key_down(ui_event& e) override {
        if (!enabled_ || !visible_ || !focused_ || read_only_) return false;

        auto* key = e.key();
        if (!key) return false;

        // Ctrl+V 粘贴
        bool ctrl = (key->modifiers & static_cast<int>(ui_key_mod::ctrl)) != 0;
        if (ctrl && key->key_code == static_cast<int>(ui_key_code::v)) {
            const char* clip = SDL_GetClipboardText();
            if (clip && clip[0] != '\0') {
                std::string paste(clip);
                size_t byte_idx = utf8_char_to_byte_index(text_, cursor_char_pos_);
                text_.insert(byte_idx, paste);
                cursor_char_pos_ += static_cast<int>(utf8_char_count(paste));
                reset_cursor_blink();
                if (on_change_) on_change_(text_);
            }
            return true;
        }

        size_t total_chars = utf8_char_count(text_);

        switch (static_cast<ui_key_code>(key->key_code)) {
        case ui_key_code::backspace: // Backspace - 删除光标前一个字符
            if (cursor_char_pos_ > 0) {
                // 找到要删除字符的字节位置和长度
                size_t byte_idx = utf8_char_to_byte_index(text_, cursor_char_pos_ - 1);
                size_t char_len = utf8_char_byte_length_at(text_, byte_idx);
                text_.erase(byte_idx, char_len);
                cursor_char_pos_--;
                reset_cursor_blink();
                if (on_change_) on_change_(text_);
            }
            break;

        case ui_key_code::delete_key: // Delete - 删除光标后一个字符
            if (cursor_char_pos_ < static_cast<int>(total_chars)) {
                // 找到要删除字符的字节位置和长度
                size_t byte_idx = utf8_char_to_byte_index(text_, cursor_char_pos_);
                size_t char_len = utf8_char_byte_length_at(text_, byte_idx);
                text_.erase(byte_idx, char_len);
                reset_cursor_blink();
                if (on_change_) on_change_(text_);
            }
            break;

        case ui_key_code::left: // 左箭头 - 移动光标
            if (cursor_char_pos_ > 0) cursor_char_pos_--;
            reset_cursor_blink();
            break;

        case ui_key_code::right: // 右箭头 - 移动光标
            if (cursor_char_pos_ < static_cast<int>(total_chars)) cursor_char_pos_++;
            reset_cursor_blink();
            break;

        case ui_key_code::home: // Home - 移到开头
            cursor_char_pos_ = 0;
            reset_cursor_blink();
            break;

        case ui_key_code::end: // End - 移到末尾
            cursor_char_pos_ = static_cast<int>(total_chars);
            reset_cursor_blink();
            break;

        case ui_key_code::enter: // Enter - 提交
            if (on_submit_) on_submit_(text_);
            break;

        default:
            return false;
        }
        return true;
    }

    bool on_text_input(ui_event& e) override {
        if (!enabled_ || !visible_ || !focused_ || read_only_) return false;

        auto* te = e.text();
        if (!te || te->text.empty()) return false;

        // 检查字符数限制
        size_t current_chars = utf8_char_count(text_);
        size_t input_chars = utf8_char_count(te->text);
        if (max_length_ > 0 && current_chars + input_chars > max_length_) return true;
        
        if (validator_ && !validator_(te->text)) return true;

        // 在光标位置插入文本（字节索引）
        size_t byte_idx = utf8_char_to_byte_index(text_, cursor_char_pos_);
        text_.insert(byte_idx, te->text);
        cursor_char_pos_ += static_cast<int>(input_chars);
        reset_cursor_blink();
        if (on_change_) on_change_(text_);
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
    size_t max_length_ = 0;      // 最大字符数（按 Unicode 字符计数）
    bool read_only_ = false;
    int cursor_char_pos_ = 0;    // 光标位置（字符索引，而非字节索引）
    bool sel_active_ = false;
    bool focused_ = false;

    // 光标闪烁相关
    float cursor_blink_timer_ = 0.0f;
    bool cursor_visible_ = true;

    change_callback on_change_;
    submit_callback on_submit_;
    validator validator_;

    // 重置光标闪烁（输入或移动光标时调用）
    void reset_cursor_blink() {
        cursor_blink_timer_ = 0.0f;
        cursor_visible_ = true; // 操作后光标立即显示
    }
};

} // namespace control
} // namespace ui