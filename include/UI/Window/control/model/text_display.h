#pragma once

// 文本显示控件 - 支持打字机效果和自动换行
// 提供逐字显示、暂停/恢复、跳过等功能
// 支持多行文本自动换行

#include "../base.h"
#include "../../core/font_manager.h"
#include "../../core/text_metrics.h"
#include <functional>
#include <memory>
#include <algorithm>
#include <vector>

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
    int line_spacing = 4;  // 行间距（像素）
};

// 文本显示控件 - 支持打字机效果和自动换行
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
        // 如果启用自动换行，重新计算行布局
        if (m_word_wrap) {
            recalculate_lines();
        }
    }
    
    // 设置字体（S11: 通过 font_manager 管理）
    void set_font(ui_font* font) {
        if (font) font_manager::instance().register_font(m_style.font_family, m_style.font_size, font);
    }
    ui_font* get_font() const { return font_manager::instance().get_default_font(m_style.font_size); }
    
    // 设置样式
    void set_style(const text_style& style) { 
        m_style = style; 
        if (m_word_wrap) recalculate_lines();
    }
    const text_style& get_style() const { return m_style; }
    
    // 设置打字机速度（字符/秒）
    void set_speed(float chars_per_second) {
        m_speed = std::max(1.0f, chars_per_second);
    }
    float get_speed() const { return m_speed; }

    // ===== 自动换行功能 =====
    void set_word_wrap(bool wrap) {
        m_word_wrap = wrap;
        if (m_word_wrap && !m_full_text.empty()) {
            recalculate_lines();
        }
    }
    bool is_word_wrap() const { return m_word_wrap; }

    // 设置内边距（用于换行计算）
    void set_padding(int left, int right) {
        m_padding_left = left;
        m_padding_right = right;
        if (m_word_wrap) recalculate_lines();
    }

    // 获取当前行数
    int get_line_count() const { return static_cast<int>(m_lines.size()); }

    // 获取当前显示的行数
    int get_displayed_line_count() const {
        if (!m_word_wrap) return 1;
        // 计算已显示文本对应的行数
        return calculate_displayed_lines();
    }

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

        if (m_word_wrap) {
            render_with_wrap(renderer);
        } else {
            render_single_line(renderer);
        }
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
    float m_speed = 30.0f;
    float m_elapsed = 0.0f;
    size_t m_current_char = 0;
    bool m_complete = false;
    bool m_paused = false;
    bool m_instant_mode = false;
    bool m_started = false;
    bool m_word_wrap = false;  // 自动换行开关
    int m_padding_left = 4;
    int m_padding_right = 4;
    std::vector<std::string> m_lines;  // 换行后的文本行

    complete_callback m_on_complete;
    char_callback m_on_char;

    // 单行渲染（无换行）
    void render_single_line(ui_renderer* renderer) {
        int text_x = bounds_.x + m_padding_left;
        int font_ascent = m_style.font_size;
        int font_descent = 0;
        if (auto* font = font_manager::instance().get_default_font(m_style.font_size)) {
            font_ascent = font->get_ascent();
            font_descent = -font->get_descent();
        }
        int text_y = bounds_.y + (bounds_.height - (font_ascent + font_descent)) / 2;

        // 绘制阴影
        if (m_style.shadow_color.a > 0) {
            point shadow_pos(
                text_x + m_style.shadow_offset.x,
                text_y + m_style.shadow_offset.y
            );
            renderer->draw_text(m_displayed_text, shadow_pos, 
                font_manager::instance().get_default_font(m_style.font_size), m_style.shadow_color);
        }

        // 绘制文本
        point text_pos(text_x, text_y);
        renderer->draw_text(m_displayed_text, text_pos, 
            font_manager::instance().get_default_font(m_style.font_size), m_style.text_color);
    }

    // 多行渲染（自动换行）
    void render_with_wrap(ui_renderer* renderer) {
        // 根据已显示文本计算当前显示的行
        auto displayed_lines = split_displayed_text_to_lines();
        
        int line_height = m_style.font_size + m_style.line_spacing;
        int text_x = bounds_.x + m_padding_left;
        int text_y = bounds_.y;

        for (size_t i = 0; i < displayed_lines.size(); ++i) {
            const auto& line = displayed_lines[i];
            if (line.empty()) continue;

            int y = text_y + static_cast<int>(i) * line_height;
            
            // 绘制阴影
            if (m_style.shadow_color.a > 0) {
                point shadow_pos(
                    text_x + m_style.shadow_offset.x,
                    y + m_style.shadow_offset.y
                );
                renderer->draw_text(line, shadow_pos, 
                    font_manager::instance().get_default_font(m_style.font_size), m_style.shadow_color);
            }

            // 绘制文本
            point text_pos(text_x, y);
            renderer->draw_text(line, text_pos, 
                font_manager::instance().get_default_font(m_style.font_size), m_style.text_color);
        }
    }

    // 重新计算行布局（基于完整文本）
    void recalculate_lines() {
        m_lines.clear();
        if (m_full_text.empty() || bounds_.width <= 0) return;

        int max_width = bounds_.width - m_padding_left - m_padding_right;
        if (max_width <= 0) return;

        // 通过字体度量计算字符宽度
        auto* fnt = font_manager::instance().get_default_font(m_style.font_size);

        // 按像素宽度分割文本
        size_t pos = 0;
        while (pos < m_full_text.size()) {
            // 找到当前行的结束位置
            size_t line_end = find_line_end(pos, max_width, fnt);
            
            std::string line = m_full_text.substr(pos, line_end - pos);
            m_lines.push_back(line);
            
            pos = line_end;
            // 跳过换行符
            while (pos < m_full_text.size() && (m_full_text[pos] == '\n' || m_full_text[pos] == '\r')) {
                pos++;
            }
        }
    }

    // 找到行结束位置（考虑单词边界）
    size_t find_line_end(size_t start, int max_width, ui_font* fnt) {
        size_t end = start;
        size_t last_word_boundary = start;
        int current_width = 0;

        while (end < m_full_text.size()) {
            char c = m_full_text[end];
            
            // 遇到换行符，结束当前行
            if (c == '\n' || c == '\r') {
                return end;
            }

            // 通过字体度量计算字符宽度
            int char_w = text_metrics::char_width(fnt, c, m_style.font_size);
            current_width += char_w;

            // 超出宽度限制
            if (current_width > max_width) {
                // 如果有单词边界，在边界处换行
                if (last_word_boundary > start) {
                    return last_word_boundary;
                }
                // 否则强制换行
                return end;
            }

            // 记录单词边界（空格或标点）
            if (c == ' ' || c == '\t' || is_punctuation(c)) {
                last_word_boundary = end + 1;
            }

            end++;
        }

        return end;
    }

    // 将已显示文本分割成行
    std::vector<std::string> split_displayed_text_to_lines() {
        if (!m_word_wrap || m_displayed_text.empty()) {
            return {m_displayed_text};
        }

        // 使用预先计算的行布局，截取已显示部分
        std::vector<std::string> result;
        size_t displayed_len = m_displayed_text.size();
        size_t accumulated = 0;

        for (const auto& line : m_lines) {
            if (accumulated >= displayed_len) break;
            
            size_t line_len = line.size();
            if (accumulated + line_len <= displayed_len) {
                result.push_back(line);
                accumulated += line_len;
            } else {
                // 部分行
                result.push_back(m_displayed_text.substr(accumulated, displayed_len - accumulated));
                break;
            }
        }

        return result;
    }

    // 计算已显示的行数
    int calculate_displayed_lines() const {
        size_t displayed_len = m_displayed_text.size();
        size_t accumulated = 0;
        int count = 0;

        for (const auto& line : m_lines) {
            if (accumulated >= displayed_len) break;
            accumulated += line.size();
            count++;
        }

        return count;
    }

    // 辅助函数：判断是否为 ASCII 字符
    static bool is_ascii(char c) {
        return (static_cast<unsigned char>(c) & 0x80) == 0;
    }

    // 辅助函数：判断是否为标点符号
    static bool is_punctuation(char c) {
        static const char* puncts = ".,;:!?\"'()[]{}<>-/";
        for (const char* p = puncts; *p; ++p) {
            if (c == *p) return true;
        }
        return false;
    }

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
