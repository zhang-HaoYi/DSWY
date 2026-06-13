/**
 * @file text_input.h
 * @brief 文本输入框控件（Header-only）
 * 
 * 支持：
 * - 单行文本输入
 * - 光标显示和移动
 * - 选择和删除
 * - 焦点管理
 */

#pragma once

#include <string>
#include <functional>
#include "../core/ui_types.h"

namespace ui {

/**
 * @brief 文本输入框控件
 */
class text_input {
public:
    using on_change_callback = std::function<void(const std::string&)>;
    using on_submit_callback = std::function<void(const std::string&)>;
    
    // 样式
    struct style {
        uint32_t bg_color = 0xFFFFFFFF;           // 背景色（白色）
        uint32_t border_color = 0xFFBDBDBD;       // 边框色（灰色）
        uint32_t border_color_focused = 0xFF2196F3; // 焦点边框色（蓝色）
        uint32_t text_color = 0xFF212121;         // 文字色（深灰）
        uint32_t placeholder_color = 0xFF9E9E9E;  // 占位符色（浅灰）
        uint32_t cursor_color = 0xFF212121;       // 光标色
        uint32_t selection_color = 0x332196F3;    // 选中背景色（半透明蓝）
        int border_width = 1;
        int padding = 8;
    };
    
private:
    rect bounds_;
    std::string text_;
    std::string placeholder_;
    style style_;
    
    bool focused_ = false;
    int cursor_pos_ = 0;          // 光标位置（字符索引）
    int selection_start_ = -1;    // 选择开始位置（-1 表示无选择）
    
    bool cursor_visible_ = true;  // 光标闪烁
    uint32_t cursor_timer_ = 0;
    
    on_change_callback on_change_;
    on_submit_callback on_submit_;
    
    // 最大长度限制
    size_t max_length_ = 256;
    
    // 只读模式
    bool read_only_ = false;
    
public:
    text_input() = default;
    
    text_input(const rect& bounds, const std::string& placeholder = "")
        : bounds_(bounds), placeholder_(placeholder) {}
    
    // ===== 属性设置 =====
    
    void set_bounds(const rect& bounds) { bounds_ = bounds; }
    void set_text(const std::string& text) { 
        text_ = text; 
        cursor_pos_ = static_cast<int>(text.length());
    }
    void set_placeholder(const std::string& placeholder) { placeholder_ = placeholder; }
    void set_style(const style& s) { style_ = s; }
    void set_max_length(size_t len) { max_length_ = len; }
    void set_read_only(bool ro) { read_only_ = ro; }
    
    void set_on_change(on_change_callback cb) { on_change_ = std::move(cb); }
    void set_on_submit(on_submit_callback cb) { on_submit_ = std::move(cb); }
    
    // ===== 属性获取 =====
    
    const rect& get_bounds() const { return bounds_; }
    const std::string& get_text() const { return text_; }
    bool is_focused() const { return focused_; }
    bool is_empty() const { return text_.empty(); }
    
    // ===== 状态管理 =====
    
    void focus() { 
        focused_ = true; 
        cursor_visible_ = true;
        cursor_timer_ = 0;
    }
    
    void blur() { 
        focused_ = false; 
        selection_start_ = -1;
    }
    
    void clear() {
        text_.clear();
        cursor_pos_ = 0;
        selection_start_ = -1;
        if (on_change_) on_change_(text_);
    }
    
    // ===== 事件处理 =====
    
    /**
     * @brief 处理鼠标点击
     * @return true 如果点击在输入框内
     */
    bool handle_mouse_down(int mx, int my) {
        if (bounds_.contains(mx, my)) {
            focus();
            // 计算点击位置的字符索引
            cursor_pos_ = get_char_index_at(mx);
            selection_start_ = -1;  // 清除选择
            return true;
        } else {
            blur();
            return false;
        }
    }
    
    /**
     * @brief 处理键盘字符输入
     */
    void handle_char_input(char c) {
        if (!focused_ || read_only_) return;
        
        // 过滤不可打印字符
        if (c < 32 || c > 126) return;
        
        // 检查长度限制
        if (text_.length() >= max_length_) return;
        
        // 删除选中内容
        if (selection_start_ >= 0) {
            delete_selection();
        }
        
        // 插入字符
        text_.insert(cursor_pos_, 1, c);
        cursor_pos_++;
        
        if (on_change_) on_change_(text_);
    }
    
    /**
     * @brief 处理 UTF-8 字符输入
     */
    void handle_utf8_input(const char* utf8_str) {
        if (!focused_ || read_only_ || !utf8_str) return;
        
        // 检查长度限制
        if (text_.length() >= max_length_) return;
        
        // 删除选中内容
        if (selection_start_ >= 0) {
            delete_selection();
        }
        
        // 插入 UTF-8 字符串
        text_.insert(cursor_pos_, utf8_str);
        cursor_pos_ += static_cast<int>(std::string(utf8_str).length());
        
        if (on_change_) on_change_(text_);
    }
    
    /**
     * @brief 处理按键
     * @param keycode SDL keycode
     * @return true 如果按键被处理
     */
    bool handle_key_down(int keycode) {
        if (!focused_) return false;
        
        switch (keycode) {
            case 8:   // Backspace
                if (read_only_) return true;
                if (selection_start_ >= 0) {
                    delete_selection();
                } else if (cursor_pos_ > 0) {
                    // 删除前一个字符（支持 UTF-8）
                    int prev_pos = prev_char_pos(cursor_pos_);
                    text_.erase(prev_pos, cursor_pos_ - prev_pos);
                    cursor_pos_ = prev_pos;
                    if (on_change_) on_change_(text_);
                }
                return true;
                
            case 127: // Delete
                if (read_only_) return true;
                if (selection_start_ >= 0) {
                    delete_selection();
                } else if (cursor_pos_ < static_cast<int>(text_.length())) {
                    // 删除后一个字符（支持 UTF-8）
                    int next_pos = next_char_pos(cursor_pos_);
                    text_.erase(cursor_pos_, next_pos - cursor_pos_);
                    if (on_change_) on_change_(text_);
                }
                return true;
                
            case 13:  // Enter
                if (on_submit_) on_submit_(text_);
                blur();
                return true;
                
            case 27:  // Escape
                blur();
                return true;
                
            case 1073741904: // Left arrow
                if (cursor_pos_ > 0) {
                    cursor_pos_ = prev_char_pos(cursor_pos_);
                }
                return true;
                
            case 1073741906: // Up arrow
                cursor_pos_ = 0;
                return true;
                
            case 1073741903: // Right arrow
                if (cursor_pos_ < static_cast<int>(text_.length())) {
                    cursor_pos_ = next_char_pos(cursor_pos_);
                }
                return true;
                
            case 1073741905: // Down arrow
                cursor_pos_ = static_cast<int>(text_.length());
                return true;
                
            default:
                return false;
        }
    }
    
    /**
     * @brief 更新光标闪烁
     */
    void update(uint32_t delta_ms) {
        if (!focused_) return;
        
        cursor_timer_ += delta_ms;
        if (cursor_timer_ >= 500) {
            cursor_timer_ = 0;
            cursor_visible_ = !cursor_visible_;
        }
    }
    
    // ===== 渲染 =====
    
    /**
     * @brief 渲染输入框
     * @param renderer UI 渲染器
     * @param font 字体
     */
    void render(ui_renderer* renderer, ui_font* font) {
        if (!renderer) return;
        
        // 背景
        color bg = color::from_hex(style_.bg_color);
        color border = color::from_hex(focused_ ? style_.border_color_focused : style_.border_color);
        renderer->draw_rect(bounds_, bg, border, style_.border_width);
        
        // 文本区域
        int text_x = bounds_.x + style_.padding;
        int text_y = bounds_.y + (bounds_.height - 16) / 2;  // 假设字体高度 16
        int text_max_width = bounds_.width - style_.padding * 2;
        
        // 绘制文本或占位符
        if (!text_.empty()) {
            color text_color = color::from_hex(style_.text_color);
            renderer->draw_text(text_, point(text_x, text_y), font, text_color);
        } else if (!placeholder_.empty() && !focused_) {
            color placeholder_color = color::from_hex(style_.placeholder_color);
            renderer->draw_text(placeholder_, point(text_x, text_y), font, placeholder_color);
        }
        
        // 绘制光标
        if (focused_ && cursor_visible_ && !read_only_) {
            int cursor_x = text_x + get_cursor_pixel_pos(font);
            renderer->draw_line(
                point(cursor_x, text_y),
                point(cursor_x, text_y + 16),
                color::from_hex(style_.cursor_color)
            );
        }
    }
    
private:
    // 获取光标像素位置
    int get_cursor_pixel_pos(ui_font* font) {
        if (cursor_pos_ == 0 || !font) return 0;
        
        // 简化计算：假设每个字符平均宽度为 8 像素
        // 实际应该使用 font->get_text_size()
        std::string prefix = text_.substr(0, cursor_pos_);
        return static_cast<int>(prefix.length() * 8);  // 粗略估计
    }
    
    // 获取点击位置的字符索引
    int get_char_index_at(int pixel_x) {
        int text_x = bounds_.x + style_.padding;
        int rel_x = pixel_x - text_x;
        
        if (rel_x <= 0) return 0;
        
        // 简化计算：假设每个字符平均宽度为 8 像素
        int char_idx = rel_x / 8;
        if (char_idx > static_cast<int>(text_.length())) {
            char_idx = static_cast<int>(text_.length());
        }
        return char_idx;
    }
    
    // UTF-8 前一个字符位置
    int prev_char_pos(int pos) {
        if (pos <= 0) return 0;
        int p = pos - 1;
        // 跳过 UTF-8 连续字节（10xxxxxx）
        while (p > 0 && (text_[p] & 0xC0) == 0x80) {
            p--;
        }
        return p;
    }
    
    // UTF-8 后一个字符位置
    int next_char_pos(int pos) {
        if (pos >= static_cast<int>(text_.length())) return pos;
        int p = pos + 1;
        // 跳过 UTF-8 连续字节
        while (p < static_cast<int>(text_.length()) && (text_[p] & 0xC0) == 0x80) {
            p++;
        }
        return p;
    }
    
    // 删除选中内容
    void delete_selection() {
        if (selection_start_ < 0) return;
        
        int start = std::min(selection_start_, cursor_pos_);
        int end = std::max(selection_start_, cursor_pos_);
        text_.erase(start, end - start);
        cursor_pos_ = start;
        selection_start_ = -1;
        
        if (on_change_) on_change_(text_);
    }
};

} // namespace ui
