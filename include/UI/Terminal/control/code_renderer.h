#pragma once

/**
 * @file code_renderer.h
 * @brief 代码渲染控件 - 支持多语言代码语法高亮
 */

#include "widget.h"
#include "../primitives.h"
#include <vector>
#include <string>
#include <sstream>
#include <algorithm>

namespace ui {
namespace terminal {

/// @brief 代码语言
enum class code_language { 
    none,
    auto_detect, cpp, python, javascript, 
    json, yaml, markdown, shell 
};

/// @brief 代码渲染控件（只读，带语法高亮）
class terminal_code_renderer : public terminal_widget {
public:
    terminal_code_renderer() = default;
    explicit terminal_code_renderer(const rect& r) { set_bounds(r); }

    // ===== 代码内容 =====
    void set_code(const std::string& code, code_language lang = code_language::auto_detect) {
        code_ = code;
        language_ = lang;
        if (lang == code_language::auto_detect) {
            language_ = detect_language(code);
        }
        parse_lines();
    }

    const std::string& code() const { return code_; }
    code_language language() const { return language_; }

    // ===== 显示选项 =====
    void set_show_line_numbers(bool show) { show_line_numbers_ = show; }
    void set_wrap_lines(bool wrap) { wrap_lines_ = wrap; }
    void set_highlight_enabled(bool enabled) { highlight_enabled_ = enabled; }

    // ===== 更新与渲染 =====
    void update(int delta_ms) override {
        terminal_widget::update(delta_ms);
    }

    void render(canvas& cvs) override {
        if (!is_visible()) return;
        const rect& b = get_bounds();
        if (b.is_empty()) return;

        const auto& pal = palette();
        int line_num_width = show_line_numbers_ ? 4 : 0;

        // 背景
        for (int y = b.y; y < b.y + b.height; ++y)
            for (int x = b.x; x < b.x + b.width; ++x)
                cvs.set_cell(x, y, cell{U' ', pal.fg, pal.input_bg});

        // 渲染代码行
        for (int i = 0; i < (int)lines_.size() && i < b.height; ++i) {
            int line_y = b.y + i;
            const auto& line_data = lines_[i];

            // 行号
            if (show_line_numbers_) {
                std::string num = std::to_string(i + 1);
                while (num.size() < 3) num = " " + num;
                cvs.draw_text(b.x, line_y, num, pal.dim, pal.input_bg);
            }

            // 渲染带高亮的字符
            int x_offset = line_num_width;
            for (const auto& segment : line_data.segments) {
                terminal_color fg = highlight_enabled_ ? segment.color : pal.fg;
                int max_len = (std::min)((int)segment.text.size(), 
                                        b.width - x_offset);
                if (max_len > 0) {
                    cvs.draw_text_bounded(b.x + x_offset, line_y, max_len,
                                         segment.text.substr(0, max_len),
                                         fg, pal.input_bg);
                }
                x_offset += (int)segment.text.size();
            }
        }
    }

    // ===== 键盘事件（滚动）=====
    bool handle_key(int key_code) override {
        if (!is_enabled()) return false;
        
        switch (key_code) {
            case key::up:      scroll_y_ = (std::max)(0, scroll_y_ - 3); return true;
            case key::down:    scroll_y_ = (std::min)(max_scroll(), scroll_y_ + 3); return true;
            case key::page_up: scroll_y_ = (std::max)(0, scroll_y_ - 10); return true;
            case key::page_down: scroll_y_ = (std::min)(max_scroll(), scroll_y_ + 10); return true;
            case key::home:    scroll_y_ = 0; return true;
            case key::end_:    scroll_y_ = max_scroll(); return true;
        }
        return false;
    }

private:
    struct highlight_segment {
        std::string text;
        terminal_color color;
    };

    struct highlighted_line {
        std::vector<highlight_segment> segments;
    };

    std::string code_;
    code_language language_ = code_language::cpp;
    std::vector<highlighted_line> lines_;
    int scroll_y_ = 0;
    bool show_line_numbers_ = true;
    bool wrap_lines_ = false;
    bool highlight_enabled_ = true;

    void parse_lines() {
        lines_.clear();
        std::istringstream stream(code_);
        std::string line;
        while (std::getline(stream, line)) {
            lines_.push_back(highlight_line(line));
        }
    }

    highlighted_line highlight_line(const std::string& line) {
        highlighted_line result;
        const auto& pal = palette();

        if (!highlight_enabled_ || language_ == code_language::none) {
            result.segments.push_back({line, pal.fg});
            return result;
        }

        size_t pos = 0;
        while (pos < line.size()) {
            // 检查字符串
            if (line[pos] == '"' || line[pos] == '\'') {
                char quote = line[pos];
                size_t start = pos;
                ++pos;
                while (pos < line.size() && line[pos] != quote) {
                    if (line[pos] == '\\') ++pos;
                    ++pos;
                }
                if (pos < line.size()) ++pos;
                result.segments.push_back({line.substr(start, pos - start), pal.accent});
                continue;
            }

            // 检查注释
            if (line[pos] == '/' && pos + 1 < line.size() && line[pos + 1] == '/') {
                result.segments.push_back({line.substr(pos), pal.dim});
                break;
            }
            if (line[pos] == '#') {
                result.segments.push_back({line.substr(pos), pal.dim});
                break;
            }

            // 检查数字
            if (std::isdigit(static_cast<unsigned char>(line[pos]))) {
                size_t start = pos;
                while (pos < line.size() && (std::isdigit(static_cast<unsigned char>(line[pos])) || line[pos] == '.'))
                    ++pos;
                result.segments.push_back({line.substr(start, pos - start), pal.warning});
                continue;
            }

            // 检查关键字
            if (std::isalpha(static_cast<unsigned char>(line[pos])) || line[pos] == '_') {
                size_t start = pos;
                while (pos < line.size() && (std::isalnum(static_cast<unsigned char>(line[pos])) || line[pos] == '_'))
                    ++pos;
                std::string word = line.substr(start, pos - start);
                
                terminal_color fg = pal.fg;
                if (is_keyword(word)) fg = pal.title;
                else if (is_type(word)) fg = pal.success;
                
                result.segments.push_back({word, fg});
                continue;
            }

            // 普通字符
            result.segments.push_back({std::string(1, line[pos]), pal.fg});
            ++pos;
        }

        return result;
    }

    bool is_keyword(const std::string& word) {
        static const std::vector<std::string> keywords = {
            "if", "else", "while", "for", "do", "switch", "case", "break",
            "continue", "return", "class", "struct", "enum", "union",
            "public", "private", "protected", "virtual", "override",
            "const", "static", "extern", "mutable", "volatile",
            "int", "float", "double", "char", "void", "bool", "long", "short",
            "unsigned", "signed", "auto", "nullptr", "true", "false"
        };
        return std::find(keywords.begin(), keywords.end(), word) != keywords.end();
    }

    bool is_type(const std::string& word) {
        static const std::vector<std::string> types = {
            "string", "vector", "map", "set", "list", "array",
            "shared_ptr", "unique_ptr", "make_shared", "make_unique",
            "std", "cout", "cin", "endl", "printf", "scanf",
            "int", "float", "double", "char", "void", "bool"
        };
        return std::find(types.begin(), types.end(), word) != types.end();
    }

    code_language detect_language(const std::string& code) {
        // 简单的语言检测
        if (code.find("#include") != std::string::npos || 
            code.find("int main") != std::string::npos)
            return code_language::cpp;
        if (code.find("def ") != std::string::npos ||
            code.find("import ") != std::string::npos)
            return code_language::python;
        if (code.find("function ") != std::string::npos ||
            code.find("const ") != std::string::npos)
            return code_language::javascript;
        return code_language::cpp;
    }

    int max_scroll() const {
        return (std::max)(0, (int)lines_.size() - 10);
    }
};

} // namespace terminal
} // namespace ui
