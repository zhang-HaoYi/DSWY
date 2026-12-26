#pragma once

/**
 * @file primitives.h
 * @brief 基本图形绘制原语
 *
 * 提供高级绘图功能：文本对齐、进度条、表格、边框装饰等
 * 默认使用 OpenCode 风格配色，可通过参数自定义
 */

#include "canvas.h"
#include "i18n.h"
#include <string>
#include <string_view>
#include <vector>
#include <algorithm>
#include <cmath>

namespace ui {
namespace terminal {

namespace primitives {

/**
 * @brief 绘制对齐文本
 */
inline void draw_aligned_text(canvas& cvs, const rect& area, std::string_view text,
                              horizontal_align h_align = horizontal_align::left,
                              vertical_align v_align = vertical_align::top,
                              const terminal_color& fg = terminal_color::default_color(),
                              const terminal_color& bg = terminal_color::default_color(),
                              cell_flags flags = cell_flags::none,
                              const ui::widget::TextPolicy& policy = ui::widget::TextPolicy{}) {
    if (area.is_empty()) return;

    std::string translated = tr(std::string(text));
    std::string truncated = text_utils::truncate_utf8_with_ellipsis(
        translated, area.width, policy);
    int txt_w = text_utils::string_width(truncated);
    int x = area.x;
    int y = area.y;

    switch (h_align) {
        case horizontal_align::center:
            x = area.x + (area.width - txt_w) / 2;
            break;
        case horizontal_align::right:
            x = area.x + area.width - txt_w;
            break;
        default: break;
    }
    x = (std::max)(area.x, (std::min)(x, area.x + area.width - txt_w));

    switch (v_align) {
        case vertical_align::center:
            y = area.y + area.height / 2;
            break;
        case vertical_align::bottom:
            y = area.y + area.height - 1;
            break;
        default: break;
    }

    cvs.draw_text(x, y, truncated, fg, bg, flags);
}

/**
 * @brief 绘制多行文本（自动换行）
 */
inline void draw_multiline_text(canvas& cvs, const rect& area, std::string_view text,
                                const terminal_color& fg = terminal_color::default_color(),
                                const terminal_color& bg = terminal_color::default_color(),
                                cell_flags flags = cell_flags::none) {
    if (area.is_empty()) return;

    std::string translated = tr_format(std::string(text));
    int x = area.x;
    int y = area.y;
    size_t i = 0;
    size_t line_start = 0;
    int line_width = 0;

    while (i < translated.length() && y < area.y + area.height) {
        size_t prev_i = i;
        char32_t codepoint = text_utils::decode_utf8(translated, i);
        int cw = text_utils::char_width(codepoint);

        if (codepoint == U'\n') {
            cvs.draw_text(x, y, std::string_view(translated).substr(line_start, prev_i - line_start), fg, bg, flags);
            ++y;
            line_start = i;
            line_width = 0;
        } else if (line_width + cw > area.width) {
            if (line_width > 0) {
                cvs.draw_text(x, y, std::string_view(translated).substr(line_start, prev_i - line_start), fg, bg, flags);
                ++y;
            }
            line_start = prev_i;
            line_width = cw;
        } else {
            line_width += cw;
        }
    }

    if (line_start < translated.length() && y < area.y + area.height) {
        std::string remaining = text_utils::truncate_utf8(
            std::string_view(translated).substr(line_start), area.width);
        cvs.draw_text(x, y, remaining, fg, bg, flags);
    }
}

/**
 * @brief 绘制圆形（近似）
 */
inline void draw_circle(canvas& cvs, int cx, int cy, int radius, char32_t ch = U'●',
                        const terminal_color& fg = terminal_color::default_color(),
                        const terminal_color& bg = terminal_color::default_color(),
                        fill_mode mode = fill_mode::outline) {
    if (radius <= 0) return;

    int r_sq = radius * radius;
    for (int y = -radius; y <= radius; ++y) {
        for (int x = -radius; x <= radius; ++x) {
            int dist_sq = x * x + y * y;
            if (mode == fill_mode::filled) {
                if (dist_sq <= r_sq)
                    cvs.set_cell(cx + x, cy + y, cell{ch, fg, bg});
            } else {
                int inner_r_sq = (radius - 1) * (radius - 1);
                if (dist_sq <= r_sq && dist_sq > inner_r_sq)
                    cvs.set_cell(cx + x, cy + y, cell{ch, fg, bg});
            }
        }
    }
}

/**
 * @brief 绘制进度条（合并带文本/不带文本版本）
 *
 * 默认使用 OpenCode 配色：填充淡蓝，背景灰色
 */
inline void draw_progress_bar(canvas& cvs, const rect& area, float progress,
                              const terminal_color& fill_color = colors::opencode::accent,
                              const terminal_color& empty_color = colors::opencode::dim,
                              const terminal_color& text_color = colors::opencode::fg,
                              bool show_text = true,
                              char32_t fill_char = U'█',
                              char32_t empty_char = U'░') {
    if (area.is_empty()) return;

    progress = std::clamp(progress, 0.0f, 1.0f);
    int fill_width = static_cast<int>(progress * area.width);

    for (int y = area.y; y < area.y + area.height; ++y) {
        for (int x = area.x; x < area.x + area.width; ++x) {
            if (x < area.x + fill_width)
                cvs.set_cell(x, y, cell{fill_char, fill_color, fill_color});
            else
                cvs.set_cell(x, y, cell{empty_char, empty_color, empty_color});
        }
    }

    if (show_text) {
        int percent = static_cast<int>(progress * 100);
        std::string pct_text = std::to_string(percent) + "%";
        draw_aligned_text(cvs, area, pct_text,
                         horizontal_align::center, vertical_align::center,
                         text_color, terminal_color::transparent());
    }
}

/**
 * @brief 绘制进度条（带自定义文本的版本）
 */
inline void draw_progress_bar_with_text(canvas& cvs, const rect& area, float progress,
                                        std::string_view text = "",
                                        const terminal_color& fill_color = colors::opencode::accent,
                                        const terminal_color& empty_color = colors::opencode::dim,
                                        const terminal_color& text_color = colors::opencode::fg) {
    if (area.is_empty()) return;

    progress = std::clamp(progress, 0.0f, 1.0f);
    int fill_width = static_cast<int>(progress * area.width);

    for (int y = area.y; y < area.y + area.height; ++y) {
        for (int x = area.x; x < area.x + area.width; ++x) {
            int rel_x = x - area.x;
            if (rel_x < fill_width)
                cvs.set_cell(x, y, cell{U' ', fill_color, fill_color});
            else
                cvs.set_cell(x, y, cell{U' ', empty_color, empty_color});
        }
    }

    if (!text.empty()) {
        draw_aligned_text(cvs, area, text,
                         horizontal_align::center, vertical_align::center,
                         text_color, terminal_color::transparent());
    }
}

/**
 * @brief 绘制表格
 */
inline void draw_table(canvas& cvs, const point& pos,
                       const std::vector<int>& column_widths, int row_count,
                       const terminal_color& border_fg = terminal_color::default_color(),
                       const terminal_color& border_bg = terminal_color::default_color(),
                       border_style style = border_style::single) {
    if (column_widths.empty() || row_count <= 0) return;

    int total_width = 1;
    for (int w : column_widths)
        total_width += w + 1;

    int total_height = row_count + 1;
    int top = pos.y;

    cvs.draw_border(pos.x, top, total_width, total_height, style, border_fg, border_bg);

    int col_x = pos.x + 1;
    for (size_t i = 0; i < column_widths.size() - 1; ++i) {
        col_x += column_widths[i] + 1;
        cvs.draw_vertical_line(col_x - 1, top, total_height, U'│', border_fg, border_bg);
    }

    int row_y = top + 2;
    for (int i = 0; i < row_count - 1; ++i) {
        int lx = pos.x;
        for (size_t j = 0; j < column_widths.size(); ++j) {
            cvs.set_char(lx, row_y + i, U'├');
            cvs.draw_horizontal_line(lx + 1, row_y + i, column_widths[j], U'─', border_fg, border_bg);
            lx += column_widths[j] + 1;
        }
        cvs.set_char(lx - 1, row_y + i, U'┤');
    }
}

/**
 * @brief 绘制阴影效果
 */
inline void draw_shadow(canvas& cvs, const rect& area, int shadow_size = 1,
                        const terminal_color& shadow_color = terminal_color::from_standard(color::black)) {
    if (area.is_empty() || shadow_size <= 0) return;

    for (int y = area.y + area.height; y < area.y + area.height + shadow_size; ++y)
        for (int x = area.x + shadow_size; x < area.x + area.width + shadow_size; ++x) {
            cell c = cvs.get_cell(x, y);
            if (c.character == U' ') { c.background = shadow_color; cvs.set_cell(x, y, c); }
        }

    for (int y = area.y + shadow_size; y < area.y + area.height + shadow_size; ++y)
        for (int x = area.x + area.width; x < area.x + area.width + shadow_size; ++x) {
            cell c = cvs.get_cell(x, y);
            if (c.character == U' ') { c.background = shadow_color; cvs.set_cell(x, y, c); }
        }
}

/**
 * @brief 绘制带标题的边框
 */
inline void draw_titled_border(canvas& cvs, const rect& area, std::string_view title,
                               border_style style = border_style::single,
                               const terminal_color& border_fg = colors::opencode::border,
                               const terminal_color& border_bg = colors::opencode::bg,
                               const terminal_color& title_fg = colors::opencode::accent,
                               const terminal_color& title_bg = colors::opencode::bg) {
    if (area.is_empty()) return;

    cvs.draw_border(area, style, border_fg, border_bg);

    if (!title.empty()) {
        int max_title_width = area.width - 4;
        std::string translated_title = tr(std::string(title));
        std::string display_title = text_utils::truncate_utf8(translated_title, max_title_width);
        cvs.draw_text(area.x + 2, area.y, display_title, title_fg, title_bg);
    }
}

/**
 * @brief 绘制按钮样式
 */
inline void draw_button(canvas& cvs, const rect& area, std::string_view text,
                        const terminal_color& fg = colors::opencode::fg,
                        const terminal_color& bg = colors::opencode::accent,
                        bool pressed = false,
                        const ui::widget::TextPolicy& policy = ui::widget::TextPolicy{}) {
    if (area.is_empty()) return;

    for (int y = area.y; y < area.y + area.height; ++y)
        for (int x = area.x; x < area.x + area.width; ++x)
            cvs.set_cell(x, y, cell{U' ', fg, bg});

    std::string translated_text = tr(std::string(text));
    draw_aligned_text(cvs, area, translated_text,
                     horizontal_align::center, vertical_align::center,
                     fg, bg, cell_flags::none, policy);

    if (!pressed) {
        for (int x = area.x; x < area.x + area.width; ++x)
            if (cvs.is_valid(x, area.y - 1))
                cvs.set_cell(x, area.y - 1, cell{U'▀', terminal_color::from_standard(color::bright_black)});

        for (int y = area.y; y < area.y + area.height; ++y)
            if (cvs.is_valid(area.x + area.width, y))
                cvs.set_cell(area.x + area.width, y, cell{U'█', terminal_color::from_standard(color::bright_black)});
    }
}

/**
 * @brief 绘制分隔线
 */
inline void draw_separator(canvas& cvs, int x, int y, int length, direction dir = direction::horizontal,
                           char32_t ch = U'─',
                           const terminal_color& fg = terminal_color::default_color(),
                           const terminal_color& bg = terminal_color::default_color()) {
    if (length <= 0) return;
    if (dir == direction::horizontal)
        cvs.draw_horizontal_line(x, y, length, ch, fg, bg);
    else
        cvs.draw_vertical_line(x, y, length, ch, fg, bg);
}

/**
 * @brief 绘制复选框
 */
inline void draw_checkbox(canvas& cvs, int x, int y, bool checked, bool focused = false,
                          const terminal_color& fg = terminal_color::default_color(),
                          const terminal_color& bg = terminal_color::default_color()) {
    char32_t ch = checked ? U'\u2611' : U'\u2610';
    cell_flags flags = focused ? cell_flags::underline : cell_flags::none;
    cvs.set_cell(x, y, cell{ch, fg, bg, flags});
}

/**
 * @brief 绘制单选按钮
 */
inline void draw_radio(canvas& cvs, int x, int y, bool selected, bool focused = false,
                       const terminal_color& fg = terminal_color::default_color(),
                       const terminal_color& bg = terminal_color::default_color()) {
    char32_t ch = selected ? U'\u25C9' : U'\u25CB';
    cell_flags flags = focused ? cell_flags::underline : cell_flags::none;
    cvs.set_cell(x, y, cell{ch, fg, bg, flags});
}

} // namespace primitives

} // namespace terminal
} // namespace ui
