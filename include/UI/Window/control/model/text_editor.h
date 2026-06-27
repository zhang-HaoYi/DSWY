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
#include "../../core/text_metrics.h"
#include <string>
#include <vector>
#include <algorithm>
#include <cctype>
#include <unordered_map>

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

    // P3-4: 焦点接口
    bool is_focusable() const override { return true; }
    bool is_focused() const override { return has_focus_; }
    void set_focused(bool f) override { has_focus_ = f; }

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

    // ===== P3-1 Feature 1: 查找替换 =====
    void set_search_text(const std::string& text) { search_text_ = text; }
    void set_replace_text(const std::string& text) { replace_text_ = text; }
    void set_search_case_sensitive(bool v) { search_case_sensitive_ = v; }
    void set_search_whole_word(bool v) { search_whole_word_ = v; }

    /// 执行查找并高亮匹配项，返回匹配总数
    int find_all() {
        search_results_.clear();
        current_match_idx_ = -1;
        if (search_text_.empty()) return 0;

        for (int i = 0; i < static_cast<int>(lines_.size()); ++i) {
            const std::string& line = lines_[i];
            size_t pos = 0;
            while (pos < line.size()) {
                // 简单子串匹配
                size_t found = case_insensitive_find(line, search_text_, pos);
                if (found == std::string::npos) break;

                // 整词匹配检查
                if (search_whole_word_) {
                    bool ok = true;
                    if (found > 0 && std::isalnum(line[found - 1])) ok = false;
                    size_t end = found + search_text_.size();
                    if (end < line.size() && std::isalnum(line[end])) ok = false;
                    if (!ok) { pos = found + 1; continue; }
                }

                search_results_.push_back({i, static_cast<int>(found)});
                pos = found + 1;
            }
        }

        if (!search_results_.empty()) {
            current_match_idx_ = 0;
            jump_to_match(0);
        }
        return static_cast<int>(search_results_.size());
    }

    /// 跳转到下一个匹配项
    void find_next() {
        if (search_results_.empty()) return;
        current_match_idx_ = (current_match_idx_ + 1) % static_cast<int>(search_results_.size());
        jump_to_match(current_match_idx_);
    }

    /// 跳转到上一个匹配项
    void find_prev() {
        if (search_results_.empty()) return;
        current_match_idx_ = (current_match_idx_ - 1 + static_cast<int>(search_results_.size())) % static_cast<int>(search_results_.size());
        jump_to_match(current_match_idx_);
    }

    /// 替换当前匹配项
    void replace_current() {
        if (current_match_idx_ < 0 || current_match_idx_ >= static_cast<int>(search_results_.size())) return;
        auto [line, col] = search_results_[current_match_idx_];
        if (line >= static_cast<int>(lines_.size())) return;
        lines_[line].replace(col, search_text_.size(), replace_text_);
        // 重新查找（替换可能改变长度）
        find_all();
    }

    /// 替换所有匹配项
    int replace_all() {
        if (search_text_.empty()) return 0;
        int count = 0;
        for (int i = 0; i < static_cast<int>(lines_.size()); ++i) {
            std::string& line = lines_[i];
            size_t pos = 0;
            while ((pos = case_insensitive_find(line, search_text_, pos)) != std::string::npos) {
                line.replace(pos, search_text_.size(), replace_text_);
                pos += replace_text_.size();
                count++;
            }
        }
        find_all();
        return count;
    }

    int get_search_result_count() const { return static_cast<int>(search_results_.size()); }
    int get_current_match_index() const { return current_match_idx_; }
    const std::vector<std::pair<int,int>>& get_search_results() const { return search_results_; }

    // ===== P3-1 Feature 2: 自动缩进 =====
    /// 获取行首空白（空格/Tab）
    std::string get_line_indent(int line_idx) const {
        if (line_idx < 0 || line_idx >= static_cast<int>(lines_.size())) return "";
        const std::string& line = lines_[line_idx];
        std::string indent;
        for (char c : line) {
            if (c == ' ' || c == '\t') indent += c;
            else break;
        }
        return indent;
    }

    // ===== P3-1 Feature 3: 括号匹配 =====
    /// 查找当前光标位置匹配的括号，返回匹配位置 (-1,-1 表示未找到)
    std::pair<int,int> find_matching_bracket() const {
        if (cursor_line_ < 0 || cursor_line_ >= static_cast<int>(lines_.size()))
            return {-1, -1};
        const std::string& line = lines_[cursor_line_];
        if (cursor_column_ <= 0 || cursor_column_ > static_cast<int>(line.size()))
            return {-1, -1};

        char ch = line[cursor_column_ - 1];
        char match_ch = 0;
        int direction = 0;

        switch (ch) {
            case '(': match_ch = ')'; direction = 1; break;
            case ')': match_ch = '('; direction = -1; break;
            case '{': match_ch = '}'; direction = 1; break;
            case '}': match_ch = '{'; direction = -1; break;
            case '[': match_ch = ']'; direction = 1; break;
            case ']': match_ch = '['; direction = -1; break;
            default: return {-1, -1};
        }

        // 方向搜索
        int depth = 1;
        int line_idx = cursor_line_;
        int col = cursor_column_; // 已经在 (cursor_column_ - 1)

        while (line_idx >= 0 && line_idx < static_cast<int>(lines_.size())) {
            const std::string& cur = lines_[line_idx];
            int start_col = (direction > 0) ? col : 0;
            int end_col = (direction > 0) ? static_cast<int>(cur.size()) : col - 1;

            for (int c = start_col; c != end_col; c += direction) {
                if (c < 0 || c >= static_cast<int>(cur.size())) continue;
                if (cur[c] == ch) depth++;
                else if (cur[c] == match_ch) {
                    depth--;
                    if (depth == 0) return {line_idx, c};
                }
            }

            line_idx += direction;
        }
        return {-1, -1};
    }

    // ===== P3-1 Feature 4: 多光标 (Ctrl+D 选择下一个匹配) =====
    void add_cursor_at_next_match() {
        // 找到当前光标下的单词
        if (cursor_line_ < 0 || cursor_line_ >= static_cast<int>(lines_.size())) return;
        const std::string& line = lines_[cursor_line_];
        if (cursor_column_ >= static_cast<int>(line.size())) return;

        // 提取光标下的单词
        int word_start = cursor_column_;
        int word_end = cursor_column_;
        while (word_start > 0 && std::isalnum(line[word_start - 1])) word_start--;
        while (word_end < static_cast<int>(line.size()) && std::isalnum(line[word_end])) word_end++;
        std::string word = line.substr(word_start, word_end - word_start);
        if (word.empty()) return;

        // 从光标位置向下搜索下一个匹配
        for (int i = cursor_line_; i < static_cast<int>(lines_.size()); ++i) {
            const std::string& cur = lines_[i];
            int start_col = (i == cursor_line_) ? word_end : 0;
            size_t pos = cur.find(word, start_col);
            if (pos != std::string::npos) {
                extra_cursors_.push_back({cursor_line_, cursor_column_});
                cursor_line_ = i;
                cursor_column_ = static_cast<int>(pos);
                return;
            }
        }
        // 从头搜索
        for (int i = 0; i < static_cast<int>(lines_.size()); ++i) {
            const std::string& cur = lines_[i];
            size_t pos = cur.find(word, 0);
            if (pos != std::string::npos) {
                if (i == cursor_line_ && static_cast<int>(pos) == cursor_column_) continue;
                extra_cursors_.push_back({cursor_line_, cursor_column_});
                cursor_line_ = i;
                cursor_column_ = static_cast<int>(pos);
                return;
            }
        }
    }

    void clear_extra_cursors() { extra_cursors_.clear(); }
    const std::vector<std::pair<int,int>>& get_extra_cursors() const { return extra_cursors_; }

    // ===== P3-1 Feature 5: 代码片段 =====
    /// 简单代码片段触发器（输入触发词 + Tab 展开）
    struct snippet {
        std::string trigger;
        std::string body;    // body 中 $0 表示最终光标位置
    };

    void register_snippet(const std::string& trigger, const std::string& body) {
        snippets_[trigger] = body;
    }

    /// 尝试在当前位置展开代码片段，返回是否成功
    bool try_expand_snippet() {
        if (cursor_line_ < 0 || cursor_line_ >= static_cast<int>(lines_.size())) return false;
        const std::string& line = lines_[cursor_line_];

        // 提取光标前的单词
        int word_start = cursor_column_;
        while (word_start > 0 && (std::isalnum(line[word_start - 1]) || line[word_start - 1] == '_'))
            word_start--;
        std::string trigger = line.substr(word_start, cursor_column_ - word_start);

        auto it = snippets_.find(trigger);
        if (it == snippets_.end()) return false;

        const std::string& body = it->second;
        // 找到 $0 位置
        size_t cursor_pos = body.find("$0");
        std::string insert_text = body;
        if (cursor_pos != std::string::npos) {
            insert_text.erase(cursor_pos, 2);
        } else {
            cursor_pos = insert_text.size();
        }

        // 替换触发词为片段
        lines_[cursor_line_].replace(word_start, cursor_column_ - word_start, insert_text);
        cursor_column_ = word_start + static_cast<int>(cursor_pos);
        return true;
    }

    // ===== P3-1 Feature 6: 小地图 =====
    void set_minimap_visible(bool v) { minimap_visible_ = v; }
    bool is_minimap_visible() const { return minimap_visible_; }

    // ===== 搜索帮助函数 =====
    size_t case_insensitive_find(const std::string& haystack, const std::string& needle, size_t pos) const {
        if (needle.empty() || pos >= haystack.size()) return std::string::npos;
        if (search_case_sensitive_) return haystack.find(needle, pos);
        // 简单大小写不敏感搜索
        std::string h_lower = haystack;
        std::string n_lower = needle;
        std::transform(h_lower.begin(), h_lower.end(), h_lower.begin(), ::tolower);
        std::transform(n_lower.begin(), n_lower.end(), n_lower.begin(), ::tolower);
        return h_lower.find(n_lower, pos);
    }

    void jump_to_match(int idx) {
        if (idx < 0 || idx >= static_cast<int>(search_results_.size())) return;
        auto [line, col] = search_results_[idx];
        cursor_line_ = line;
        cursor_column_ = col;
        selection_start_line_ = line;
        selection_start_col_ = col;
        // 选中匹配文本
        cursor_column_ = col + static_cast<int>(search_text_.size());
        ensure_cursor_visible();
    }

    // ===== 渲染 =====
    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer) return;

        // 同步主题颜色（透明色 → 当前主题色）
        theme_.sync_from_theme();

        // 编辑器背景
        int content_width = minimap_visible_ ? bounds_.width - minimap_width_ : bounds_.width;
        rect editor_bounds(bounds_.x, bounds_.y, content_width, bounds_.height);
        renderer->draw_rect(editor_bounds, theme_.bg, color::transparent(), 0);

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

        // P3-1 Feature 3: 查找括号匹配位置
        auto [match_line, match_col] = find_matching_bracket();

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
                    rect(bounds_.x, y, content_width, theme_.line_height),
                    theme_.active_line, color::transparent(), 0
                );
            }

            // 行号
            std::string line_num = std::to_string(i + 1);
            color gutter_color = (i == cursor_line_) ? theme_.gutter_active : theme_.gutter_fg;
            int num_width = text_metrics::text_width(font, line_num, theme_.font_size);
            renderer->draw_text(line_num, point(ruler_x - num_width - 12, y + 2), font, gutter_color);

            // 绘制文本行
            const std::string& line = lines_[i];

            if (line.empty()) {
                if (i == cursor_line_ && has_focus_) {
                    draw_cursor(renderer, text_x, y);
                }
                continue;
            }

            // P3-1 Feature 3: 绘制括号匹配高亮
            if (match_line == i && match_col >= 0) {
                rect bracket_rect(
                    text_x + text_metrics::text_width(font, line.substr(0, match_col), theme_.font_size),
                    y + 1,
                    text_metrics::text_width(font, std::string(1, line[match_col]), theme_.font_size),
                    theme_.line_height - 2
                );
                renderer->draw_rect(bracket_rect, color::from_hex(0x525252B0), color::transparent(), 0);
                // 当前括号下划线
                rect underline_rect(
                    bracket_rect.x, bracket_rect.y + bracket_rect.height - 2,
                    bracket_rect.width, 2
                );
                renderer->draw_rect(underline_rect, color::from_hex(0xE0E0E0), color::transparent(), 0);
            }

            // 语法高亮
            auto tokens = highlight_cpp_line(line);

            if (tokens.empty()) {
                if (has_selection && i >= sel_start_line && i <= sel_end_line) {
                    draw_line_with_selection(renderer, line, text_x, y, font, i, sel_start_line, sel_end_line, sel_start_col, sel_end_col);
                } else {
                    renderer->draw_text(line, point(text_x, y + 2), font, theme_.text);
                }
            } else {
                int x_offset = text_x;
                for (const auto& token : tokens) {
                    std::string token_text = line.substr(token.start, token.length);
                    color token_color = get_token_color(token.type, theme_);

                    if (has_selection && i >= sel_start_line && i <= sel_end_line) {
                        renderer->draw_text(token_text, point(x_offset, y + 2), font, token_color);
                    } else {
                        renderer->draw_text(token_text, point(x_offset, y + 2), font, token_color);
                    }
                    x_offset += text_metrics::text_width(font, token_text, theme_.font_size);
                }
            }

            // 光标
            if (i == cursor_line_ && has_focus_) {
                int cursor_x = text_x + text_metrics::text_width(font, lines_[cursor_line_].substr(0, cursor_column_), theme_.font_size);
                draw_cursor(renderer, cursor_x, y);
            }
        }

        // P3-1 Feature 4: 绘制多光标
        for (auto [mc_line, mc_col] : extra_cursors_) {
            if (mc_line >= start_line && mc_line < end_line) {
                int y = bounds_.y + (mc_line - start_line) * theme_.line_height;
                const std::string& mc_line_text = lines_[mc_line];
                int mc_x = text_x + text_metrics::text_width(font, mc_line_text.substr(0, mc_col), theme_.font_size);
                renderer->draw_rect(
                    rect(mc_x, y + 2, theme_.cursor_width, theme_.line_height - 4),
                    theme_.cursor, color::transparent(), 0
                );
            }
        }

        // 更新滚动条动画
        update_scrollbar_animation(0.016f);

        // 绘制滚动条
        draw_scrollbar(renderer, total_lines, visible_lines);

        // P3-1 Feature 6: 绘制小地图
        if (minimap_visible_) {
            draw_minimap(renderer, total_lines, visible_lines, start_line, content_width);
        }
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
        auto* font = font_manager::instance().get_default_font(theme_.font_size);

        if (!bounds_.contains(m->x, m->y)) return false;

        if (e.type == ui_event_type::mouse_wheel) {
            scroll_offset_ = std::clamp(scroll_offset_ - m->wheel_y * 3, 0,
                (std::max)(0, static_cast<int>(lines_.size()) - 1));
            
            // 重置滚动条隐藏计时器
            scrollbar_timer_ = 0.0f;
            scrollbar_visible_ = true;
            scrollbar_opacity_ = 1.0f;
            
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

            int clicked_col = pixel_to_column(font, m->x - text_x, clicked_line);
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

            int drag_col = pixel_to_column(font, m->x - text_x, drag_line);
            if (drag_line < static_cast<int>(lines_.size())) {
                drag_col = std::clamp(drag_col, 0, static_cast<int>(lines_[drag_line].size()));
            }

            cursor_line_ = drag_line;
            cursor_column_ = drag_col;
            
            // 重置滚动条隐藏计时器
            scrollbar_timer_ = 0.0f;
            scrollbar_visible_ = true;
            scrollbar_opacity_ = 1.0f;
            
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

    // P3-1 Feature 1: 查找替换状态
    std::string search_text_;
    std::string replace_text_;
    std::vector<std::pair<int,int>> search_results_;  // (line, col)
    int current_match_idx_ = -1;
    bool search_case_sensitive_ = false;
    bool search_whole_word_ = false;
    bool search_regex_ = false;

    // P3-1 Feature 4: 多光标
    std::vector<std::pair<int,int>> extra_cursors_;  // 多光标位置 (line, col)

    // P3-1 Feature 6: 小地图
    bool minimap_visible_ = true;
    int minimap_width_ = 80;

    // P3-1 Feature 5: 代码片段存储
    std::unordered_map<std::string, std::string> snippets_;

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

        // 滚动条滑块（带透明度动画）
        if (scrollbar_opacity_ > 0.01f) {
            float ratio = static_cast<float>(visible_lines) / total_lines;
            int thumb_height = (std::max)(20, static_cast<int>(sb_height * ratio));
            float scroll_ratio = static_cast<float>(scroll_offset_) / (std::max)(1, total_lines - visible_lines);
            int thumb_y = bounds_.y + static_cast<int>((sb_height - thumb_height) * scroll_ratio);

            // 应用透明度动画
            color thumb_color = theme_.scrollbar;
            thumb_color.a = static_cast<uint8_t>(thumb_color.a * scrollbar_opacity_);
            
            renderer->draw_rect(rect(sb_x + 2, thumb_y, theme_.scrollbar_width - 4, thumb_height),
                thumb_color, color::transparent(), 0);
        }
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
                        // P3-1 Feature 2: 自动缩进 — 新行继承当前行缩进
                        std::string rest = lines_[cursor_line_].substr(cursor_column_);
                        lines_[cursor_line_] = lines_[cursor_line_].substr(0, cursor_column_);
                        std::string indent = get_line_indent(cursor_line_);
                        lines_.insert(lines_.begin() + cursor_line_ + 1, indent + rest);
                        cursor_line_++;
                        cursor_column_ = static_cast<int>(indent.size());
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

    /// 将像素偏移量转换为最近的列号（用于鼠标点击和拖拽）
    int pixel_to_column(ui_font* font, int pixel_x, int line_idx) const {
        if (line_idx < 0 || line_idx >= static_cast<int>(lines_.size())) return 0;
        const std::string& line = lines_[line_idx];
        if (line.empty()) return 0;

        // 逐字符累加宽度，找到最接近 pixel_x 的列
        int accumulated = 0;
        int col = 0;
        size_t byte_pos = 0;
        while (byte_pos < line.size()) {
            int char_len = text_metrics::utf8_char_len(line.c_str() + byte_pos);
            std::string ch = line.substr(byte_pos, char_len);
            int char_w = text_metrics::text_width(font, ch, theme_.font_size);
            if (accumulated + char_w / 2 > pixel_x) {
                // 距离当前字符中心更近，停在当前字符
                break;
            }
            accumulated += char_w;
            col++;
            byte_pos += char_len;
        }
        return (std::max)(0, (std::min)(col, static_cast<int>(line.size())));
    }

    void draw_line_with_selection(ui_renderer* renderer, const std::string& line,
                                   int text_x, int y, ui_font* font,
                                   int line_idx, int sel_start, int sel_end,
                                   int sel_start_col, int sel_end_col) {
        // P1-2: 先绘制选择区域背景，再绘制文本（确保文本不被选区遮盖）
        if (line_idx >= sel_start && line_idx <= sel_end) {
            int s_col = (line_idx == sel_start) ? sel_start_col : 0;
            int e_col = (line_idx == sel_end) ? sel_end_col : static_cast<int>(line.size());
            int sel_x = text_metrics::text_width(font, line.substr(0, s_col), theme_.font_size);
            int sel_w = text_metrics::text_width(font, line.substr(s_col, e_col - s_col), theme_.font_size);
            rect sel_rect(text_x + sel_x, y + 2, sel_w, theme_.line_height - 4);
            renderer->draw_rect(sel_rect, theme_.selection, color::transparent(), 0);
        }

        renderer->draw_text(line, point(text_x, y + 2), font, theme_.text);
    }

    // P3-1 Feature 6: 小地图渲染
    void draw_minimap(ui_renderer* renderer, int total_lines, int visible_lines,
                       int start_line, int content_width) {
        int mm_x = bounds_.x + content_width;
        int mm_y = bounds_.y;

        // 小地图背景
        rect mm_bg(mm_x, mm_y, minimap_width_, bounds_.height);
        renderer->draw_rect(mm_bg, color::from_hex(0x1A1A2E), color::transparent(), 0);

        // 可视区域指示器
        float line_scale = static_cast<float>(bounds_.height) / (std::max)(1, total_lines);
        int viewport_y = mm_y + static_cast<int>(start_line * line_scale);
        int viewport_h = (std::max)(4, static_cast<int>(visible_lines * line_scale));
        rect viewport_rect(mm_x + 2, viewport_y, minimap_width_ - 4, viewport_h);
        renderer->draw_rect(viewport_rect, color::from_hex(0x40406080), color::transparent(), 0);

        // 每 3 行绘制一个彩色点
        for (int i = 0; i < total_lines; i += 3) {
            if (i >= static_cast<int>(lines_.size())) break;
            const std::string& line = lines_[i];
            int dot_y = mm_y + static_cast<int>(i * line_scale);

            // 根据行内容颜色化
            color dot_color = color::from_hex(0x808080);
            if (!line.empty()) {
                if (line[0] == '/' || line[0] == '*') dot_color = color::from_hex(0x6A9955);       // 注释
                else if (line[0] == '#') dot_color = color::from_hex(0x9B9B9B);                     // 预处理
                else if (line.find("class") != std::string::npos || line.find("struct") != std::string::npos)
                    dot_color = color::from_hex(0x4EC9B0);  // 类型
                else if (line.find("void") != std::string::npos || line.find("int") != std::string::npos ||
                         line.find("auto") != std::string::npos)
                    dot_color = color::from_hex(0x569CD6);  // 关键字
                else if (line.find('"') != std::string::npos)
                    dot_color = color::from_hex(0xCE9178);  // 字符串
            }

            int dot_width = (std::min)(static_cast<int>(line.size()) / 4 + 1, minimap_width_ - 10);
            rect dot_rect(mm_x + 5, dot_y, dot_width, 1);
            renderer->draw_rect(dot_rect, dot_color, color::transparent(), 0);
        }
    }

    // 滚动条动画相关
    float scrollbar_opacity_ = 1.0f;     // 滚动条透明度
    float scrollbar_timer_ = 0.0f;       // 滚动条计时器
    float scrollbar_hide_delay_ = 2.0f;  // 滚动条隐藏延迟
    bool scrollbar_visible_ = true;      // 滚动条是否可见
    float animation_speed_ = 3.0f;       // 动画速度

    // 更新滚动条动画
    void update_scrollbar_animation(float dt) {
        scrollbar_timer_ += dt;
        if (scrollbar_timer_ >= scrollbar_hide_delay_ && scrollbar_visible_) {
            scrollbar_visible_ = false;
        }
        
        // 更新滚动条透明度动画
        float target_opacity = scrollbar_visible_ ? 1.0f : 0.0f;
        scrollbar_opacity_ += (target_opacity - scrollbar_opacity_) * animation_speed_ * dt;
    }
};

} // namespace control
} // namespace ui