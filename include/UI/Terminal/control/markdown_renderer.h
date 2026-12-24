#pragma once

/**
 * @file markdown_renderer.h
 * @brief Markdown渲染控件 - 支持标题/粗体/代码块等格式
 *
 * 继承 terminal_widget 基类（Mixin组合 + CRTP架构），
 * 支持Markdown解析与终端字符画渲染，包括：
 *   - 标题（H1/H2/H3）带装饰
 *   - 粗体/斜体内联格式
 *   - 行内代码与代码块（带语言标注）
 *   - 引用块、列表项、分隔线
 *   - 链接（文本显示）
 *   - 键盘滚动（方向键/Page Up/Down/Home/End）
 *   - 滚动条渲染
 */

#include "widget.h"
#include "../primitives.h"
#include "../text_utils.h"
#include <vector>
#include <string>
#include <sstream>
#include <algorithm>

namespace ui {
namespace terminal {

/// @brief Markdown元素类型
enum class md_element_type {
    text, heading, bold, italic, code_inline, code_block,
    list_item, blockquote, link, image, separator
};

/// @brief Markdown元素
struct md_element {
    md_element_type type;
    std::string content;
    int level = 0;              ///< 标题级别（1-6）
    std::string language;       ///< 代码块语言标注
};

/// @brief Markdown渲染控件（只读）
///
/// 继承 terminal_widget，遵循现有架构：
/// - 通过 set_markdown() 设置内容，自动解析为段落元素
/// - render() 将解析结果绘制到终端画布
/// - handle_key() 处理滚动交互
///
/// 使用 opencode 主题默认配色，可通过 set_theme_override() 覆盖。
class terminal_markdown_renderer : public terminal_widget {
public:
    terminal_markdown_renderer() = default;
    explicit terminal_markdown_renderer(const rect& r) { set_bounds(r); }

    // ===== Markdown内容 =====
    void set_markdown(const std::string& md) {
        markdown_ = md;
        parse_markdown();
    }

    const std::string& markdown() const { return markdown_; }

    // ===== 显示选项 =====
    void set_wrap_width(int w) { wrap_width_ = w; }
    int wrap_width() const { return wrap_width_; }

    void set_show_cursor(bool show) { show_cursor_ = show; }
    bool show_cursor() const { return show_cursor_; }

    // ===== 滚动控制 =====
    void scroll_to_top() { scroll_y_ = 0; }
    void scroll_to_bottom() { scroll_y_ = max_scroll(); }

    // ===== 更新与渲染 =====
    void update(int delta_ms) override {
        terminal_widget::update(delta_ms);
    }

    void render(canvas& cvs) override {
        if (!is_visible()) return;
        const rect& b = get_bounds();
        if (b.is_empty()) return;

        const auto& pal = palette();
        int y = b.y - scroll_y_;
        // 可视上下界：段落按行裁剪到 bounds 内，滚动时不画到控件之外
        const int top = b.y;
        const int bottom = b.y + b.height;

        for (const auto& para : paragraphs_) {
            int para_h = calculate_paragraph_height(para, b.width);
            if (y + para_h > b.y && y < b.y + b.height) {
                render_paragraph(cvs, para, b.x, y, b.width, top, bottom);
            }
            y += para_h;
        }

        // 计算总高度
        total_height_ = y + scroll_y_ - b.y;

        // 滚动条
        if (total_height_ > b.height) {
            render_scrollbar(cvs, b);
        }
    }

    // ===== 键盘事件（滚动）=====
    bool handle_key(int key_code) override {
        if (!is_enabled()) return false;

        switch (key_code) {
            case 0x0100: scroll_up(3); return true;    // Up
            case 0x0101: scroll_down(3); return true;  // Down
            case 0x0107: scroll_up(10); return true;   // Page Up
            case 0x0108: scroll_down(10); return true; // Page Down
            case 0x0105: scroll_y_ = 0; return true;   // Home
            case 0x0106: scroll_y_ = max_scroll(); return true; // End
            case terminal_ui_manager::kMouseWheelUpKey:
                scroll_up(3); return true;
            case terminal_ui_manager::kMouseWheelDownKey:
                scroll_down(3); return true;
        }
        return false;
    }

    /// @brief 鼠标滚轮直接滚动详情；move 驱动悬浮态
    bool handle_mouse(const terminal_mouse_event& m, const rect& bounds) override {
        if (!is_enabled() || !is_visible() || !bounds.contains(m.x, m.y)) {
            set_hovered(false);
            return false;
        }
        if (m.type == terminal_mouse_event::kind::move) {
            set_hovered(true);
            return true;
        }
        if (m.type == terminal_mouse_event::kind::wheel) {
            if (m.wheel_delta >= 0) scroll_up(3);
            else scroll_down(3);
            return true;
        }
        return false;
    }

    bool is_focusable() const override { return true; }

private:
    std::string markdown_;
    std::vector<md_element> paragraphs_;
    int scroll_y_ = 0;
    int total_height_ = 0;
    int wrap_width_ = 60;
    bool show_cursor_ = false;

    // ===== Markdown解析 =====

    void parse_markdown() {
        paragraphs_.clear();
        std::istringstream stream(markdown_);
        std::string line;

        while (std::getline(stream, line)) {
            // 检查标题（从最长前缀开始匹配，避免误判）
            if (line.size() >= 4 && line[0] == '#' && line[1] == '#' && line[2] == '#' && line[3] == ' ') {
                paragraphs_.push_back({md_element_type::heading, line.substr(4), 3});
                continue;
            }
            if (line.size() >= 3 && line[0] == '#' && line[1] == '#' && line[2] == ' ') {
                paragraphs_.push_back({md_element_type::heading, line.substr(3), 2});
                continue;
            }
            if (line.size() >= 2 && line[0] == '#' && line[1] == ' ') {
                paragraphs_.push_back({md_element_type::heading, line.substr(2), 1});
                continue;
            }

            // 检查代码块
            if (line.size() >= 3 && line[0] == '`' && line[1] == '`' && line[2] == '`') {
                std::string lang = line.substr(3);
                std::string code;
                while (std::getline(stream, line)) {
                    if (line.size() >= 3 && line[0] == '`' && line[1] == '`' && line[2] == '`') {
                        break;
                    }
                    code += line + "\n";
                }
                paragraphs_.push_back({md_element_type::code_block, code, 0, lang});
                continue;
            }

            // 检查分隔线（整行仅含 --- 或 ***）
            if (is_separator_line(line)) {
                paragraphs_.push_back({md_element_type::separator, ""});
                continue;
            }

            // 检查引用
            if (line.size() >= 2 && line[0] == '>' && line[1] == ' ') {
                paragraphs_.push_back({md_element_type::blockquote, line.substr(2)});
                continue;
            }

            // 检查无序列表
            if ((line.size() >= 2 && line[0] == '-' && line[1] == ' ') ||
                (line.size() >= 2 && line[0] == '*' && line[1] == ' ')) {
                paragraphs_.push_back({md_element_type::list_item, line.substr(2)});
                continue;
            }

            // 检查有序列表
            if (line.size() > 2 && std::isdigit(static_cast<unsigned char>(line[0])) && line[1] == '.') {
                paragraphs_.push_back({md_element_type::list_item, line.substr(2)});
                continue;
            }

            // 普通文本
            if (!line.empty()) {
                paragraphs_.push_back({md_element_type::text, line});
            }
        }
    }

    /// @brief 判断一行是否为分隔线（仅含 - 或 * 及空格）
    static bool is_separator_line(const std::string& line) {
        if (line.empty()) return false;
        char first = line[0];
        if (first != '-' && first != '*') return false;
        for (char c : line) {
            if (c != first && c != ' ') return false;
        }
        // 至少连续3个相同字符
        int count = 0;
        for (char c : line) {
            if (c == first) ++count;
        }
        return count >= 3;
    }

    // ===== 渲染逻辑 =====

    void render_paragraph(canvas& cvs, const md_element& para, int x, int y,
                          int width, int top, int bottom) {
        const auto& pal = palette();
        // 行级裁剪：只画落在 [top, bottom) 内的行，段落超出 bounds 的部分跳过
        auto row_visible = [top, bottom](int row) { return row >= top && row < bottom; };

        switch (para.type) {
            case md_element_type::heading: {
                terminal_color fg = pal.title;
                if (para.level == 1) {
                    if (row_visible(y)) {
                        cvs.draw_text_bounded(x, y, width, para.content, fg, pal.bg,
                                              cell_flags::bold);
                    }
                    // 标题装饰线（长度取截断后正文的显示宽度，非字节数）
                    if (row_visible(y + 1)) {
                        const int line_len = text_utils::string_width(
                            text_utils::truncate_utf8(para.content, width));
                        for (int i = 0; i < line_len; ++i)
                            cvs.set_cell(x + i, y + 1, cell{U'\u2500', pal.accent, pal.bg});
                    }
                } else if (row_visible(y)) {
                    cvs.draw_text_bounded(x, y, width, para.content, fg, pal.bg,
                                          para.level == 2 ? cell_flags::bold
                                                          : cell_flags::none);
                }
                break;
            }

            case md_element_type::code_block: {
                // 代码块背景：逐行 UTF-8 安全绘制，上方滚出与下方溢出都裁剪
                std::istringstream stream(para.content);
                std::string line;
                int line_y = y;
                const int stop = (std::min)(y + (std::max)(1, get_bounds().height), bottom);
                while (std::getline(stream, line)) {
                    if (line_y >= stop) break;
                    if (line_y >= top) {
                        cvs.draw_text_bounded(x, line_y, width, line, pal.accent,
                                              pal.input_bg);
                    }
                    ++line_y;
                }
                break;
            }

            case md_element_type::blockquote: {
                // 引用块左边框（3 行，逐行裁剪）
                for (int i = 0; i < 3; ++i) {
                    if (row_visible(y + i))
                        cvs.set_cell(x, y + i, cell{U'\u2502', pal.accent, pal.bg});
                }
                if (row_visible(y + 1)) {
                    cvs.draw_text_bounded(x + 2, y + 1, width - 2, para.content,
                                          pal.dim, pal.bg);
                }
                break;
            }

            case md_element_type::list_item: {
                if (!row_visible(y)) break;
                cvs.set_cell(x, y, cell{U'\u2022', pal.accent, pal.bg});
                cvs.draw_text_bounded(x + 2, y, width - 2, para.content, pal.fg, pal.bg);
                break;
            }

            case md_element_type::separator: {
                if (!row_visible(y)) break;
                for (int i = 0; i < width; ++i)
                    cvs.set_cell(x + i, y, cell{U'\u2500', pal.dim, pal.bg});
                break;
            }

            default: {
                // 普通文本（处理内联格式）
                if (row_visible(y)) {
                    render_inline_text(cvs, para.content, x, y, width);
                }
                break;
            }
        }
    }

    /// 扫描普通文本段的结束位置：遇到成对粗体或行内代码标记即停（UTF-8 安全，
    /// 标记只可能是 ASCII 字节，多字节序列的续字节永不等于标记字符）
    static size_t scan_plain_end(const std::string& text, size_t pos) {
        for (size_t i = pos; i < text.size(); ++i) {
            const char c = text[i];
            if (c == '*') {
                if (i + 1 < text.size() && text[i + 1] == '*' &&
                    text.find("**", i + 2) != std::string::npos) {
                    return i;
                }
            } else if (c == '`') {
                if (text.find('`', i + 1) != std::string::npos) {
                    return i;
                }
            }
        }
        return text.size();
    }

    /// 画一段 UTF-8 文本到宽度上限内，返回实际占用的显示宽度（列数）
    static int draw_run(canvas& cvs, const std::string& run, int x, int y, int width,
                        const terminal_color& fg, const terminal_color& bg,
                        cell_flags flags = cell_flags::none) {
        if (width <= 0 || run.empty()) return 0;
        const std::string clipped = text_utils::truncate_utf8(run, width);
        cvs.draw_text(x, y, clipped, fg, bg, flags);
        return text_utils::string_width(clipped);
    }

    /// 内联渲染：粗体 / 行内代码 / 普通文本。整段按 UTF-8 码点解码并按显示宽度
    /// 推进，中文等多字节文本不再按字节碎裂
    void render_inline_text(canvas& cvs, const std::string& text, int x, int y, int width) {
        const auto& pal = palette();
        size_t pos = 0;
        int x_offset = 0;

        while (pos < text.size() && x_offset < width) {
            // 检查粗体标记（两个星号夹正文）
            if (pos + 1 < text.size() && text[pos] == '*' && text[pos + 1] == '*') {
                size_t end = text.find("**", pos + 2);
                if (end != std::string::npos) {
                    const std::string bold_text = text.substr(pos + 2, end - pos - 2);
                    x_offset += draw_run(cvs, bold_text, x + x_offset, y,
                                         width - x_offset, pal.fg, pal.bg,
                                         cell_flags::bold);
                    pos = end + 2;
                    continue;
                }
            }

            // 检查行内代码标记（单反引号夹正文）
            if (text[pos] == '`') {
                size_t end = text.find('`', pos + 1);
                if (end != std::string::npos) {
                    const std::string code_text = text.substr(pos + 1, end - pos - 1);
                    x_offset += draw_run(cvs, code_text, x + x_offset, y,
                                         width - x_offset, pal.accent, pal.input_bg);
                    pos = end + 1;
                    continue;
                }
            }

            // 普通文本段：一次画到下一个标记处（UTF-8 解码与截断都在画布层完成）
            size_t end = scan_plain_end(text, pos);
            if (end <= pos) end = pos + 1;  // 防御：标记分支已排除，理应不会触发
            const std::string run = text.substr(pos, end - pos);
            const int used = draw_run(cvs, run, x + x_offset, y, width - x_offset,
                                      pal.fg, pal.bg);
            x_offset += used;
            pos = end;
        }
    }

    int calculate_paragraph_height(const md_element& para, int /*width*/) const {
        switch (para.type) {
            case md_element_type::heading:
                return (para.level == 1) ? 2 : 1;
            case md_element_type::code_block: {
                int lines = 0;
                std::istringstream stream(para.content);
                std::string line;
                while (std::getline(stream, line)) ++lines;
                return (std::max)(1, lines);
            }
            case md_element_type::blockquote:
                return 3;
            default:
                return 1;
        }
    }

    // ===== 滚动逻辑 =====

    void scroll_up(int delta) { scroll_y_ = (std::max)(0, scroll_y_ - delta); }
    void scroll_down(int delta) { scroll_y_ = (std::min)(max_scroll(), scroll_y_ + delta); }
    int max_scroll() const { return (std::max)(0, total_height_ - get_bounds().height); }

    void render_scrollbar(canvas& cvs, const rect& b) {
        const auto& pal = palette();
        int scrollbar_x = b.x + b.width - 1;
        int scrollbar_h = b.height;

        if (total_height_ <= 0 || scrollbar_h <= 0) return;

        int thumb_h = (std::max)(1, scrollbar_h * b.height / total_height_);
        int scroll_range = total_height_ - b.height;
        int thumb_y = b.y;
        if (scroll_range > 0) {
            thumb_y = b.y + (scrollbar_h - thumb_h) * scroll_y_ / scroll_range;
        }

        // 背景轨道
        for (int y = b.y; y < b.y + scrollbar_h; ++y)
            cvs.set_cell(scrollbar_x, y, cell{U'\u2502', pal.dim, pal.bg});

        // 滑块
        for (int y = thumb_y; y < thumb_y + thumb_h; ++y)
            cvs.set_cell(scrollbar_x, y, cell{U'\u2588',
                                               is_hovered() ? pal.title : pal.accent,
                                               pal.bg});
    }
};

} // namespace terminal
} // namespace ui