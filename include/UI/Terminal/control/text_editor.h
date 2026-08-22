// include/UI/Terminal/control/text_editor.h
#pragma once

/**
 * @file text_editor.h
 * @brief 文本编辑器控件 - 支持多行编辑和基础语法高亮
 */

#include "widget.h"
#include "scroll_view.h"
#include "../primitives.h"
#include <vector>
#include <string>
#include <sstream>
#include <cctype>

namespace ui {
namespace terminal {

/// @brief 语法高亮语言
enum class highlight_language { none, cpp, python, javascript };

/// @brief 文本编辑器控件
class terminal_text_editor : public terminal_widget {
public:
    terminal_text_editor() = default;
    explicit terminal_text_editor(const rect& r) { set_bounds(r); }

    // ===== 文本内容 =====
    void set_text(const std::string& text) {
        lines_.clear();
        std::istringstream stream(text);
        std::string line;
        while (std::getline(stream, line)) {
            lines_.push_back(line);
        }
        if (lines_.empty()) lines_.push_back("");
        cursor_x_ = 0;
        cursor_y_ = 0;
        scroll_.scroll_to_top();
    }

    std::string get_text_content() const {
        std::string result;
        for (size_t i = 0; i < lines_.size(); ++i) {
            result += lines_[i];
            if (i < lines_.size() - 1) result += '\n';
        }
        return result;
    }

    const std::vector<std::string>& lines() const { return lines_; }

    // ===== 语法高亮 =====
    void set_highlight_language(highlight_language lang) { highlight_lang_ = lang; }
    highlight_language get_highlight_language() const { return highlight_lang_; }

    // ===== 显示选项 =====
    void set_show_line_numbers(bool show) { show_line_numbers_ = show; }
    void set_read_only(bool ro) { read_only_ = ro; }

    // ===== 更新与渲染 =====
    void update(int delta_ms) override {
        terminal_widget::update(delta_ms);
        scroll_.set_content_height((int)lines_.size());
        scroll_.update(delta_ms);
    }

    void render(canvas& cvs) override {
        if (!is_visible()) return;
        const rect& b = get_bounds();
        if (b.is_empty()) return;

        const auto& pal = palette();
        int line_num_width = show_line_numbers_ ? 4 : 0;
        int content_width = b.width - line_num_width;

        // 背景
        for (int y = b.y; y < b.y + b.height; ++y)
            for (int x = b.x; x < b.x + b.width; ++x)
                cvs.set_cell(x, y, cell{U' ', pal.fg, pal.input_bg});

        // 渲染可见行
        int first_line = scroll_.scroll_y();
        for (int i = 0; i < b.height && first_line + i < (int)lines_.size(); ++i) {
            int line_y = b.y + i;
            int line_idx = first_line + i;
            const std::string& line = lines_[line_idx];

            // 行号
            if (show_line_numbers_) {
                std::string num = std::to_string(line_idx + 1);
                while (num.size() < 3) num = " " + num;
                cvs.draw_text(b.x, line_y, num, pal.dim, pal.input_bg);
            }

            // 行内容（带语法高亮）
            int max_chars = (std::min)(content_width, (int)line.size());
            for (int j = 0; j < max_chars; ++j) {
                char ch = line[j];
                terminal_color fg = highlight_char(ch, line, j);
                cvs.set_cell(b.x + line_num_width + j, line_y,
                           cell{(char32_t)ch, fg, pal.input_bg});
            }
        }

        // 光标
        if (is_focused() && !read_only_) {
            int cursor_screen_y = cursor_y_ - first_line;
            if (cursor_screen_y >= 0 && cursor_screen_y < b.height) {
                int cursor_x = b.x + line_num_width + cursor_x_;
                if (cursor_x < b.x + b.width) {
                    char32_t ch = (cursor_y_ < (int)lines_.size() &&
                                  cursor_x_ < (int)lines_[cursor_y_].size()) ?
                                 lines_[cursor_y_][cursor_x_] : U'_';
                    cvs.set_cell(cursor_x, b.y + cursor_screen_y,
                               cell{ch, pal.bg, pal.accent});
                }
            }
        }

        // 滚动条
        scroll_.render(cvs);
    }

    // ===== 键盘事件 =====
    bool handle_key(int key_code) override {
        if (!is_enabled() || read_only_) return false;

        switch (key_code) {
            case 0x0100: move_up(); return true;       // Up
            case 0x0101: move_down(); return true;     // Down
            case 0x0102: move_left(); return true;     // Left
            case 0x0103: move_right(); return true;    // Right
            case 0x0105: cursor_x_ = 0; return true;  // Home
            case 0x0106: // End
                cursor_x_ = cursor_y_ < (int)lines_.size() ?
                           (int)lines_[cursor_y_].size() : 0;
                return true;
            case '\r': insert_newline(); return true;   // Enter
            case '\b': delete_backward(); return true;  // Backspace
            case 0x0104: delete_forward(); return true; // Delete
            case '\t': insert_text("    "); return true; // Tab -> 4 spaces
            default:
                if (key_code >= 32 && key_code < 127) {
                    insert_text(std::string(1, (char)key_code));
                    return true;
                }
                return false;
        }
    }

private:
    std::vector<std::string> lines_ = {""};
    int cursor_x_ = 0, cursor_y_ = 0;
    terminal_scroll_view scroll_;
    highlight_language highlight_lang_ = highlight_language::none;
    bool show_line_numbers_ = true;
    bool read_only_ = false;

    void move_up() {
        if (cursor_y_ > 0) {
            --cursor_y_;
            cursor_x_ = (std::min)(cursor_x_, (int)lines_[cursor_y_].size());
        }
    }

    void move_down() {
        if (cursor_y_ < (int)lines_.size() - 1) {
            ++cursor_y_;
            cursor_x_ = (std::min)(cursor_x_, (int)lines_[cursor_y_].size());
        }
    }

    void move_left() {
        if (cursor_x_ > 0) --cursor_x_;
        else if (cursor_y_ > 0) {
            --cursor_y_;
            cursor_x_ = (int)lines_[cursor_y_].size();
        }
    }

    void move_right() {
        if (cursor_x_ < (int)lines_[cursor_y_].size()) ++cursor_x_;
        else if (cursor_y_ < (int)lines_.size() - 1) {
            ++cursor_y_;
            cursor_x_ = 0;
        }
    }

    void insert_newline() {
        std::string& line = lines_[cursor_y_];
        std::string new_line = line.substr(cursor_x_);
        line = line.substr(0, cursor_x_);
        lines_.insert(lines_.begin() + cursor_y_ + 1, new_line);
        ++cursor_y_;
        cursor_x_ = 0;
    }

    void delete_backward() {
        if (cursor_x_ > 0) {
            lines_[cursor_y_].erase(cursor_x_ - 1, 1);
            --cursor_x_;
        } else if (cursor_y_ > 0) {
            cursor_x_ = (int)lines_[cursor_y_ - 1].size();
            lines_[cursor_y_ - 1] += lines_[cursor_y_];
            lines_.erase(lines_.begin() + cursor_y_);
            --cursor_y_;
        }
    }

    void delete_forward() {
        if (cursor_x_ < (int)lines_[cursor_y_].size()) {
            lines_[cursor_y_].erase(cursor_x_, 1);
        } else if (cursor_y_ < (int)lines_.size() - 1) {
            lines_[cursor_y_] += lines_[cursor_y_ + 1];
            lines_.erase(lines_.begin() + cursor_y_ + 1);
        }
    }

    void insert_text(const std::string& text) {
        lines_[cursor_y_].insert(cursor_x_, text);
        cursor_x_ += (int)text.size();
    }

    terminal_color highlight_char(char ch, const std::string& line, int pos) {
        const auto& pal = palette();
        if (highlight_lang_ == highlight_language::none) return pal.fg;

        // 简单的语法高亮
        if (ch == '"' || ch == '\'') return pal.accent;  // 字符串/字符
        if (ch == '#' || (pos == 0 && line[pos] == '#')) return pal.success;  // 预处理/注释
        if (std::isdigit(static_cast<unsigned char>(ch))) return pal.warning;  // 数字

        // 关键字检测（简化版）
        if (pos == 0 || !std::isalnum(static_cast<unsigned char>(line[pos - 1]))) {
            std::string word;
            for (int i = pos; i < (int)line.size() && std::isalnum(static_cast<unsigned char>(line[i])); ++i)
                word += line[i];

            static const std::vector<std::string> keywords = {
                "int", "float", "double", "char", "void", "bool",
                "if", "else", "while", "for", "return", "class", "struct"
            };
            for (const auto& kw : keywords) {
                if (word == kw) return pal.title;  // 关键字
            }
        }

        return pal.fg;
    }
};

} // namespace terminal
} // namespace ui
