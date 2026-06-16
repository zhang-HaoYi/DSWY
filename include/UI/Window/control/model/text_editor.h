#pragma once

// VSCode 风格文本编辑器控件
// 包含行号、光标、文本选择、滚动等完整编辑器视觉元素
// 颜色方案参考 VSCode Dark+ 主题

#include "../base.h"
#include "../../core/ui_renderer.h"
#include "../../core/ui_event.h"
#include "../../core/font_manager.h"
#include "../../utils/color.h"
#include "../../theme.h"
#include <string>
#include <vector>
#include <algorithm>
#include <cctype>

namespace ui {
namespace control {

// 主题化编辑器颜色（从 window theme 同步 UI 颜色，保留语法高亮独立）
struct editor_theme {
    // UI 颜色（透明 = 跟随 window theme）
    color bg            = color::transparent();  // 编辑器背景
    color gutter_bg     = color::transparent();  // 行号区域背景
    color gutter_fg     = color::from_hex(0x858585);  // 行号颜色
    color gutter_active = color::from_hex(0xC6C6C6);  // 当前行号颜色
    color text          = color::transparent();  // 默认文本颜色
    color cursor        = color::from_hex(0xAEAFAD);  // 光标颜色
    color selection     = color::from_hex(0x264F78);  // 选中文本背景
    color active_line   = color::from_hex(0x2A2D2E);  // 当前行高亮
    color scrollbar     = color::from_hex(0x424242);  // 滚动条
    color scrollbar_bg  = color::from_hex(0x1E1E1E);  // 滚动条背景
    color ruler         = color::from_hex(0x333333);  // 行号右侧分隔线

    // 语法高亮颜色（语言相关，保持独立）
    color keyword       = color::from_hex(0x569CD6);
    color string_literal= color::from_hex(0xCE9178);
    color comment       = color::from_hex(0x6A9955);
    color number        = color::from_hex(0xB5CEA8);
    color type_name     = color::from_hex(0x4EC9B0);
    color function_name = color::from_hex(0xDCDCAA);
    color preprocessor  = color::from_hex(0x9B9B9B);
    color operator_c    = color::from_hex(0xD4D4D4);  // 运算符

    int font_size = 14;
    int line_height = 22;
    int gutter_width = 60;
    int scrollbar_width = 12;
    int cursor_width = 2;
    std::string font_family = "Consolas";

    // 从 window theme 同步 UI 视觉色
    void sync_from_theme() {
        auto& pal = theme_manager::get().palette();
        if (bg.a == 0)            bg            = pal.background;
        if (gutter_bg.a == 0)     gutter_bg     = pal.surface_variant;
        if (text.a == 0)          text          = pal.on_background;
        if (active_line.a == 0)   active_line   = pal.surface_variant;
    }
};

// 语法高亮 token 类型
enum class token_type {
    normal, keyword, string_literal, comment, number,
    type_name, function_name, preprocessor, operator_c, whitespace
};

// 高亮 token
struct highlight_token {
    token_type type = token_type::normal;
    int start = 0;
    int length = 0;
};

// C++ 关键字集合
inline bool is_cpp_keyword(const std::string& word) {
    static const std::vector<std::string> keywords = {
        "alignas", "alignof", "auto", "bool", "break", "case", "catch",
        "char", "class", "const", "constexpr", "continue", "decltype",
        "default", "delete", "do", "double", "else", "enum", "explicit",
        "export", "extern", "false", "float", "for", "friend", "goto",
        "if", "inline", "int", "long", "mutable", "namespace", "new",
        "noexcept", "nullptr", "operator", "override", "private",
        "protected", "public", "register", "return", "short", "signed",
        "sizeof", "static", "static_assert", "struct", "switch",
        "template", "this", "throw", "true", "try", "typedef", "typeid",
        "typename", "union", "unsigned", "using", "virtual", "void",
        "volatile", "while", "include", "define", "ifdef", "ifndef",
        "endif", "pragma", "error", "line", "elif", "undef"
    };
    return std::find(keywords.begin(), keywords.end(), word) != keywords.end();
}

// 简单 C++ 语法高亮器
inline std::vector<highlight_token> highlight_cpp_line(const std::string& line) {
    std::vector<highlight_token> tokens;
    if (line.empty()) return tokens;

    bool in_string = false;
    bool in_char = false;
    bool in_single_comment = false;
    int word_start = -1;
    size_t i = 0;

    auto flush_word = [&](size_t end) {
        if (word_start >= 0) {
            std::string word = line.substr(word_start, end - word_start);
            highlight_token token;
            token.start = word_start;
            token.length = static_cast<int>(end - word_start);
            token.type = is_cpp_keyword(word) ? token_type::keyword : token_type::normal;
            tokens.push_back(token);
            word_start = -1;
        }
    };

    while (i < line.size()) {
        char c = line[i];

        if (in_single_comment) {
            i++;
            continue;
        }

        if (in_string) {
            if (c == '\\' && i + 1 < line.size()) { i += 2; continue; }
            if (c == '"') {
                highlight_token token;
                token.start = word_start;
                token.length = static_cast<int>(i - word_start + 1);
                token.type = token_type::string_literal;
                tokens.push_back(token);
                word_start = -1;
                in_string = false;
            }
            i++;
            continue;
        }

        if (in_char) {
            if (c == '\\' && i + 1 < line.size()) { i += 2; continue; }
            if (c == '\'') {
                highlight_token token;
                token.start = word_start;
                token.length = static_cast<int>(i - word_start + 1);
                token.type = token_type::string_literal;
                tokens.push_back(token);
                word_start = -1;
                in_char = false;
            }
            i++;
            continue;
        }

        // 注释
        if (c == '/' && i + 1 < line.size() && line[i + 1] == '/') {
            flush_word(i);
            highlight_token token;
            token.start = static_cast<int>(i);
            token.length = static_cast<int>(line.size() - i);
            token.type = token_type::comment;
            tokens.push_back(token);
            break;
        }

        // 字符串
        if (c == '"') {
            flush_word(i);
            word_start = static_cast<int>(i);
            in_string = true;
            i++;
            continue;
        }
        if (c == '\'') {
            flush_word(i);
            word_start = static_cast<int>(i);
            in_char = true;
            i++;
            continue;
        }

        // 预处理指令
        if (c == '#' && (i == 0 || line[i - 1] == ' ' || line[i - 1] == '\t')) {
            flush_word(i);
            highlight_token token;
            token.start = static_cast<int>(i);
            token.length = static_cast<int>(line.size() - i);
            token.type = token_type::preprocessor;
            tokens.push_back(token);
            return tokens;
        }

        // 数字
        if (std::isdigit(c) && word_start < 0) {
            flush_word(i);
            word_start = static_cast<int>(i);
            while (i < line.size() && (std::isdigit(line[i]) || line[i] == '.' || line[i] == 'x' || line[i] == 'X' ||
                   (line[i] >= 'a' && line[i] <= 'f') || (line[i] >= 'A' && line[i] <= 'F'))) {
                i++;
            }
            highlight_token token;
            token.start = word_start;
            token.length = static_cast<int>(i - word_start);
            token.type = token_type::number;
            tokens.push_back(token);
            word_start = -1;
            continue;
        }

        // 单词
        if (std::isalpha(c) || c == '_') {
            if (word_start < 0) word_start = static_cast<int>(i);
            i++;
            continue;
        }

        flush_word(i);
        i++;
    }

    flush_word(line.size());
    return tokens;
}

// 获取 token 对应的颜色
inline color get_token_color(token_type type, const editor_theme& theme) {
    switch (type) {
        case token_type::keyword:       return theme.keyword;
        case token_type::string_literal:return theme.string_literal;
        case token_type::comment:       return theme.comment;
        case token_type::number:        return theme.number;
        case token_type::type_name:     return theme.type_name;
        case token_type::function_name: return theme.function_name;
        case token_type::preprocessor:  return theme.preprocessor;
        case token_type::operator_c:    return theme.operator_c;
        default:                        return theme.text;
    }
}

// VSCode 风格文本编辑器控件
class text_editor : public control_base {
public:
    static constexpr control_type get_static_type() {
        return control_type::text_editor;
    }

    static control_base* create() { return new text_editor(); }

    text_editor() {
        bounds_ = rect(0, 0, 800, 600);
        lines_.push_back("");
        theme_.font_family = "Consolas";
        theme_.sync_from_theme();
    }

    control_type get_type() const override { return control_type::text_editor; }

    // ===== 文本操作 =====
    void set_text(const std::string& text) {
        lines_.clear();
        std::string current;
        for (char c : text) {
            if (c == '\n') {
                lines_.push_back(current);
                current.clear();
            } else if (c == '\r') {
                // 跳过 \r
            } else {
                current += c;
            }
        }
        lines_.push_back(current);
        cursor_line_ = 0;
        cursor_column_ = 0;
        scroll_offset_ = 0;
        selection_start_line_ = -1;
    }

    const std::string& get_text() const override {
        cached_text_.clear();
        for (size_t i = 0; i < lines_.size(); ++i) {
            if (i > 0) cached_text_ += '\n';
            cached_text_ += lines_[i];
        }
        return cached_text_;
    }

    std::string get_content() const {
        std::string result;
        for (size_t i = 0; i < lines_.size(); ++i) {
            if (i > 0) result += '\n';
            result += lines_[i];
        }
        return result;
    }

    void clear() {
        lines_.clear();
        lines_.push_back("");
        cursor_line_ = 0;
        cursor_column_ = 0;
        scroll_offset_ = 0;
        selection_start_line_ = -1;
    }

    // ===== 主题设置 =====
    void set_theme(const editor_theme& theme) { theme_ = theme; }
    const editor_theme& get_theme() const { return theme_; }

    // ===== 光标操作 =====
    void set_cursor(int line, int col) {
        cursor_line_ = std::clamp(line, 0, static_cast<int>(lines_.size()) - 1);
        cursor_column_ = std::clamp(col, 0, static_cast<int>(lines_[cursor_line_].size()));
    }

    int get_cursor_line() const { return cursor_line_; }
    int get_cursor_column() const { return cursor_column_; }

    // ===== 渲染 =====
    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer) return;

        // 同步主题颜色（透明色 → 当前主题色）
        theme_.sync_from_theme();

        // 编辑器背景
        renderer->draw_rect(bounds_, theme_.bg, color::transparent(), 0);

        int visible_lines = bounds_.height / theme_.line_height;
        int total_lines = static_cast<int>(lines_.size());

        // 计算可视行范围
        int start_line = scroll_offset_;
        int end_line = (std::min)(total_lines, start_line + visible_lines + 1);

        // 绘制行号区域背景
        rect gutter_rect(bounds_.x, bounds_.y, theme_.gutter_width, bounds_.height);
        renderer->draw_rect(gutter_rect, theme_.gutter_bg, color::transparent(), 0);

        // 行号分隔线
        int ruler_x = bounds_.x + theme_.gutter_width;
        renderer->draw_line(
            point(ruler_x, bounds_.y),
            point(ruler_x, bounds_.y + bounds_.height),
            theme_.ruler, 1
        );

        // 文本区域
        int text_x = bounds_.x + theme_.gutter_width + 8;
        auto* font = font_manager::instance().get_default_font(theme_.font_size);

        // 绘制选择区域
        bool has_selection = selection_start_line_ >= 0;
        int sel_start_line, sel_end_line, sel_start_col, sel_end_col;
        if (has_selection) {
            if (selection_start_line_ < cursor_line_ ||
                (selection_start_line_ == cursor_line_ && selection_start_col_ <= cursor_column_)) {
                sel_start_line = selection_start_line_;
                sel_start_col = selection_start_col_;
                sel_end_line = cursor_line_;
                sel_end_col = cursor_column_;
            } else {
                sel_start_line = cursor_line_;
                sel_start_col = cursor_column_;
                sel_end_line = selection_start_line_;
                sel_end_col = selection_start_col_;
            }
        }

        for (int i = start_line; i < end_line; ++i) {
            int y = bounds_.y + (i - start_line) * theme_.line_height;

            // 当前行高亮
            if (i == cursor_line_) {
                renderer->draw_rect(
                    rect(bounds_.x, y, bounds_.width, theme_.line_height),
                    theme_.active_line, color::transparent(), 0
                );
            }

            // 行号
            std::string line_num = std::to_string(i + 1);
            color gutter_color = (i == cursor_line_) ? theme_.gutter_active : theme_.gutter_fg;
            int num_width = static_cast<int>(line_num.size()) * 8; // 粗略估算
            renderer->draw_text(line_num, point(ruler_x - num_width - 12, y + 2), font, gutter_color);

            // 绘制文本行
            const std::string& line = lines_[i];

            if (line.empty()) {
                // 在空行上绘制光标
                if (i == cursor_line_ && has_focus_) {
                    draw_cursor(renderer, text_x, y);
                }
                continue;
            }

            // 语法高亮
            auto tokens = highlight_cpp_line(line);

            if (tokens.empty()) {
                // 无高亮 token，直接绘制
                if (has_selection && i >= sel_start_line && i <= sel_end_line) {
                    draw_line_with_selection(renderer, line, text_x, y, font, i, sel_start_line, sel_end_line, sel_start_col, sel_end_col);
                } else {
                    renderer->draw_text(line, point(text_x, y + 2), font, theme_.text);
                }
            } else {
                // 有高亮 token，逐 token 绘制
                int x_offset = text_x;
                for (const auto& token : tokens) {
                    std::string token_text = line.substr(token.start, token.length);
                    color token_color = get_token_color(token.type, theme_);

                    if (has_selection && i >= sel_start_line && i <= sel_end_line) {
                        // 绘制带选择高亮的 token
                        renderer->draw_text(token_text, point(x_offset, y + 2), font, token_color);
                    } else {
                        renderer->draw_text(token_text, point(x_offset, y + 2), font, token_color);
                    }
                    // 粗略估算字符宽度
                    x_offset += static_cast<int>(token_text.size()) * (theme_.font_size * 3 / 5);
                }
            }

            // 光标
            if (i == cursor_line_ && has_focus_) {
                int cursor_x = text_x + cursor_column_ * (theme_.font_size * 3 / 5);
                draw_cursor(renderer, cursor_x, y);
            }
        }

        // 绘制滚动条
        draw_scrollbar(renderer, total_lines, visible_lines);
    }

    // ===== 事件处理 =====
    bool handle_event(ui_event& e) override {
        if (!enabled_ || !visible_) return false;

        auto* m = e.mouse();
        if (!m) {
            auto* k = e.key();
            if (k) return handle_key_event(e);
            return false;
        }

        int text_x = bounds_.x + theme_.gutter_width;
        int text_area_right = bounds_.x + bounds_.width - theme_.scrollbar_width;

        if (!bounds_.contains(m->x, m->y)) return false;

        if (e.type == ui_event_type::mouse_wheel) {
            scroll_offset_ = std::clamp(scroll_offset_ - m->wheel_y * 3, 0,
                (std::max)(0, static_cast<int>(lines_.size()) - 1));
            return true;
        }

        if (e.type == ui_event_type::mouse_button_down) {
            has_focus_ = true;

            // 检查滚动条
            if (m->x >= text_area_right) {
                handle_scrollbar_click(m->y);
                return true;
            }

            // 计算点击的行和列
            int visible_lines = bounds_.height / theme_.line_height;
            int clicked_line = scroll_offset_ + (m->y - bounds_.y) / theme_.line_height;
            clicked_line = std::clamp(clicked_line, 0, static_cast<int>(lines_.size()) - 1);

            int clicked_col = (std::max)(0, (m->x - text_x) / (theme_.font_size * 3 / 5));
            if (clicked_line < static_cast<int>(lines_.size())) {
                clicked_col = std::clamp(clicked_col, 0, static_cast<int>(lines_[clicked_line].size()));
            }

            cursor_line_ = clicked_line;
            cursor_column_ = clicked_col;

            // 开始选择
            selection_start_line_ = clicked_line;
            selection_start_col_ = clicked_col;

            return true;
        }

        if (e.type == ui_event_type::mouse_motion && m->button != 0) {
            // 拖拽选择
            int visible_lines = bounds_.height / theme_.line_height;
            int drag_line = scroll_offset_ + (m->y - bounds_.y) / theme_.line_height;
            drag_line = std::clamp(drag_line, 0, static_cast<int>(lines_.size()) - 1);

            int drag_col = (std::max)(0, (m->x - text_x) / (theme_.font_size * 3 / 5));
            if (drag_line < static_cast<int>(lines_.size())) {
                drag_col = std::clamp(drag_col, 0, static_cast<int>(lines_[drag_line].size()));
            }

            cursor_line_ = drag_line;
            cursor_column_ = drag_col;
            return true;
        }

        if (e.type == ui_event_type::mouse_button_up) {
            return true;
        }

        return true;
    }

private:
    editor_theme theme_;
    std::vector<std::string> lines_;
    mutable std::string cached_text_;
    int scroll_offset_ = 0;
    int cursor_line_ = 0;
    int cursor_column_ = 0;
    int selection_start_line_ = -1;
    int selection_start_col_ = 0;
    bool has_focus_ = false;

    void draw_cursor(ui_renderer* renderer, int x, int y) {
        renderer->draw_rect(
            rect(x, y + 2, theme_.cursor_width, theme_.line_height - 4),
            theme_.cursor, color::transparent(), 0
        );
    }

    void draw_scrollbar(ui_renderer* renderer, int total_lines, int visible_lines) {
        int sb_x = bounds_.x + bounds_.width - theme_.scrollbar_width;
        int sb_height = bounds_.height;
        if (total_lines <= visible_lines) {
            renderer->draw_rect(rect(sb_x, bounds_.y, theme_.scrollbar_width, sb_height),
                theme_.scrollbar_bg, color::transparent(), 0);
            return;
        }

        // 滚动条背景
        renderer->draw_rect(rect(sb_x, bounds_.y, theme_.scrollbar_width, sb_height),
            theme_.scrollbar_bg, color::transparent(), 0);

        // 滚动条滑块
        float ratio = static_cast<float>(visible_lines) / total_lines;
        int thumb_height = (std::max)(20, static_cast<int>(sb_height * ratio));
        float scroll_ratio = static_cast<float>(scroll_offset_) / (std::max)(1, total_lines - visible_lines);
        int thumb_y = bounds_.y + static_cast<int>((sb_height - thumb_height) * scroll_ratio);

        renderer->draw_rect(rect(sb_x + 2, thumb_y, theme_.scrollbar_width - 4, thumb_height),
            theme_.scrollbar, color::transparent(), 0);
    }

    void handle_scrollbar_click(int mouse_y) {
        int sb_height = bounds_.height;
        int total_lines = static_cast<int>(lines_.size());
        int visible_lines = bounds_.height / theme_.line_height;
        float ratio = static_cast<float>(visible_lines) / total_lines;
        int thumb_height = (std::max)(20, static_cast<int>(sb_height * ratio));
        float click_ratio = static_cast<float>(mouse_y - bounds_.y) / sb_height;
        scroll_offset_ = static_cast<int>(click_ratio * (std::max)(0, total_lines - visible_lines));
        scroll_offset_ = std::clamp(scroll_offset_, 0, (std::max)(0, total_lines - visible_lines));
    }

    bool handle_key_event(ui_event& e) {
        auto* k = e.key();
        if (!k) return false;

        auto key = static_cast<ui_key_code>(k->key_code);

        if (e.type == ui_event_type::key_down) {
            switch (key) {
                case ui_key_code::up:
                    if (cursor_line_ > 0) {
                        cursor_line_--;
                        cursor_column_ = (std::min)(cursor_column_, static_cast<int>(lines_[cursor_line_].size()));
                    }
                    ensure_cursor_visible();
                    clear_selection();
                    return true;

                case ui_key_code::down:
                    if (cursor_line_ < static_cast<int>(lines_.size()) - 1) {
                        cursor_line_++;
                        cursor_column_ = (std::min)(cursor_column_, static_cast<int>(lines_[cursor_line_].size()));
                    }
                    ensure_cursor_visible();
                    clear_selection();
                    return true;

                case ui_key_code::left:
                    if (cursor_column_ > 0) {
                        cursor_column_--;
                    } else if (cursor_line_ > 0) {
                        cursor_line_--;
                        cursor_column_ = static_cast<int>(lines_[cursor_line_].size());
                    }
                    ensure_cursor_visible();
                    clear_selection();
                    return true;

                case ui_key_code::right:
                    if (cursor_column_ < static_cast<int>(lines_[cursor_line_].size())) {
                        cursor_column_++;
                    } else if (cursor_line_ < static_cast<int>(lines_.size()) - 1) {
                        cursor_line_++;
                        cursor_column_ = 0;
                    }
                    ensure_cursor_visible();
                    clear_selection();
                    return true;

                case ui_key_code::home:
                    cursor_column_ = 0;
                    ensure_cursor_visible();
                    clear_selection();
                    return true;

                case ui_key_code::end:
                    cursor_column_ = static_cast<int>(lines_[cursor_line_].size());
                    ensure_cursor_visible();
                    clear_selection();
                    return true;

                case ui_key_code::page_up:
                    cursor_line_ = (std::max)(0, cursor_line_ - bounds_.height / theme_.line_height);
                    cursor_column_ = (std::min)(cursor_column_, static_cast<int>(lines_[cursor_line_].size()));
                    scroll_offset_ = (std::max)(0, scroll_offset_ - bounds_.height / theme_.line_height);
                    clear_selection();
                    return true;

                case ui_key_code::page_down:
                    cursor_line_ = (std::min)(static_cast<int>(lines_.size()) - 1,
                        cursor_line_ + bounds_.height / theme_.line_height);
                    cursor_column_ = (std::min)(cursor_column_, static_cast<int>(lines_[cursor_line_].size()));
                    scroll_offset_ = (std::min)((std::max)(0, static_cast<int>(lines_.size()) - bounds_.height / theme_.line_height),
                        scroll_offset_ + bounds_.height / theme_.line_height);
                    clear_selection();
                    return true;

                case ui_key_code::backspace:
                    if (cursor_column_ > 0) {
                        lines_[cursor_line_].erase(cursor_column_ - 1, 1);
                        cursor_column_--;
                    } else if (cursor_line_ > 0) {
                        cursor_column_ = static_cast<int>(lines_[cursor_line_ - 1].size());
                        lines_[cursor_line_ - 1] += lines_[cursor_line_];
                        lines_.erase(lines_.begin() + cursor_line_);
                        cursor_line_--;
                    }
                    clear_selection();
                    return true;

                case ui_key_code::delete_key:
                    if (cursor_column_ < static_cast<int>(lines_[cursor_line_].size())) {
                        lines_[cursor_line_].erase(cursor_column_, 1);
                    } else if (cursor_line_ < static_cast<int>(lines_.size()) - 1) {
                        lines_[cursor_line_] += lines_[cursor_line_ + 1];
                        lines_.erase(lines_.begin() + cursor_line_ + 1);
                    }
                    clear_selection();
                    return true;

                case ui_key_code::enter:
                    {
                        std::string rest = lines_[cursor_line_].substr(cursor_column_);
                        lines_[cursor_line_] = lines_[cursor_line_].substr(0, cursor_column_);
                        lines_.insert(lines_.begin() + cursor_line_ + 1, rest);
                        cursor_line_++;
                        cursor_column_ = 0;
                    }
                    ensure_cursor_visible();
                    clear_selection();
                    return true;

                case ui_key_code::tab:
                    lines_[cursor_line_].insert(cursor_column_, "    ");
                    cursor_column_ += 4;
                    clear_selection();
                    return true;

                default:
                    break;
            }
        }

        // 文本输入
        if (e.type == ui_event_type::text_input) {
            auto* t = e.text();
            if (t && !t->text.empty()) {
                for (char c : t->text) {
                    if (c >= 32 && c != 127) { // 可打印字符
                        lines_[cursor_line_].insert(cursor_column_, 1, c);
                        cursor_column_++;
                    }
                }
                clear_selection();
                return true;
            }
        }

        return false;
    }

    void ensure_cursor_visible() {
        int visible_lines = bounds_.height / theme_.line_height;
        if (cursor_line_ < scroll_offset_) {
            scroll_offset_ = cursor_line_;
        } else if (cursor_line_ >= scroll_offset_ + visible_lines) {
            scroll_offset_ = cursor_line_ - visible_lines + 1;
        }
    }

    void clear_selection() {
        selection_start_line_ = -1;
    }

    void draw_line_with_selection(ui_renderer* renderer, const std::string& line,
                                   int text_x, int y, ui_font* font,
                                   int line_idx, int sel_start, int sel_end,
                                   int sel_start_col, int sel_end_col) {
        // P1-2: 先绘制选择区域背景，再绘制文本（确保文本不被选区遮盖）
        if (line_idx >= sel_start && line_idx <= sel_end) {
            int s_col = (line_idx == sel_start) ? sel_start_col : 0;
            int e_col = (line_idx == sel_end) ? sel_end_col : static_cast<int>(line.size());
            int char_w = theme_.font_size * 3 / 5;
            rect sel_rect(text_x + s_col * char_w, y + 2, (e_col - s_col) * char_w, theme_.line_height - 4);
            renderer->draw_rect(sel_rect, theme_.selection, color::transparent(), 0);
        }

        renderer->draw_text(line, point(text_x, y + 2), font, theme_.text);
    }
};

} // namespace control
} // namespace ui