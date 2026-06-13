#pragma once

/**
 * @file canvas.h
 * @brief 画布核心实现
 * 
 * 提供双缓冲机制的终端画布，支持字符、颜色和样式的绘制
 * 所有绘制操作通过 std::cout 输出到终端
 */

#include "types.h"
#include "color.h"
#include "../../message/print.hpp"
#include <iostream>
#include <vector>
#include <string>
#include <string_view>
#include <optional>
#include <algorithm>
#include <functional>

namespace ui {
namespace terminal {

/**
 * @brief 画布单元格结构
 */
struct cell {
    char32_t character = U' ';
    terminal_color foreground = terminal_color::default_color();
    terminal_color background = terminal_color::default_color();
    cell_flags flags = cell_flags::none;

    constexpr cell() = default;
    
    constexpr cell(char32_t ch, 
                   const terminal_color& fg = terminal_color::default_color(),
                   const terminal_color& bg = terminal_color::default_color(),
                   cell_flags f = cell_flags::none)
        : character(ch), foreground(fg), background(bg), flags(f) {}

    constexpr bool is_default() const {
        return character == U' ' && 
               foreground.mode() == color_mode::default_mode &&
               background.mode() == color_mode::default_mode &&
               flags == cell_flags::none;
    }

    constexpr bool operator==(const cell& other) const {
        return character == other.character &&
               foreground == other.foreground &&
               background == other.background &&
               flags == other.flags;
    }
};

/**
 * @brief 画布类
 * 
 * 核心画布实现，提供双缓冲机制和各种绘制操作
 */
class canvas {
public:
    canvas() = default;

    explicit canvas(int width, int height) 
        : width_(width), height_(height) {
        initialize_buffers();
        log_init();
    }

    explicit canvas(const size& sz) 
        : canvas(sz.width, sz.height) {}

    canvas(const canvas&) = delete;
    canvas& operator=(const canvas&) = delete;

    canvas(canvas&& other) noexcept
        : width_(other.width_)
        , height_(other.height_)
        , front_buffer_(std::move(other.front_buffer_))
        , back_buffer_(std::move(other.back_buffer_))
        , origin_(other.origin_)
        , cursor_pos_(other.cursor_pos_) {}

    canvas& operator=(canvas&& other) noexcept {
        if (this != &other) {
            width_ = other.width_;
            height_ = other.height_;
            front_buffer_ = std::move(other.front_buffer_);
            back_buffer_ = std::move(other.back_buffer_);
            origin_ = other.origin_;
            cursor_pos_ = other.cursor_pos_;
        }
        return *this;
    }

    void resize(int width, int height) {
        width_ = width;
        height_ = height;
        initialize_buffers();
        log(MES::_inf, "画布尺寸调整为 " + std::to_string(width) + "x" + std::to_string(height));
    }

    void resize(const size& sz) {
        resize(sz.width, sz.height);
    }

    [[nodiscard]] constexpr int width() const { return width_; }
    [[nodiscard]] constexpr int height() const { return height_; }
    [[nodiscard]] constexpr size dimensions() const { return size{width_, height_}; }
    [[nodiscard]] constexpr rect bounds() const { return rect{0, 0, width_, height_}; }
    [[nodiscard]] constexpr point origin() const { return origin_; }
    [[nodiscard]] constexpr point cursor_position() const { return cursor_pos_; }

    void set_origin(const point& pos) { origin_ = pos; }
    void set_cursor_position(const point& pos) { cursor_pos_ = pos; }

    void clear() {
        std::fill(back_buffer_.begin(), back_buffer_.end(), cell{});
    }

    void clear(const terminal_color& bg) {
        cell clear_cell{U' ', terminal_color::default_color(), bg};
        std::fill(back_buffer_.begin(), back_buffer_.end(), clear_cell);
    }

    void fill(const cell& c) {
        std::fill(back_buffer_.begin(), back_buffer_.end(), c);
    }

    [[nodiscard]] bool is_valid(int x, int y) const {
        return x >= 0 && x < width_ && y >= 0 && y < height_;
    }

    [[nodiscard]] bool is_valid(const point& p) const {
        return is_valid(p.x, p.y);
    }

    void set_cell(int x, int y, const cell& c) {
        if (is_valid(x, y)) {
            back_buffer_[y * width_ + x] = c;
        }
    }

    void set_cell(const point& p, const cell& c) {
        set_cell(p.x, p.y, c);
    }

    void set_char(int x, int y, char32_t ch) {
        if (is_valid(x, y)) {
            back_buffer_[y * width_ + x].character = ch;
        }
    }

    void set_char(const point& p, char32_t ch) {
        set_char(p.x, p.y, ch);
    }

    void set_foreground(int x, int y, const terminal_color& color) {
        if (is_valid(x, y)) {
            back_buffer_[y * width_ + x].foreground = color;
        }
    }

    void set_background(int x, int y, const terminal_color& color) {
        if (is_valid(x, y)) {
            back_buffer_[y * width_ + x].background = color;
        }
    }

    void set_flags(int x, int y, cell_flags flags) {
        if (is_valid(x, y)) {
            back_buffer_[y * width_ + x].flags = flags;
        }
    }

    void add_flags(int x, int y, cell_flags flags) {
        if (is_valid(x, y)) {
            back_buffer_[y * width_ + x].flags = 
                back_buffer_[y * width_ + x].flags | flags;
        }
    }

    [[nodiscard]] cell get_cell(int x, int y) const {
        if (is_valid(x, y)) {
            return back_buffer_[y * width_ + x];
        }
        return cell{};
    }

    [[nodiscard]] cell get_cell(const point& p) const {
        return get_cell(p.x, p.y);
    }

    void draw_text(int x, int y, std::string_view text, 
                   const terminal_color& fg = terminal_color::default_color(),
                   const terminal_color& bg = terminal_color::default_color(),
                   cell_flags flags = cell_flags::none) {
        int cur_x = x;
        size_t i = 0;
        
        while (i < text.length()) {
            char32_t codepoint = 0;
            size_t char_len = 1;
            unsigned char c = static_cast<unsigned char>(text[i]);
            
            if (c < 0x80) {
                codepoint = c;
                char_len = 1;
            } else if ((c & 0xE0) == 0xC0) {
                if (i + 1 < text.length()) {
                    codepoint = (static_cast<char32_t>(c & 0x1F) << 6) |
                               (static_cast<char32_t>(text[i + 1]) & 0x3F);
                    char_len = 2;
                }
            } else if ((c & 0xF0) == 0xE0) {
                if (i + 2 < text.length()) {
                    codepoint = (static_cast<char32_t>(c & 0x0F) << 12) |
                               (static_cast<char32_t>(text[i + 1] & 0x3F) << 6) |
                               (static_cast<char32_t>(text[i + 2] & 0x3F));
                    char_len = 3;
                }
            } else if ((c & 0xF8) == 0xF0) {
                if (i + 3 < text.length()) {
                    codepoint = (static_cast<char32_t>(c & 0x07) << 18) |
                               (static_cast<char32_t>(text[i + 1] & 0x3F) << 12) |
                               (static_cast<char32_t>(text[i + 2] & 0x3F) << 6) |
                               (static_cast<char32_t>(text[i + 3] & 0x3F));
                    char_len = 4;
                }
            }
            
            int char_w = text_width::char_width(codepoint);
            
            if (is_valid(cur_x, y)) {
                set_cell(cur_x, y, cell{codepoint, fg, bg, flags});
                
                if (char_w == 2 && is_valid(cur_x + 1, y)) {
                    set_cell(cur_x + 1, y, cell{U'\0', fg, bg, flags});
                }
            }
            
            cur_x += char_w;
            i += char_len;
        }
    }

    void draw_text(const point& p, std::string_view text,
                   const terminal_color& fg = terminal_color::default_color(),
                   const terminal_color& bg = terminal_color::default_color(),
                   cell_flags flags = cell_flags::none) {
        draw_text(p.x, p.y, text, fg, bg, flags);
    }

    void draw_text(int x, int y, std::u32string_view text,
                   const terminal_color& fg = terminal_color::default_color(),
                   const terminal_color& bg = terminal_color::default_color(),
                   cell_flags flags = cell_flags::none) {
        int cur_x = x;
        for (char32_t c : text) {
            int char_w = text_width::char_width(c);
            
            if (is_valid(cur_x, y)) {
                set_cell(cur_x, y, cell{c, fg, bg, flags});
                
                if (char_w == 2 && is_valid(cur_x + 1, y)) {
                    set_cell(cur_x + 1, y, cell{U'\0', fg, bg, flags});
                }
            }
            
            cur_x += char_w;
        }
    }

    void draw_text_bounded(int x, int y, int max_width, std::string_view text,
                          const terminal_color& fg = terminal_color::default_color(),
                          const terminal_color& bg = terminal_color::default_color(),
                          cell_flags flags = cell_flags::none) {
        std::string truncated = text_width::truncate_by_width(text, max_width);
        draw_text(x, y, truncated, fg, bg, flags);
    }

    void draw_text_bounded(int x, int y, int max_width, std::u32string_view text,
                          const terminal_color& fg = terminal_color::default_color(),
                          const terminal_color& bg = terminal_color::default_color(),
                          cell_flags flags = cell_flags::none) {
        std::u32string truncated = text_width::truncate_by_width(text, max_width);
        draw_text(x, y, truncated, fg, bg, flags);
    }

    void draw_text_in_rect(const rect& area, std::string_view text,
                          const terminal_color& fg = terminal_color::default_color(),
                          const terminal_color& bg = terminal_color::default_color(),
                          cell_flags flags = cell_flags::none) {
        if (area.is_empty()) return;
        draw_text_bounded(area.x, area.y, area.width, text, fg, bg, flags);
    }

    void draw_text_in_rect(const rect& area, std::u32string_view text,
                          const terminal_color& fg = terminal_color::default_color(),
                          const terminal_color& bg = terminal_color::default_color(),
                          cell_flags flags = cell_flags::none) {
        if (area.is_empty()) return;
        draw_text_bounded(area.x, area.y, area.width, text, fg, bg, flags);
    }

    void draw_rect_bounded(const rect& bounds, int x, int y, int w, int h, char32_t ch = U'█',
                          const terminal_color& fg = terminal_color::default_color(),
                          const terminal_color& bg = terminal_color::default_color(),
                          fill_mode mode = fill_mode::outline) {
        if (bounds.is_empty() || w <= 0 || h <= 0) return;
        
        rect draw_rect{x, y, w, h};
        rect clipped = bounds.intersected(draw_rect);
        
        if (clipped.is_empty()) return;
        
        if (mode == fill_mode::filled) {
            for (int row = clipped.y; row < clipped.y + clipped.height; ++row) {
                for (int col = clipped.x; col < clipped.x + clipped.width; ++col) {
                    set_cell(col, row, cell{ch, fg, bg});
                }
            }
        } else {
            if (clipped.y == y) {
                for (int col = clipped.x; col < clipped.x + clipped.width; ++col) {
                    set_cell(col, clipped.y, cell{ch, fg, bg});
                }
            }
            if (clipped.y + clipped.height - 1 == y + h - 1) {
                for (int col = clipped.x; col < clipped.x + clipped.width; ++col) {
                    set_cell(col, clipped.y + clipped.height - 1, cell{ch, fg, bg});
                }
            }
            if (clipped.x == x) {
                for (int row = clipped.y; row < clipped.y + clipped.height; ++row) {
                    set_cell(clipped.x, row, cell{ch, fg, bg});
                }
            }
            if (clipped.x + clipped.width - 1 == x + w - 1) {
                for (int row = clipped.y; row < clipped.y + clipped.height; ++row) {
                    set_cell(clipped.x + clipped.width - 1, row, cell{ch, fg, bg});
                }
            }
        }
    }

    void draw_line_bounded(const rect& bounds, int x1, int y1, int x2, int y2, char32_t ch = U'─',
                          const terminal_color& fg = terminal_color::default_color(),
                          const terminal_color& bg = terminal_color::default_color()) {
        if (bounds.is_empty()) return;
        
        int dx = std::abs(x2 - x1);
        int dy = std::abs(y2 - y1);
        int sx = (x1 < x2) ? 1 : -1;
        int sy = (y1 < y2) ? 1 : -1;
        int err = dx - dy;

        int x = x1, y = y1;

        while (true) {
            if (bounds.contains(x, y)) {
                set_cell(x, y, cell{ch, fg, bg});
            }

            if (x == x2 && y == y2) break;

            int e2 = 2 * err;
            if (e2 > -dy) {
                err -= dy;
                x += sx;
            }
            if (e2 < dx) {
                err += dx;
                y += sy;
            }
        }
    }

    void draw_point(int x, int y, char32_t ch = U'█',
                    const terminal_color& fg = terminal_color::default_color(),
                    const terminal_color& bg = terminal_color::default_color()) {
        set_cell(x, y, cell{ch, fg, bg});
    }

    void draw_point(const point& p, char32_t ch = U'█',
                    const terminal_color& fg = terminal_color::default_color(),
                    const terminal_color& bg = terminal_color::default_color()) {
        draw_point(p.x, p.y, ch, fg, bg);
    }

    void draw_line(int x1, int y1, int x2, int y2, char32_t ch = U'─',
                   const terminal_color& fg = terminal_color::default_color(),
                   const terminal_color& bg = terminal_color::default_color()) {
        int dx = std::abs(x2 - x1);
        int dy = std::abs(y2 - y1);
        int sx = (x1 < x2) ? 1 : -1;
        int sy = (y1 < y2) ? 1 : -1;
        int err = dx - dy;

        int x = x1, y = y1;

        while (true) {
            set_cell(x, y, cell{ch, fg, bg});

            if (x == x2 && y == y2) break;

            int e2 = 2 * err;
            if (e2 > -dy) {
                err -= dy;
                x += sx;
            }
            if (e2 < dx) {
                err += dx;
                y += sy;
            }
        }
    }

    void draw_line(const point& p1, const point& p2, char32_t ch = U'─',
                   const terminal_color& fg = terminal_color::default_color(),
                   const terminal_color& bg = terminal_color::default_color()) {
        draw_line(p1.x, p1.y, p2.x, p2.y, ch, fg, bg);
    }

    void draw_horizontal_line(int x, int y, int length, char32_t ch = U'─',
                              const terminal_color& fg = terminal_color::default_color(),
                              const terminal_color& bg = terminal_color::default_color()) {
        for (int i = 0; i < length; ++i) {
            set_cell(x + i, y, cell{ch, fg, bg});
        }
    }

    void draw_vertical_line(int x, int y, int length, char32_t ch = U'│',
                            const terminal_color& fg = terminal_color::default_color(),
                            const terminal_color& bg = terminal_color::default_color()) {
        for (int i = 0; i < length; ++i) {
            set_cell(x, y + i, cell{ch, fg, bg});
        }
    }

    void draw_rect(int x, int y, int w, int h, char32_t ch = U'█',
                   const terminal_color& fg = terminal_color::default_color(),
                   const terminal_color& bg = terminal_color::default_color(),
                   fill_mode mode = fill_mode::outline) {
        if (w <= 0 || h <= 0) return;

        if (mode == fill_mode::filled) {
            for (int row = y; row < y + h; ++row) {
                for (int col = x; col < x + w; ++col) {
                    set_cell(col, row, cell{ch, fg, bg});
                }
            }
        } else {
            draw_horizontal_line(x, y, w, ch, fg, bg);
            draw_horizontal_line(x, y + h - 1, w, ch, fg, bg);
            draw_vertical_line(x, y, h, ch, fg, bg);
            draw_vertical_line(x + w - 1, y, h, ch, fg, bg);
        }
    }

    void draw_rect(const rect& r, char32_t ch = U'█',
                   const terminal_color& fg = terminal_color::default_color(),
                   const terminal_color& bg = terminal_color::default_color(),
                   fill_mode mode = fill_mode::outline) {
        draw_rect(r.x, r.y, r.width, r.height, ch, fg, bg, mode);
    }

    void draw_border(int x, int y, int w, int h, border_style style = border_style::single,
                     const terminal_color& fg = terminal_color::default_color(),
                     const terminal_color& bg = terminal_color::default_color()) {
        if (w <= 0 || h <= 0) return;

        char32_t h_line, v_line, tl, tr, bl, br;

        switch (style) {
            case border_style::single:
                h_line = U'─'; v_line = U'│';
                tl = U'┌'; tr = U'┐'; bl = U'└'; br = U'┘';
                break;
            case border_style::double_line:
                h_line = U'═'; v_line = U'║';
                tl = U'╔'; tr = U'╗'; bl = U'╚'; br = U'╝';
                break;
            case border_style::rounded:
                h_line = U'─'; v_line = U'│';
                tl = U'╭'; tr = U'╮'; bl = U'╰'; br = U'╯';
                break;
            case border_style::thick:
                h_line = U'━'; v_line = U'┃';
                tl = U'┏'; tr = U'┓'; bl = U'┗'; br = U'┛';
                break;
            case border_style::ascii:
                h_line = U'-'; v_line = U'|';
                tl = U'+'; tr = U'+'; bl = U'+'; br = U'+';
                break;
            default:
                return;
        }

        set_cell(x, y, cell{tl, fg, bg});
        set_cell(x + w - 1, y, cell{tr, fg, bg});
        set_cell(x, y + h - 1, cell{bl, fg, bg});
        set_cell(x + w - 1, y + h - 1, cell{br, fg, bg});

        for (int i = 1; i < w - 1; ++i) {
            set_cell(x + i, y, cell{h_line, fg, bg});
            set_cell(x + i, y + h - 1, cell{h_line, fg, bg});
        }

        for (int i = 1; i < h - 1; ++i) {
            set_cell(x, y + i, cell{v_line, fg, bg});
            set_cell(x + w - 1, y + i, cell{v_line, fg, bg});
        }
    }

    void draw_border(const rect& r, border_style style = border_style::single,
                     const terminal_color& fg = terminal_color::default_color(),
                     const terminal_color& bg = terminal_color::default_color()) {
        draw_border(r.x, r.y, r.width, r.height, style, fg, bg);
    }

    void render() {
        render_to_cout();
        swap_buffers();
    }

    void render_at(int screen_x, int screen_y) {
        origin_ = point{screen_x, screen_y};
        render_to_cout();
        swap_buffers();
    }

    void render_at(const point& screen_pos) {
        render_at(screen_pos.x, screen_pos.y);
    }

    void render_region(const rect& region) {
        int start_y = (std::max)(0, region.y);
        int end_y = (std::min)(height_, region.y + region.height);
        int start_x = (std::max)(0, region.x);
        int end_x = (std::min)(width_, region.x + region.width);

        for (int y = start_y; y < end_y; ++y) {
            std::cout << ansi::cursor_position(origin_.y + y + 1, origin_.x + 1);
            
            std::string line_output;
            std::optional<terminal_color> current_fg;
            std::optional<terminal_color> current_bg;
            cell_flags current_flags = cell_flags::none;

            for (int x = start_x; x < end_x; ++x) {
                const cell& c = front_buffer_[y * width_ + x];

                if (c.foreground != current_fg) {
                    line_output += c.foreground.to_foreground_ansi();
                    current_fg = c.foreground;
                }
                if (c.background != current_bg) {
                    line_output += c.background.to_background_ansi();
                    current_bg = c.background;
                }
                if (c.flags != current_flags) {
                    line_output += style_escape::from_flags(c.flags);
                    current_flags = c.flags;
                }

                if (c.character < 128) {
                    line_output += static_cast<char>(c.character);
                } else {
                    line_output += encode_utf8(c.character);
                }
            }

            line_output += ansi::reset;
            std::cout << line_output;
        }
    }

    void copy_from(const canvas& source, const point& dest_pos = point{0, 0}) {
        for (int y = 0; y < source.height_; ++y) {
            for (int x = 0; x < source.width_; ++x) {
                int dest_x = dest_pos.x + x;
                int dest_y = dest_pos.y + y;
                if (is_valid(dest_x, dest_y)) {
                    set_cell(dest_x, dest_y, source.get_cell(x, y));
                }
            }
        }
    }

    void copy_region_from(const canvas& source, const rect& src_rect, const point& dest_pos) {
        for (int y = 0; y < src_rect.height; ++y) {
            for (int x = 0; x < src_rect.width; ++x) {
                int src_x = src_rect.x + x;
                int src_y = src_rect.y + y;
                int dest_x = dest_pos.x + x;
                int dest_y = dest_pos.y + y;
                if (source.is_valid(src_x, src_y) && is_valid(dest_x, dest_y)) {
                    set_cell(dest_x, dest_y, source.get_cell(src_x, src_y));
                }
            }
        }
    }

private:
    int width_ = 0;
    int height_ = 0;
    std::vector<cell> front_buffer_;
    std::vector<cell> back_buffer_;
    point origin_{0, 0};
    point cursor_pos_{0, 0};

    void initialize_buffers() {
        size_t size = static_cast<size_t>(width_) * height_;
        front_buffer_.resize(size);
        back_buffer_.resize(size);
        std::fill(front_buffer_.begin(), front_buffer_.end(), cell{});
        std::fill(back_buffer_.begin(), back_buffer_.end(), cell{});
    }

    void swap_buffers() {
        std::swap(front_buffer_, back_buffer_);
    }

    void render_to_cout() {
        std::cout << ansi::cursor_hide;

        for (int y = 0; y < height_; ++y) {
            std::cout << ansi::cursor_position(origin_.y + y + 1, origin_.x + 1);
            
            std::string line_output;
            std::optional<terminal_color> current_fg;
            std::optional<terminal_color> current_bg;
            cell_flags current_flags = cell_flags::none;

            for (int x = 0; x < width_; ++x) {
                const cell& c = back_buffer_[y * width_ + x];

                if (c.foreground != current_fg) {
                    line_output += c.foreground.to_foreground_ansi();
                    current_fg = c.foreground;
                }
                if (c.background != current_bg) {
                    line_output += c.background.to_background_ansi();
                    current_bg = c.background;
                }
                if (c.flags != current_flags) {
                    line_output += style_escape::from_flags(c.flags);
                    current_flags = c.flags;
                }

                if (c.character < 128) {
                    line_output += static_cast<char>(c.character);
                } else {
                    line_output += encode_utf8(c.character);
                }
            }

            line_output += ansi::reset;
            std::cout << line_output;
        }

        std::cout << ansi::cursor_show;
    }

    static std::string encode_utf8(char32_t codepoint) {
        std::string result;
        if (codepoint <= 0x7F) {
            result += static_cast<char>(codepoint);
        } else if (codepoint <= 0x7FF) {
            result += static_cast<char>(0xC0 | ((codepoint >> 6) & 0x1F));
            result += static_cast<char>(0x80 | (codepoint & 0x3F));
        } else if (codepoint <= 0xFFFF) {
            result += static_cast<char>(0xE0 | ((codepoint >> 12) & 0x0F));
            result += static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F));
            result += static_cast<char>(0x80 | (codepoint & 0x3F));
        } else if (codepoint <= 0x10FFFF) {
            result += static_cast<char>(0xF0 | ((codepoint >> 18) & 0x07));
            result += static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F));
            result += static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F));
            result += static_cast<char>(0x80 | (codepoint & 0x3F));
        }
        return result;
    }

    void log_init() {
        //log(MES::_inf, "画布初始化完成，尺寸: " + std::to_string(width_) + "x" + std::to_string(height_));
    }

    void log(MES::print_type type, const std::string& message) {
        print(type, "[Canvas] " + message);
    }
};

}
}
