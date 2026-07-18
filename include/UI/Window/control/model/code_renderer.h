#pragma once

// 代码语法高亮控件
// 接收代码文本 + 语言名，渲染语法高亮
// 支持多语言：C++、JavaScript、Python

#include "../base.h"
#include "../../core/ui_renderer.h"
#include "../../core/font_manager.h"
#include "../../core/text_metrics.h"
#include "../../theme.h"
#include <string>
#include <vector>
#include <algorithm>
#include <cctype>
#include <map>

namespace ui {
namespace control {

// 代码主题结构
struct code_theme {
    color keyword_color;       // 关键字
    color string_color;        // 字符串字面量
    color comment_color;       // 注释
    color number_color;        // 数字
    color preprocessor_color;  // 预处理器
    color operator_color;      // 操作符
    color bg_color;            // 代码块背景
    color text_color;          // 普通文本
    color line_number_color;   // 行号颜色
    color border_color;        // 边框颜色
    int border_radius = 8;     // 圆角

    int font_size = 14;
    int line_height = 22;
    int gutter_width = 50;
    std::string font_family = "Consolas";

    // 从主题管理器同步
    void apply_theme() {
        auto& pal = theme_manager::get().palette();
        if (bg_color.a == 0) bg_color = pal.surface_variant;
        if (text_color.a == 0) text_color = pal.on_surface;
        if (border_color.a == 0) border_color = pal.outline;
        if (line_number_color.a == 0) line_number_color = pal.outline;
    }
};

// 语法高亮 token 类型（复用 text_editor 的定义）
enum class code_token_type {
    normal, keyword, string_literal, comment, number,
    preprocessor, operator_c, type_name, function_name
};

// 高亮 token
struct code_token {
    code_token_type type = code_token_type::normal;
    int start = 0;
    int length = 0;
};

// 语言关键字注册表
struct language_registry {
    std::vector<std::string> keywords;
    std::vector<std::string> types;
    std::vector<std::string> builtins;
    std::vector<std::string> preprocessors;
};

// 代码语法高亮控件
class code_renderer : public control_base {
public:
    // === 工厂模式 ===
    static constexpr control_type get_static_type() {
        return control_type::code_renderer;
    }

    static control_base* create() { return new code_renderer(); }

    code_renderer() {
        bounds_ = rect(0, 0, 600, 400);
        theme_.bg_color = color::from_hex(0x1E1E1E);
        theme_.keyword_color = color::from_hex(0x569CD6);
        theme_.string_color = color::from_hex(0xCE9178);
        theme_.comment_color = color::from_hex(0x6A9955);
        theme_.number_color = color::from_hex(0xB5CEA8);
        theme_.preprocessor_color = color::from_hex(0x9B9B9B);
        theme_.operator_color = color::from_hex(0xD4D4D4);
        theme_.text_color = color::from_hex(0xD4D4D4);
        theme_.line_number_color = color::from_hex(0x858585);
        theme_.border_color = color::from_hex(0x333333);
        init_language_registry();
    }

    control_type get_type() const override { return control_type::code_renderer; }

    // === 核心接口 ===
    void set_code(const std::string& code, const std::string& language = "") {
        code_ = code;
        language_ = language;
        parse_lines();
    }

    const std::string& get_code() const { return code_; }
    const std::string& get_language() const { return language_; }

    // === 配置 ===
    void set_show_line_numbers(bool show) { show_line_numbers_ = show; }
    void set_font_size(int size) { theme_.font_size = size; }
    void set_word_wrap(bool wrap) { word_wrap_ = wrap; }

    // === 主题 ===
    void set_theme(const code_theme& theme) { theme_ = theme; }
    const code_theme& get_theme() const { return theme_; }

    // === 语言注册表 ===
    void set_language_registry(const std::string& lang, const language_registry& reg) {
        language_regs_[lang] = reg;
    }

    // === 渲染 ===
    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer || code_.empty()) return;

        // 同步主题
        theme_.apply_theme();

        auto* font = font_manager::instance().get_default_font(theme_.font_size);

        // 计算内容区域
        int content_x = bounds_.x + 8;
        int content_y = bounds_.y + 8;
        int content_w = bounds_.width - 16;
        int gutter_w = show_line_numbers_ ? theme_.gutter_width : 0;
        int text_x = content_x + gutter_w;

        // 绘制背景（圆角矩形）
        renderer->draw_rect(bounds_, theme_.bg_color, theme_.border_color, theme_.border_radius);

        // 绘制行号区域背景
        if (show_line_numbers_) {
            rect gutter_rect(bounds_.x + 4, bounds_.y + 4, gutter_w - 8, bounds_.height - 8);
            renderer->draw_rect(gutter_rect, theme_.bg_color.darker(0.1f), color::transparent(), 0);
        }

        // 绘制代码行
        int line_y = content_y;
        for (size_t i = 0; i < lines_.size(); ++i) {
            // 行号
            if (show_line_numbers_) {
                std::string line_num = std::to_string(i + 1);
                int num_w = text_metrics::text_width(font, line_num, theme_.font_size);
                renderer->draw_text(
                    line_num,
                    point(content_x + gutter_w - num_w - 12, line_y),
                    font,
                    theme_.line_number_color
                );
            }

            // 语法高亮
            const std::string& line = lines_[i];
            if (!line.empty()) {
                auto tokens = tokenize_line(line);
                int x_offset = text_x;

                for (const auto& token : tokens) {
                    std::string token_text = line.substr(token.start, token.length);
                    color token_color = get_token_color(token.type);

                    renderer->draw_text(
                        token_text,
                        point(x_offset, line_y),
                        font,
                        token_color
                    );
                    x_offset += text_metrics::text_width(font, token_text, theme_.font_size);
                }
            }

            line_y += theme_.line_height;
        }
    }

    // === 静态渲染方法 ===
    static int render_block(ui_renderer* renderer, const std::string& code, const std::string& language, const code_theme& theme, int x, int y, int max_width) {
        code_renderer temp_renderer;
        temp_renderer.set_code(code, language);
        temp_renderer.set_theme(theme);
        temp_renderer.set_show_line_numbers(true);

        int line_count = 0;
        for (char c : code) {
            if (c == '\n') line_count++;
        }
        if (!code.empty() && code.back() != '\n') line_count++;

        int code_height = line_count * theme.line_height + theme.font_size * 2;

        rect code_bounds(x, y, max_width, code_height);
        temp_renderer.set_bounds(code_bounds);
        temp_renderer.render(renderer);

        return code_height + theme.font_size;
    }

    // === 焦点 ===
    bool is_focusable() const override { return false; }

private:
    std::string code_;
    std::string language_;
    std::vector<std::string> lines_;
    code_theme theme_;
    bool show_line_numbers_ = true;
    bool word_wrap_ = false;
    std::map<std::string, language_registry> language_regs_;

    // 初始化语言注册表
    void init_language_registry() {
        // C++ 关键字
        language_registry cpp_reg;
        cpp_reg.keywords = {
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
            "volatile", "while"
        };
        cpp_reg.types = {
            "int", "char", "bool", "float", "double", "void", "auto",
            "size_t", "uint8_t", "uint16_t", "uint32_t", "uint64_t",
            "int8_t", "int16_t", "int32_t", "int64_t", "string", "vector"
        };
        cpp_reg.preprocessors = {
            "include", "define", "ifdef", "ifndef", "endif", "pragma", "error"
        };
        language_regs_["cpp"] = cpp_reg;
        language_regs_["c++"] = cpp_reg;
        language_regs_["c"] = cpp_reg;

        // JavaScript 关键字
        language_registry js_reg;
        js_reg.keywords = {
            "async", "await", "break", "case", "catch", "class", "const",
            "continue", "debugger", "default", "delete", "do", "else",
            "export", "extends", "false", "finally", "for", "function",
            "if", "import", "in", "instanceof", "let", "new", "null",
            "return", "static", "super", "switch", "this", "throw", "true",
            "try", "typeof", "undefined", "var", "void", "while", "with", "yield"
        };
        js_reg.types = {
            "Array", "Object", "String", "Number", "Boolean", "Function",
            "Promise", "Map", "Set", "Date", "RegExp"
        };
        language_regs_["js"] = js_reg;
        language_regs_["javascript"] = js_reg;

        // Python 关键字
        language_registry py_reg;
        py_reg.keywords = {
            "False", "None", "True", "and", "as", "assert", "async", "await",
            "break", "class", "continue", "def", "del", "elif", "else",
            "except", "finally", "for", "from", "global", "if", "import",
            "in", "is", "lambda", "nonlocal", "not", "or", "pass", "raise",
            "return", "try", "while", "with", "yield"
        };
        py_reg.types = {
            "int", "float", "str", "bool", "list", "dict", "set", "tuple",
            "None", "object", "bytes", "bytearray"
        };
        py_reg.builtins = {
            "print", "len", "range", "open", "input", "type", "isinstance",
            "enumerate", "zip", "map", "filter", "sorted", "reversed", "sum",
            "min", "max", "abs", "round", "int", "float", "str", "list", "dict"
        };
        language_regs_["py"] = py_reg;
        language_regs_["python"] = py_reg;
    }

    // 解析代码为行
    void parse_lines() {
        lines_.clear();
        std::string current;
        for (char c : code_) {
            if (c == '\n') {
                lines_.push_back(current);
                current.clear();
            } else if (c == '\r') {
                // 跳过 \r
            } else {
                current += c;
            }
        }
        if (!current.empty()) {
            lines_.push_back(current);
        }
    }

    // 分词一行代码
    std::vector<code_token> tokenize_line(const std::string& line) {
        std::vector<code_token> tokens;

        // 根据语言选择分词器
        if (language_ == "cpp" || language_ == "c++" || language_ == "c") {
            return tokenize_cpp_line(line);
        } else if (language_ == "js" || language_ == "javascript") {
            return tokenize_js_line(line);
        } else if (language_ == "py" || language_ == "python") {
            return tokenize_python_line(line);
        }

        // 默认：简单分词
        return tokenize_generic(line);
    }

    // C++ 分词（复用 text_editor 的逻辑）
    std::vector<code_token> tokenize_cpp_line(const std::string& line) {
        std::vector<code_token> tokens;
        if (line.empty()) return tokens;

        bool in_string = false;
        bool in_char = false;
        bool in_single_comment = false;
        int word_start = -1;
        size_t i = 0;

        auto flush_word = [&](size_t end) {
            if (word_start >= 0) {
                std::string word = line.substr(word_start, end - word_start);
                code_token token;
                token.start = word_start;
                token.length = static_cast<int>(end - word_start);

                // 判断 token 类型
                auto& reg = language_regs_["cpp"];
                if (std::find(reg.keywords.begin(), reg.keywords.end(), word) != reg.keywords.end()) {
                    token.type = code_token_type::keyword;
                } else if (std::find(reg.types.begin(), reg.types.end(), word) != reg.types.end()) {
                    token.type = code_token_type::type_name;
                } else {
                    token.type = code_token_type::normal;
                }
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
                    code_token token;
                    token.start = word_start;
                    token.length = static_cast<int>(i - word_start + 1);
                    token.type = code_token_type::string_literal;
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
                    code_token token;
                    token.start = word_start;
                    token.length = static_cast<int>(i - word_start + 1);
                    token.type = code_token_type::string_literal;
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
                code_token token;
                token.start = static_cast<int>(i);
                token.length = static_cast<int>(line.size() - i);
                token.type = code_token_type::comment;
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
                code_token token;
                token.start = static_cast<int>(i);
                token.length = static_cast<int>(line.size() - i);
                token.type = code_token_type::preprocessor;
                tokens.push_back(token);
                return tokens;
            }

            // 数字
            if (std::isdigit(c) && word_start < 0) {
                flush_word(i);
                word_start = static_cast<int>(i);
                while (i < line.size() && (std::isdigit(line[i]) || line[i] == '.' ||
                       line[i] == 'x' || line[i] == 'X' ||
                       (line[i] >= 'a' && line[i] <= 'f') ||
                       (line[i] >= 'A' && line[i] <= 'F'))) {
                    i++;
                }
                code_token token;
                token.start = word_start;
                token.length = static_cast<int>(i - word_start);
                token.type = code_token_type::number;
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

    // JavaScript 分词
    std::vector<code_token> tokenize_js_line(const std::string& line) {
        std::vector<code_token> tokens;
        if (line.empty()) return tokens;

        bool in_string = false;
        bool in_template = false;
        bool in_single_comment = false;
        int word_start = -1;
        size_t i = 0;

        auto flush_word = [&](size_t end) {
            if (word_start >= 0) {
                std::string word = line.substr(word_start, end - word_start);
                code_token token;
                token.start = word_start;
                token.length = static_cast<int>(end - word_start);

                auto& reg = language_regs_["js"];
                if (std::find(reg.keywords.begin(), reg.keywords.end(), word) != reg.keywords.end()) {
                    token.type = code_token_type::keyword;
                } else if (std::find(reg.types.begin(), reg.types.end(), word) != reg.types.end()) {
                    token.type = code_token_type::type_name;
                } else {
                    token.type = code_token_type::normal;
                }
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
                    code_token token;
                    token.start = word_start;
                    token.length = static_cast<int>(i - word_start + 1);
                    token.type = code_token_type::string_literal;
                    tokens.push_back(token);
                    word_start = -1;
                    in_string = false;
                }
                i++;
                continue;
            }

            if (in_template) {
                if (c == '\\' && i + 1 < line.size()) { i += 2; continue; }
                if (c == '`') {
                    code_token token;
                    token.start = word_start;
                    token.length = static_cast<int>(i - word_start + 1);
                    token.type = code_token_type::string_literal;
                    tokens.push_back(token);
                    word_start = -1;
                    in_template = false;
                }
                i++;
                continue;
            }

            // 注释
            if (c == '/' && i + 1 < line.size() && line[i + 1] == '/') {
                flush_word(i);
                code_token token;
                token.start = static_cast<int>(i);
                token.length = static_cast<int>(line.size() - i);
                token.type = code_token_type::comment;
                tokens.push_back(token);
                break;
            }

            // 字符串
            if (c == '"' || c == '\'') {
                flush_word(i);
                word_start = static_cast<int>(i);
                in_string = true;
                i++;
                continue;
            }

            // 模板字符串
            if (c == '`') {
                flush_word(i);
                word_start = static_cast<int>(i);
                in_template = true;
                i++;
                continue;
            }

            // 数字
            if (std::isdigit(c) && word_start < 0) {
                flush_word(i);
                word_start = static_cast<int>(i);
                while (i < line.size() && (std::isdigit(line[i]) || line[i] == '.' || line[i] == 'x' || line[i] == 'X')) {
                    i++;
                }
                code_token token;
                token.start = word_start;
                token.length = static_cast<int>(i - word_start);
                token.type = code_token_type::number;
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

    // Python 分词
    std::vector<code_token> tokenize_python_line(const std::string& line) {
        std::vector<code_token> tokens;
        if (line.empty()) return tokens;

        bool in_string = false;
        bool in_fstring = false;
        int word_start = -1;
        size_t i = 0;

        auto flush_word = [&](size_t end) {
            if (word_start >= 0) {
                std::string word = line.substr(word_start, end - word_start);
                code_token token;
                token.start = word_start;
                token.length = static_cast<int>(end - word_start);

                auto& reg = language_regs_["python"];
                if (std::find(reg.keywords.begin(), reg.keywords.end(), word) != reg.keywords.end()) {
                    token.type = code_token_type::keyword;
                } else if (std::find(reg.types.begin(), reg.types.end(), word) != reg.types.end()) {
                    token.type = code_token_type::type_name;
                } else if (std::find(reg.builtins.begin(), reg.builtins.end(), word) != reg.builtins.end()) {
                    token.type = code_token_type::function_name;
                } else {
                    token.type = code_token_type::normal;
                }
                tokens.push_back(token);
                word_start = -1;
            }
        };

        while (i < line.size()) {
            char c = line[i];

            if (in_string) {
                if (c == '\\' && i + 1 < line.size()) { i += 2; continue; }
                if (c == '"' || c == '\'') {
                    code_token token;
                    token.start = word_start;
                    token.length = static_cast<int>(i - word_start + 1);
                    token.type = code_token_type::string_literal;
                    tokens.push_back(token);
                    word_start = -1;
                    in_string = false;
                }
                i++;
                continue;
            }

            // 注释
            if (c == '#') {
                flush_word(i);
                code_token token;
                token.start = static_cast<int>(i);
                token.length = static_cast<int>(line.size() - i);
                token.type = code_token_type::comment;
                tokens.push_back(token);
                break;
            }

            // 字符串
            if (c == '"' || c == '\'') {
                flush_word(i);
                word_start = static_cast<int>(i);
                in_string = true;
                i++;
                continue;
            }

            // 数字
            if (std::isdigit(c) && word_start < 0) {
                flush_word(i);
                word_start = static_cast<int>(i);
                while (i < line.size() && (std::isdigit(line[i]) || line[i] == '.' || line[i] == 'x' || line[i] == 'X')) {
                    i++;
                }
                code_token token;
                token.start = word_start;
                token.length = static_cast<int>(i - word_start);
                token.type = code_token_type::number;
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

    // 通用分词
    std::vector<code_token> tokenize_generic(const std::string& line) {
        std::vector<code_token> tokens;
        if (line.empty()) return tokens;

        bool in_string = false;
        int word_start = -1;
        size_t i = 0;

        auto flush_word = [&](size_t end) {
            if (word_start >= 0) {
                code_token token;
                token.start = word_start;
                token.length = static_cast<int>(end - word_start);
                token.type = code_token_type::normal;
                tokens.push_back(token);
                word_start = -1;
            }
        };

        while (i < line.size()) {
            char c = line[i];

            if (in_string) {
                if (c == '\\' && i + 1 < line.size()) { i += 2; continue; }
                if (c == '"' || c == '\'') {
                    code_token token;
                    token.start = word_start;
                    token.length = static_cast<int>(i - word_start + 1);
                    token.type = code_token_type::string_literal;
                    tokens.push_back(token);
                    word_start = -1;
                    in_string = false;
                }
                i++;
                continue;
            }

            // 字符串
            if (c == '"' || c == '\'') {
                flush_word(i);
                word_start = static_cast<int>(i);
                in_string = true;
                i++;
                continue;
            }

            // 数字
            if (std::isdigit(c) && word_start < 0) {
                flush_word(i);
                word_start = static_cast<int>(i);
                while (i < line.size() && (std::isdigit(line[i]) || line[i] == '.')) {
                    i++;
                }
                code_token token;
                token.start = word_start;
                token.length = static_cast<int>(i - word_start);
                token.type = code_token_type::number;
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
    color get_token_color(code_token_type type) {
        switch (type) {
            case code_token_type::keyword: return theme_.keyword_color;
            case code_token_type::string_literal: return theme_.string_color;
            case code_token_type::comment: return theme_.comment_color;
            case code_token_type::number: return theme_.number_color;
            case code_token_type::preprocessor: return theme_.preprocessor_color;
            case code_token_type::operator_c: return theme_.operator_color;
            case code_token_type::type_name: return theme_.keyword_color;
            case code_token_type::function_name: return theme_.keyword_color.lighter(0.2f);
            default: return theme_.text_color;
        }
    }
};

} // namespace control
} // namespace ui