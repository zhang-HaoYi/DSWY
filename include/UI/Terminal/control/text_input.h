#pragma once

/**
 * @file text_input.h
 * @brief 文本输入控件
 *
 * 提供交互式文本输入功能，支持光标移动、插入/删除、密码模式、占位符
 * 终端原始模式和按键读取委托给 terminal_ui_manager 统一管理
 */

#include "../types.h"
#include "../color.h"
#include "../canvas.h"
#include "../primitives.h"
#include "../terminal_ui.h"
#include "../text_utils.h"
#include <string>
#include <string_view>
#include <functional>
#include <vector>
#include <chrono>
#include <thread>

namespace ui {
namespace terminal {

struct text_input_config {
    std::string initial_value;
    size_t max_length = 256;
    bool password_mode = false;
    char32_t password_char = U'*';
    std::string placeholder;
    std::function<bool(char32_t)> validator;
    std::function<void(const std::string&)> on_complete;
    std::function<void(const std::string&)> on_change;

    terminal_color foreground = terminal_color::default_color();
    terminal_color background = terminal_color::default_color();
    terminal_color cursor_fg = colors::opencode::bg;
    terminal_color cursor_bg = colors::opencode::accent;
    terminal_color placeholder_fg = colors::opencode::dim;
    terminal_color border_fg = colors::opencode::border;

    border_style border = border_style::single;
    bool show_border = true;
    int cursor_blink_interval_ms = 500;
};

struct text_input_result {
    bool confirmed = false;
    bool cancelled = false;
    std::string text;
};

class text_input {
public:
    text_input(const rect& area, const text_input_config& config = {})
        : area_(area), config_(config) {

        if (!config_.initial_value.empty())
            set_text(config_.initial_value);

        adjust_scroll();
    }

    text_input(const text_input&) = delete;
    text_input& operator=(const text_input&) = delete;
    text_input(text_input&&) = default;
    text_input& operator=(text_input&&) = default;

    void set_text(const std::string& text) {
        text_ = text_utils::to_utf32(text);
        cursor_pos_ = text_.size();
        adjust_scroll();
        if (config_.on_change) config_.on_change(get_text());
    }

    std::string get_text() const {
        return text_utils::to_utf8(text_);
    }

    void clear() {
        text_.clear();
        cursor_pos_ = 0;
        scroll_offset_ = 0;
        if (config_.on_change) config_.on_change(get_text());
    }

    void set_cursor_position(size_t pos) {
        cursor_pos_ = std::min(pos, text_.size());
        adjust_scroll();
    }

    size_t get_cursor_position() const { return cursor_pos_; }

    void render(canvas& cvs) {
        if (area_.is_empty()) return;

        if (config_.show_border)
            cvs.draw_border(area_, config_.border, config_.border_fg, config_.background);

        rect content_area = get_content_area();
        if (content_area.is_empty()) return;

        // 填充背景
        for (int y = content_area.y; y < content_area.y + content_area.height; ++y)
            for (int x = content_area.x; x < content_area.x + content_area.width; ++x)
                cvs.set_cell(x, y, cell{U' ', config_.foreground, config_.background});

        if (text_.empty() && !config_.placeholder.empty()) {
            cvs.draw_text_bounded(content_area.x, content_area.y, content_area.width,
                                  config_.placeholder, config_.placeholder_fg, config_.background);
        } else {
            std::u32string display_text = get_display_text();
            int skip_w = scroll_offset_;
            size_t start = 0;

            if (skip_w > 0) {
                int w = 0;
                for (size_t i = 0; i < display_text.size(); ++i) {
                    w += text_utils::char_width(display_text[i]);
                    if (w > skip_w) { start = i; break; }
                }
            }

            std::u32string visible;
            int vw = 0;
            for (size_t i = start; i < display_text.size() && vw < content_area.width; ++i) {
                int cw = text_utils::char_width(display_text[i]);
                if (vw + cw > content_area.width) break;
                visible += display_text[i];
                vw += cw;
            }

            cvs.draw_text(content_area.x, content_area.y, visible,
                          config_.foreground, config_.background);
        }

        // 光标
        if (cursor_visible_) {
            int cx = content_area.x + get_cursor_screen_x();
            int cy = content_area.y;
            if (cx < content_area.x + content_area.width) {
                char32_t ch = U' ';
                if (!text_.empty() && cursor_pos_ < text_.size())
                    ch = get_display_char(text_[cursor_pos_]);
                cvs.set_cell(cx, cy, cell{ch, config_.cursor_fg, config_.cursor_bg});
            }
        }
    }

    bool handle_key(int key) {
        if (key == KEY_ENTER) {
            if (config_.on_complete) config_.on_complete(get_text());
            return true;
        }
        if (key == KEY_ESC) return true;
        if (key == KEY_BACKSPACE) { delete_char_before(); return false; }
        if (key == KEY_DELETE) { delete_char_after(); return false; }
        if (key == KEY_LEFT) { move_cursor_left(); return false; }
        if (key == KEY_RIGHT) { move_cursor_right(); return false; }
        if (key == KEY_HOME) { move_cursor_home(); return false; }
        if (key == KEY_END) { move_cursor_end(); return false; }

        // ASCII 可打印字符和 Unicode 字符
        if ((key >= 32 && key < 127) || (key >= 0x100 && key < 0x110000))
            insert_char(static_cast<char32_t>(key));
        return false;
    }

    text_input_result run(int screen_x = 0, int screen_y = 0) {
        auto& ui = terminal_ui_manager::instance();

        if (!ui.enable_raw_mode())
            return fallback_run();

        canvas cvs(area_.width, area_.height);
        auto last_blink = std::chrono::steady_clock::now();
        cursor_visible_ = true;

        text_input_result result;

        while (true) {
            if (ui.check_terminal_resize()) {
                auto sz = ui.get_terminal_size();
                area_.x = 0;
                area_.y = area_.y;
                area_.width = sz.width;
                cvs = canvas(area_.width, area_.height);
                adjust_scroll();
            }
            auto now = std::chrono::steady_clock::now();
            if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_blink).count()
                >= config_.cursor_blink_interval_ms) {
                cursor_visible_ = !cursor_visible_;
                last_blink = now;
            }

            cvs.clear();
            render(cvs);
            cvs.render_at(screen_x, screen_y);
            std::cout.flush();

            int key = ui.read_key_nowait();
            if (key != ui.KEY_NONE) {
                if (key == KEY_ENTER) {
                    result.confirmed = true;
                    result.text = get_text();
                    if (config_.on_complete) config_.on_complete(result.text);
                    ui.disable_raw_mode();
                    return result;
                }

                if (key == KEY_ESC) {
                    result.cancelled = true;
                    result.text = get_text();
                    ui.disable_raw_mode();
                    return result;
                }

                if (key >= 0) {
                    handle_key(key);
                    cursor_visible_ = true;
                    last_blink = now;
                }
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
    }

    void set_cursor_visible(bool v) { cursor_visible_ = v; }
    void toggle_cursor() { cursor_visible_ = !cursor_visible_; }

    // ---- 键码常量（与 terminal_ui_manager 保持一致） ----
    static constexpr int KEY_ENTER     = '\r';   // 13
    static constexpr int KEY_ESC       = '\x1b'; // 27
    static constexpr int KEY_BACKSPACE = '\b';   // 8
    static constexpr int KEY_DELETE    = 0x0104;
    static constexpr int KEY_LEFT      = 0x0102;
    static constexpr int KEY_RIGHT     = 0x0103;
    static constexpr int KEY_HOME      = 0x0105;
    static constexpr int KEY_END       = 0x0106;

private:
    rect area_;
    text_input_config config_;
    std::u32string text_;
    size_t cursor_pos_ = 0;
    int scroll_offset_ = 0;
    bool cursor_visible_ = true;

    text_input_result fallback_run() {
        text_input_result result;
        if (!config_.placeholder.empty())
            std::cout << config_.placeholder << std::endl;
        std::string line;
        std::getline(std::cin, line);
        result.text = line;
        result.confirmed = true;
        if (config_.on_complete) config_.on_complete(result.text);
        return result;
    }

    rect get_content_area() const {
        if (!config_.show_border) return area_;
        return rect{
            area_.x + 1, area_.y + 1,
            std::max(0, area_.width - 2),
            std::max(0, area_.height - 2)
        };
    }

    std::u32string get_display_text() const {
        if (!config_.password_mode) return text_;
        std::u32string display;
        display.reserve(text_.size());
        for (size_t i = 0; i < text_.size(); ++i)
            display += config_.password_char;
        return display;
    }

    char32_t get_display_char(char32_t ch) const {
        return config_.password_mode ? config_.password_char : ch;
    }

    int get_cursor_screen_x() const {
        int w = 0;
        for (size_t i = 0; i < cursor_pos_ && i < text_.size(); ++i)
            w += text_utils::char_width(text_[i]);
        return w - scroll_offset_;
    }

    void insert_char(char32_t ch) {
        if (text_.size() >= config_.max_length) return;
        if (config_.validator && !config_.validator(ch)) return;
        text_.insert(cursor_pos_, 1, ch);
        ++cursor_pos_;
        adjust_scroll();
        if (config_.on_change) config_.on_change(get_text());
    }

    void delete_char_before() {
        if (cursor_pos_ == 0) return;
        text_.erase(cursor_pos_ - 1, 1);
        --cursor_pos_;
        adjust_scroll();
        if (config_.on_change) config_.on_change(get_text());
    }

    void delete_char_after() {
        if (cursor_pos_ >= text_.size()) return;
        text_.erase(cursor_pos_, 1);
        adjust_scroll();
        if (config_.on_change) config_.on_change(get_text());
    }

    void move_cursor_left() {
        if (cursor_pos_ > 0) { --cursor_pos_; adjust_scroll(); }
    }

    void move_cursor_right() {
        if (cursor_pos_ < text_.size()) { ++cursor_pos_; adjust_scroll(); }
    }

    void move_cursor_home() { cursor_pos_ = 0; scroll_offset_ = 0; }

    void move_cursor_end() { cursor_pos_ = text_.size(); adjust_scroll(); }

    void adjust_scroll() {
        rect ca = get_content_area();
        if (ca.is_empty()) return;
        int cx = 0;
        for (size_t i = 0; i < cursor_pos_ && i < text_.size(); ++i)
            cx += text_utils::char_width(text_[i]);
        if (cx < scroll_offset_)
            scroll_offset_ = cx;
        else if (cx >= scroll_offset_ + ca.width)
            scroll_offset_ = cx - ca.width + 1;
    }
};

// ---- 便捷函数 ----

inline std::string input_text(const std::string& prompt,
                              const std::string& default_value = "",
                              size_t max_length = 256) {
    auto& ui = terminal_ui_manager::instance();
    int tw = ui.get_terminal_width();
    int th = ui.get_terminal_height();
    int bw = std::min(60, tw - 4);
    int bx = (tw - bw) / 2;
    int by = th / 2 - 1;

    canvas cvs(tw, th);
    cvs.clear();

    rect pa{bx, by - 1, bw, 1};
    primitives::draw_aligned_text(cvs, pa, prompt,
                                  horizontal_align::center, vertical_align::top,
                                  colors::opencode::accent);

    text_input_config config;
    config.initial_value = default_value;
    config.max_length = max_length;
    config.show_border = true;
    config.border = border_style::rounded;
    config.border_fg = colors::opencode::accent;

    text_input input(rect{bx, by, bw, 3}, config);
    input.render(cvs);
    cvs.render();
    auto result = input.run(bx, by);
    return result.confirmed ? result.text : "";
}

inline std::string input_password(const std::string& prompt) {
    auto& ui = terminal_ui_manager::instance();
    int tw = ui.get_terminal_width();
    int th = ui.get_terminal_height();
    int bw = std::min(60, tw - 4);
    int bx = (tw - bw) / 2;
    int by = th / 2 - 1;

    canvas cvs(tw, th);
    cvs.clear();

    rect pa{bx, by - 1, bw, 1};
    primitives::draw_aligned_text(cvs, pa, prompt,
                                  horizontal_align::center, vertical_align::top,
                                  colors::opencode::accent);

    text_input_config config;
    config.password_mode = true;
    config.password_char = U'*';
    config.show_border = true;
    config.border = border_style::rounded;
    config.border_fg = colors::opencode::accent;

    text_input input(rect{bx, by, bw, 3}, config);
    input.render(cvs);
    cvs.render();
    auto result = input.run(bx, by);
    return result.confirmed ? result.text : "";
}

} // namespace terminal
} // namespace ui
