#pragma once

/**
 * @file console_output.h
 * @brief 控制台输出控件 - 支持ANSI颜色和环形缓冲
 *
 * 继承 terminal_widget 基类，提供带日志级别、时间戳、ANSI颜色映射、
 * 环形缓冲与搜索高亮的控制台输出渲染控件。
 * 键盘支持滚动浏览，无鼠标虚方法（终端唯一输入源为键盘）。
 */

#include "widget.h"
#include "../primitives.h"
#include <vector>
#include <string>
#include <deque>
#include <sstream>
#include <algorithm>

namespace ui {
namespace terminal {

/// @brief 日志级别
enum class log_level { info, warning, error, debug, success };

/// @brief 日志条目
struct console_entry {
    std::string text;
    log_level level;
    int timestamp_ms = 0;
};

/// @brief 控制台输出控件
class terminal_console_output : public terminal_widget {
public:
    terminal_console_output() = default;
    explicit terminal_console_output(const rect& r) { set_bounds(r); }

    // ===== 日志输出 =====

    void append(const std::string& text, log_level level = log_level::info) {
        console_entry entry;
        entry.text = text;
        entry.level = level;
        entry.timestamp_ms = total_time_ms_;
        entries_.push_back(entry);

        // 环形缓冲区
        if (entries_.size() > max_entries_) {
            entries_.pop_front();
        }

        // 自动滚动到底部
        if (auto_scroll_) {
            scroll_to_bottom();
        }
    }

    void clear() { entries_.clear(); scroll_y_ = 0; }

    // ===== ANSI颜色支持 =====

    void set_ansi_enabled(bool enabled) { ansi_enabled_ = enabled; }

    // ===== 显示选项 =====

    void set_show_timestamps(bool show) { show_timestamps_ = show; }
    void set_show_level(bool show) { show_level_ = show; }
    void set_auto_scroll(bool auto_scroll) { auto_scroll_ = auto_scroll; }
    void set_max_entries(size_t max) { max_entries_ = max; }

    // ===== 搜索 =====

    void set_search_query(const std::string& query) { search_query_ = query; }
    void clear_search() { search_query_.clear(); }

    // ===== 更新与渲染 =====

    void update(int delta_ms) override {
        terminal_widget::update(delta_ms);
        total_time_ms_ += delta_ms;
    }

    void render(canvas& cvs) override {
        if (!is_visible()) return;
        const rect& b = get_bounds();
        if (b.is_empty()) return;

        const auto& pal = palette();

        // 背景填充
        for (int y = b.y; y < b.y + b.height; ++y)
            for (int x = b.x; x < b.x + b.width; ++x)
                cvs.set_cell(x, y, cell{U' ', pal.fg, pal.input_bg});

        // 渲染日志条目
        int visible_lines = b.height;
        int first_entry = (std::max)(0, (int)entries_.size() - visible_lines - scroll_y_);

        for (int i = 0; i < visible_lines && first_entry + i < (int)entries_.size(); ++i) {
            int line_y = b.y + i;
            const auto& entry = entries_[first_entry + i];

            int x_offset = b.x;

            // 时间戳
            if (show_timestamps_) {
                std::string time_str = format_timestamp(entry.timestamp_ms);
                int remaining_w = (b.x + b.width) - x_offset;
                cvs.draw_text_bounded(x_offset, line_y, remaining_w,
                                      time_str, pal.dim, pal.input_bg);
                x_offset += (int)time_str.size() + 1;
            }

            // 日志级别
            if (show_level_) {
                terminal_color level_color = get_level_color(entry.level);
                std::string level_str = get_level_string(entry.level);
                int remaining_w = (b.x + b.width) - x_offset;
                cvs.draw_text_bounded(x_offset, line_y, remaining_w,
                                      level_str, level_color, pal.input_bg);
                x_offset += (int)level_str.size() + 1;
            }

            // 日志文本（手动截断 + "..." 后缀）
            std::string display_text = entry.text;
            int max_text_width = (b.x + b.width) - x_offset;
            if (max_text_width < 3) max_text_width = 3;
            if ((int)display_text.size() > max_text_width) {
                display_text = display_text.substr(0, max_text_width - 3) + "...";
            }

            terminal_color fg = get_level_color(entry.level);
            cvs.draw_text_bounded(x_offset, line_y, max_text_width,
                                  display_text, fg, pal.input_bg);
        }

        // 搜索高亮
        if (!search_query_.empty()) {
            highlight_search(cvs, b);
        }
    }

    // ===== 键盘事件 =====

    // 键码常量（与 scroll_view / widgets 保持一致）
    static constexpr int KEY_UP        = 0x0100;
    static constexpr int KEY_DOWN      = 0x0101;
    static constexpr int KEY_PAGE_UP   = 0x0107;
    static constexpr int KEY_PAGE_DOWN = 0x0108;
    static constexpr int KEY_HOME      = 0x0105;
    static constexpr int KEY_END       = 0x0106;

    bool handle_key(int key_code) override {
        if (!is_enabled()) return false;

        switch (key_code) {
            case KEY_UP:        scroll_up(3);        return true;
            case KEY_DOWN:      scroll_down(3);      return true;
            case KEY_PAGE_UP:   scroll_up(10);       return true;
            case KEY_PAGE_DOWN: scroll_down(10);     return true;
            case KEY_HOME:      scroll_to_top();     return true;
            case KEY_END:       scroll_to_bottom();  return true;
        }
        return false;
    }

    // ===== 颜色辅助 =====

    /// @brief 将 ANSI SGR 30-37 前景色码映射为 terminal_color
    static terminal_color ansi_to_terminal(int ansi_code) {
        switch (ansi_code) {
            case 30: return terminal_color::from_standard(color::black);
            case 31: return terminal_color::from_standard(color::red);
            case 32: return terminal_color::from_standard(color::green);
            case 33: return terminal_color::from_standard(color::yellow);
            case 34: return terminal_color::from_standard(color::blue);
            case 35: return terminal_color::from_standard(color::magenta);
            case 36: return terminal_color::from_standard(color::cyan);
            case 37: return terminal_color::from_standard(color::white);
            default: return terminal_color::from_standard(color::white);
        }
    }

private:
    std::deque<console_entry> entries_;
    int scroll_y_ = 0;
    int total_time_ms_ = 0;
    size_t max_entries_ = 1000;
    bool auto_scroll_ = true;
    bool show_timestamps_ = false;
    bool show_level_ = true;
    bool ansi_enabled_ = true;
    std::string search_query_;

    void scroll_up(int delta) {
        scroll_y_ = (std::min)((int)entries_.size() - 1, scroll_y_ + delta);
    }
    void scroll_down(int delta) {
        scroll_y_ = (std::max)(0, scroll_y_ - delta);
    }
    void scroll_to_top() { scroll_y_ = (int)entries_.size() - 1; }
    void scroll_to_bottom() { scroll_y_ = 0; }

    std::string format_timestamp(int ms) {
        int seconds = ms / 1000;
        int minutes = seconds / 60;
        seconds %= 60;
        char buf[16];
        snprintf(buf, sizeof(buf), "[%02d:%02d]", minutes, seconds);
        return buf;
    }

    terminal_color get_level_color(log_level level) {
        const auto& pal = terminal_theme_manager::instance().palette();
        switch (level) {
            case log_level::info:    return pal.fg;
            case log_level::warning: return pal.warning;
            case log_level::error:   return pal.error;
            case log_level::debug:   return pal.dim;
            case log_level::success: return pal.success;
            default:                 return pal.fg;
        }
    }

    std::string get_level_string(log_level level) {
        switch (level) {
            case log_level::info:    return "[INFO]";
            case log_level::warning: return "[WARN]";
            case log_level::error:   return "[ERROR]";
            case log_level::debug:   return "[DEBUG]";
            case log_level::success: return "[OK]";
            default:                 return "[LOG]";
        }
    }

    void highlight_search(canvas& cvs, const rect& b) {
        const auto& pal = terminal_theme_manager::instance().palette();
        int visible_lines = b.height;
        int first_entry = (std::max)(0, (int)entries_.size() - visible_lines - scroll_y_);

        for (int i = 0; i < visible_lines && first_entry + i < (int)entries_.size(); ++i) {
            const auto& entry = entries_[first_entry + i];
            size_t pos = entry.text.find(search_query_);
            if (pos != std::string::npos) {
                int x = b.x + (int)pos;
                int y = b.y + i;
                if (x < b.x + b.width - (int)search_query_.size()) {
                    for (size_t j = 0; j < search_query_.size(); ++j) {
                        cvs.set_cell(x + j, y, cell{(char32_t)search_query_[j],
                                                     pal.bg, pal.accent});
                    }
                }
            }
        }
    }
};

} // namespace terminal
} // namespace ui
