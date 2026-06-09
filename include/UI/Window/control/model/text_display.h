#pragma once

// 文本显示控件 - 支持打字机效果
// 提供逐字显示、暂停/恢复、跳过等功能

#include "../base.h"
#include "../../core/font_manager.h"
#include <functional>
#include <memory>
#include <algorithm>

namespace ui {
namespace control {

// 文本样式结构
struct text_style {
    std::string font_family;
    int font_size = 24;
    color text_color = color::white();
    color outline_color = color::black();
    int outline_width = 0;
    color shadow_color = color::transparent();
    point shadow_offset = {2, 2};
    bool bold = false;
    bool italic = false;
};

// 文本显示控件 - 支持打字机效果
class text_display : public control_base {
public:
    using complete_callback = std::function<void()>;
    using char_callback = std::function<void(char32_t)>;

    static constexpr control_type get_static_type() {
        return control_type::text_display;
    }
    
    static control_base* create() { return new text_display(); }

    text_display() = default;
    ~text_display() override = default;

    // 控件类型
    control_type get_type() const override { return control_type::text_display; }

    // 设置文本
    void set_text(const std::string& text) override {
        m_full_text = text;
        m_displayed_text.clear();
        m_current_char = 0;
        m_elapsed = 0.0f;
        m_complete = false;
        m_started = false;
    }
    
    // 设置字体（S11: 通过 font_manager 管理）
    void set_font(ui_font* font) {
        if (font) font_manager::instance().register_font(m_style.font_family, m_style.font_size, font);
    }
    ui_font* get_font() const { return font_manager::instance().get_default_font(m_style.font_size); }
    
    // 设置样式
    void set_style(const text_style& style) { m_style = style; }
    const text_style& get_style() const { return m_style; }
    
    // 设置打字机速度（字符/秒）
    void set_speed(float chars_per_second) {
        m_speed = std::max(1.0f, chars_per_second);
    }
    float get_speed() const { return m_speed; }

    // 控制方法
    void start() {
        if (m_full_text.empty()) {
            m_complete = true;
            return;
        }

        m_started = true;
        m_paused = false;
        m_complete = false;
        m_displayed_text.clear();
        m_current_char = 0;
        m_elapsed = 0.0f;

        if (m_instant_mode) {
            m_displayed_text = m_full_text;
            m_current_char = m_full_text.size();
            m_complete = true;
            if (m_on_complete) {
                m_on_complete();
            }
        }
    }

    void skip() {
        if (m_complete) {
            return;
        }

        m_displayed_text = m_full_text;
        m_current_char = m_full_text.size();
        m_complete = true;

        if (m_on_complete) {
            m_on_complete();
        }
    }

    void pause() { m_paused = true; }
    void resume() { m_paused = false; }

    void reset() {
        m_displayed_text.clear();
        m_current_char = 0;
        m_elapsed = 0.0f;
        m_complete = false;
        m_started = false;
        m_paused = false;
    }

    // 更新（每帧调用）
    void update(float delta_time) {
        if (!m_started || m_paused || m_complete || m_full_text.empty()) {
            return;
        }

        m_elapsed += delta_time;

        float interval = 1.0f / m_speed;
        size_t chars_to_show = static_cast<size_t>(m_elapsed / interval);

        while (m_current_char < m_full_text.size() && chars_to_show > 0) {
            size_t char_len = get_char_length(m_current_char);
            
            if (m_current_char + char_len <= m_full_text.size()) {
                m_displayed_text += m_full_text.substr(m_current_char, char_len);
                
                if (m_on_char) {
                    char32_t ch = get_next_char(m_current_char);
                    m_on_char(ch);
                }
            }
            
            m_current_char += char_len;
            chars_to_show--;
        }

        if (m_current_char >= m_full_text.size()) {
            m_complete = true;
            m_displayed_text = m_full_text;
            
            if (m_on_complete) {
                m_on_complete();
            }
        }
    }

    // 渲染
    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer || m_displayed_text.empty()) {
            return;
        }

        // 计算文本位置
        int text_x = bounds_.x + 4;
        int text_y = bounds_.y + (bounds_.height - m_style.font_size) / 2;

        // 绘制阴影
        if (m_style.shadow_color.a > 0) {
            point shadow_pos(
                text_x + m_style.shadow_offset.x,
                text_y + m_style.shadow_offset.y
            );
            renderer->draw_text(m_displayed_text, shadow_pos, font_manager::instance().get_default_font(m_style.font_size), m_style.shadow_color);
        }

        // 绘制文本
        point text_pos(text_x, text_y);
        renderer->draw_text(m_displayed_text, text_pos, font_manager::instance().get_default_font(m_style.font_size), m_style.text_color);
    }

    // 状态查询
    bool is_complete() const { return m_complete; }
    bool is_paused() const { return m_paused; }
    bool is_empty() const { return m_full_text.empty(); }
    bool is_started() const { return m_started; }

    // 获取当前显示的文本
    const std::string& get_displayed_text() const { return m_displayed_text; }
    
    // 获取完整文本
    const std::string& get_full_text() const { return m_full_text; }
    
    // 获取进度（0.0 - 1.0）
    float get_progress() const {
        if (m_full_text.empty()) {
            return 1.0f;
        }
        return static_cast<float>(m_current_char) / static_cast<float>(m_full_text.size());
    }

    // 回调设置
    void set_on_complete(complete_callback callback) { m_on_complete = callback; }
    void set_on_char(char_callback callback) { m_on_char = callback; }

    // 即时模式（跳过打字机效果）
    void set_instant_mode(bool instant) { m_instant_mode = instant; }
    bool is_instant_mode() const { return m_instant_mode; }

private:
    std::string m_full_text;
    std::string m_displayed_text;
    text_style m_style;
};

    float m_speed = 30.0f;
    float m_elapsed = 0.0f;
    size_t m_current_char = 0;
    bool m_complete = false;
    bool m_paused = false;
    bool m_instant_mode = false;
    bool m_started = false;

    complete_callback m_on_complete;
    char_callback m_on_char;

    // UTF-8辅助方法：获取下一个Unicode字符
    char32_t get_next_char(size_t pos) const {
        if (pos >= m_full_text.size()) {
            return 0;
        }

        unsigned char c = static_cast<unsigned char>(m_full_text[pos]);

        // ASCII字符
        if ((c & 0x80) == 0) {
            return static_cast<char32_t>(c);
        }

        // 2字节UTF-8
        if ((c & 0xE0) == 0xC0) {
            if (pos + 1 >= m_full_text.size()) return static_cast<char32_t>(c);
            char32_t ch = (c & 0x1F) << 6;
            ch |= (static_cast<unsigned char>(m_full_text[pos + 1]) & 0x3F);
            return ch;
        }

        // 3字节UTF-8
        if ((c & 0xF0) == 0xE0) {
            if (pos + 2 >= m_full_text.size()) return static_cast<char32_t>(c);
            char32_t ch = (c & 0x0F) << 12;
            ch |= (static_cast<unsigned char>(m_full_text[pos + 1]) & 0x3F) << 6;
            ch |= (static_cast<unsigned char>(m_full_text[pos + 2]) & 0x3F);
            return ch;
        }

        // 4字节UTF-8
        if ((c & 0xF8) == 0xF0) {
            if (pos + 3 >= m_full_text.size()) return static_cast<char32_t>(c);
            char32_t ch = (c & 0x07) << 18;
            ch |= (static_cast<unsigned char>(m_full_text[pos + 1]) & 0x3F) << 12;
            ch |= (static_cast<unsigned char>(m_full_text[pos + 2]) & 0x3F) << 6;
            ch |= (static_cast<unsigned char>(m_full_text[pos + 3]) & 0x3F);
            return ch;
        }

        return static_cast<char32_t>(c);
    }

    // UTF-8辅助方法：获取字符字节长度
    size_t get_char_length(size_t pos) const {
        if (pos >= m_full_text.size()) {
            return 1;
        }

        unsigned char c = static_cast<unsigned char>(m_full_text[pos]);

        // ASCII字符
        if ((c & 0x80) == 0) {
            return 1;
        }

        // 2字节UTF-8
        if ((c & 0xE0) == 0xC0) {
            return 2;
        }

        // 3字节UTF-8
        if ((c & 0xF0) == 0xE0) {
            return 3;
        }

        // 4字节UTF-8
        if ((c & 0xF8) == 0xF0) {
            return 4;
        }

        return 1;
    }
};

} // namespace control
} // namespace ui
