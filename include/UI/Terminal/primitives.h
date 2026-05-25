#pragma once

/**
 * @file primitives.h
 * @brief 基本图形绘制原语
 *
 * 提供高级绘图功能，包括文本对齐、圆形、进度条等
 */

#include "canvas.h"
#include "types.h"
#include "color.h"
#include "i18n.h"
#include <string>
#include <string_view>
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
                              cell_flags flags = cell_flags::none) {
    if (area.is_empty()) return;

    std::string translated = tr(std::string(text));
    int text_width = text_width::calculate_width(translated);
    int x = area.x;
    int y = area.y;

    switch (h_align) {
        case horizontal_align::center:
            x = area.x + (area.width - text_width) / 2;
            break;
        case horizontal_align::right:
            x = area.x + area.width - text_width;
            break;
        default:
            x = area.x;
            break;
    }

    switch (v_align) {
        case vertical_align::center:
            y = area.y + area.height / 2;
            break;
        case vertical_align::bottom:
            y = area.y + area.height - 1;
            break;
        default:
            y = area.y;
            break;
    }

    std::string truncated = text_width::truncate_by_width(translated, area.width);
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
        char32_t codepoint = 0;
        size_t char_len = 1;
        unsigned char c = static_cast<unsigned char>(translated[i]);
        
        if (c < 0x80) {
            codepoint = c;
            char_len = 1;
        } else if ((c & 0xE0) == 0xC0) {
            if (i + 1 < translated.length()) {
                codepoint = (static_cast<char32_t>(c & 0x1F) << 6) |
                           (static_cast<char32_t>(translated[i + 1]) & 0x3F);
                char_len = 2;
            }
        } else if ((c & 0xF0) == 0xE0) {
            if (i + 2 < translated.length()) {
                codepoint = (static_cast<char32_t>(c & 0x0F) << 12) |
                           ((static_cast<char32_t>(translated[i + 1]) & 0x3F) << 6) |
                           (static_cast<char32_t>(translated[i + 2]) & 0x3F);
                char_len = 3;
            }
        } else if ((c & 0xF8) == 0xF0) {
            if (i + 3 < translated.length()) {
                codepoint = (static_cast<char32_t>(c & 0x07) << 18) |
                           ((static_cast<char32_t>(translated[i + 1]) & 0x3F) << 12) |
                           ((static_cast<char32_t>(translated[i + 2]) & 0x3F) << 6) |
                           (static_cast<char32_t>(translated[i + 3]) & 0x3F);
                char_len = 4;
            }
        }
        
        int char_w = text_width::char_width(codepoint);
        
        if (codepoint == U'\n') {
            std::string_view line = translated.substr(line_start, i - line_start);
            cvs.draw_text(x, y, line, fg, bg, flags);
            ++y;
            line_start = i + char_len;
            line_width = 0;
        } else if (line_width + char_w > area.width) {
            if (line_width > 0) {
                std::string_view line = translated.substr(line_start, i - line_start);
                cvs.draw_text(x, y, line, fg, bg, flags);
                ++y;
            }
            line_start = i;
            line_width = char_w;

            if (y < area.y + area.height && line_width >= area.width) {
                std::string_view line = translated.substr(line_start, char_len);
                cvs.draw_text(x, y, line, fg, bg, flags);
                ++y;
                line_start = i + char_len;
                line_width = 0;
            }
        } else {
            line_width += char_w;
        }

        i += char_len;
    }

    if (line_start < translated.length() && y < area.y + area.height) {
        std::string_view line = translated.substr(line_start);
        std::string truncated = text_width::truncate_by_width(std::string(line), area.width);
        cvs.draw_text(x, y, truncated, fg, bg, flags);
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
                if (dist_sq <= r_sq) {
                    cvs.set_cell(cx + x, cy + y, cell{ch, fg, bg});
                }
            } else {
                int outer_r_sq = r_sq;
                int inner_r_sq = (radius - 1) * (radius - 1);
                if (dist_sq <= outer_r_sq && dist_sq > inner_r_sq) {
                    cvs.set_cell(cx + x, cy + y, cell{ch, fg, bg});
                }
            }
        }
    }
}

/**
 * @brief 绘制进度条
 */
inline void draw_progress_bar(canvas& cvs, const rect& area, float progress,
                              const terminal_color& fill_fg = terminal_color::default_color(),
                              const terminal_color& fill_bg = terminal_color::default_color(),
                              const terminal_color& empty_fg = terminal_color::default_color(),
                              const terminal_color& empty_bg = terminal_color::default_color(),
                              char32_t fill_char = U'█',
                              char32_t empty_char = U'░') {
    if (area.is_empty()) return;

    progress = std::clamp(progress, 0.0f, 1.0f);
    int fill_width = static_cast<int>(progress * area.width);

    for (int y = area.y; y < area.y + area.height; ++y) {
        for (int x = area.x; x < area.x + area.width; ++x) {
            if (x < area.x + fill_width) {
                cvs.set_cell(x, y, cell{fill_char, fill_fg, fill_bg});
            } else {
                cvs.set_cell(x, y, cell{empty_char, empty_fg, empty_bg});
            }
        }
    }
}

/**
 * @brief 绘制带文本的进度条
 */
inline void draw_progress_bar_with_text(canvas& cvs, const rect& area, float progress,
                                        std::string_view text = "",
                                        const terminal_color& fill_fg = terminal_color::default_color(),
                                        const terminal_color& fill_bg = terminal_color::default_color(),
                                        const terminal_color& empty_fg = terminal_color::default_color(),
                                        const terminal_color& empty_bg = terminal_color::default_color()) {
    if (area.is_empty()) return;

    progress = std::clamp(progress, 0.0f, 1.0f);
    int fill_width = static_cast<int>(progress * area.width);

    for (int y = area.y; y < area.y + area.height; ++y) {
        for (int x = area.x; x < area.x + area.width; ++x) {
            int rel_x = x - area.x;
            if (rel_x < fill_width) {
                cvs.set_cell(x, y, cell{U' ', fill_fg, fill_bg});
            } else {
                cvs.set_cell(x, y, cell{U' ', empty_fg, empty_bg});
            }
        }
    }

    if (!text.empty()) {
        draw_aligned_text(cvs, area, text, 
                         horizontal_align::center, vertical_align::center,
                         fill_fg, terminal_color::transparent());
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

    int total_width = 0;
    for (int w : column_widths) {
        total_width += w + 1;
    }
    total_width += 1;

    int total_height = row_count + 1;

    cvs.draw_border(pos.x, pos.y, total_width, total_height, style, border_fg, border_bg);

    int col_x = pos.x + 1;
    for (size_t i = 0; i < column_widths.size() - 1; ++i) {
        col_x += column_widths[i] + 1;
        cvs.draw_vertical_line(col_x - 1, pos.y, total_height, U'│', border_fg, border_bg);
    }

    int row_y = pos.y + 2;
    for (int i = 0; i < row_count - 1; ++i) {
        int line_x = pos.x;
        for (size_t j = 0; j < column_widths.size(); ++j) {
            cvs.set_char(line_x, row_y + i, U'├');
            cvs.draw_horizontal_line(line_x + 1, row_y + i, column_widths[j], U'─', border_fg, border_bg);
            line_x += column_widths[j] + 1;
        }
        cvs.set_char(line_x - 1, row_y + i, U'┤');
    }
}

/**
 * @brief 绘制阴影效果
 */
inline void draw_shadow(canvas& cvs, const rect& area, int shadow_size = 1,
                        const terminal_color& shadow_color = terminal_color::from_standard(color::black)) {
    if (area.is_empty() || shadow_size <= 0) return;

    for (int y = area.y + area.height; y < area.y + area.height + shadow_size; ++y) {
        for (int x = area.x + shadow_size; x < area.x + area.width + shadow_size; ++x) {
            cell c = cvs.get_cell(x, y);
            if (c.character == U' ') {
                c.background = shadow_color;
                cvs.set_cell(x, y, c);
            }
        }
    }

    for (int y = area.y + shadow_size; y < area.y + area.height + shadow_size; ++y) {
        for (int x = area.x + area.width; x < area.x + area.width + shadow_size; ++x) {
            cell c = cvs.get_cell(x, y);
            if (c.character == U' ') {
                c.background = shadow_color;
                cvs.set_cell(x, y, c);
            }
        }
    }
}

/**
 * @brief 绘制带标题的边框
 */
inline void draw_titled_border(canvas& cvs, const rect& area, std::string_view title,
                               border_style style = border_style::single,
                               const terminal_color& border_fg = terminal_color::default_color(),
                               const terminal_color& border_bg = terminal_color::default_color(),
                               const terminal_color& title_fg = terminal_color::default_color(),
                               const terminal_color& title_bg = terminal_color::default_color()) {
    if (area.is_empty()) return;

    cvs.draw_border(area, style, border_fg, border_bg);

    if (!title.empty()) {
        int title_x = area.x + 2;
        int title_y = area.y;

        int max_title_width = area.width - 4;
        std::string translated_title = tr(std::string(title));
        std::string display_title = text_width::truncate_by_width(translated_title, max_title_width);
        cvs.draw_text(title_x, title_y, display_title, title_fg, title_bg);
    }
}

/**
 * @brief 绘制按钮样式
 */
inline void draw_button(canvas& cvs, const rect& area, std::string_view text,
                        const terminal_color& fg = terminal_color::default_color(),
                        const terminal_color& bg = terminal_color::default_color(),
                        bool pressed = false) {
    if (area.is_empty()) return;

    for (int y = area.y; y < area.y + area.height; ++y) {
        for (int x = area.x; x < area.x + area.width; ++x) {
            cvs.set_cell(x, y, cell{U' ', fg, bg});
        }
    }

    std::string translated_text = tr(std::string(text));
    std::string truncated = text_width::truncate_by_width(translated_text, area.width);
    draw_aligned_text(cvs, area, truncated,
                     horizontal_align::center, vertical_align::center,
                     fg, bg);

    if (!pressed) {
        for (int x = area.x; x < area.x + area.width; ++x) {
            if (cvs.is_valid(x, area.y - 1)) {
                cvs.set_cell(x, area.y - 1, cell{U'▀', terminal_color::from_standard(color::bright_black)});
            }
        }
        for (int y = area.y; y < area.y + area.height; ++y) {
            if (cvs.is_valid(area.x + area.width, y)) {
                cvs.set_cell(area.x + area.width, y, cell{U'█', terminal_color::from_standard(color::bright_black)});
            }
        }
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

    if (dir == direction::horizontal) {
        cvs.draw_horizontal_line(x, y, length, ch, fg, bg);
    } else {
        cvs.draw_vertical_line(x, y, length, ch, fg, bg);
    }
}

/**
 * @brief 绘制复选框
 */
inline void draw_checkbox(canvas& cvs, int x, int y, bool checked, bool focused = false,
                          const terminal_color& fg = terminal_color::default_color(),
                          const terminal_color& bg = terminal_color::default_color()) {
    char32_t checkbox_char = checked ? U'☑' : U'☐';
    cell_flags flags = focused ? cell_flags::underline : cell_flags::none;
    cvs.set_cell(x, y, cell{checkbox_char, fg, bg, flags});
}

/**
 * @brief 绘制单选按钮
 */
inline void draw_radio(canvas& cvs, int x, int y, bool selected, bool focused = false,
                       const terminal_color& fg = terminal_color::default_color(),
                       const terminal_color& bg = terminal_color::default_color()) {
    char32_t radio_char = selected ? U'◉' : U'○';
    cell_flags flags = focused ? cell_flags::underline : cell_flags::none;
    cvs.set_cell(x, y, cell{radio_char, fg, bg, flags});
}

}

}
}
