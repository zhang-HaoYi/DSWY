#pragma once

/**
 * @file canvas.h
 * @brief 画布核心实现
 *
 * 提供单缓冲机制的终端画布，支持字符、颜色和样式的绘制
 * 所有绘制操作通过 std::cout 输出到终端
 * 使用差异渲染：仅输出自上次渲染后发生变化的区域
 */

#include "types.h"
#include "color.h"
#include "text_utils.h"
#include <iostream>
#include <vector>
#include <string>
#include <string_view>
#include <optional>
#include <algorithm>
#include <functional>

// 轻量日志宏，不依赖 print.hpp
#ifndef TERMINAL_LOG
#define TERMINAL_LOG(...) ((void)0)
#endif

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

    [[nodiscard]] constexpr bool is_default() const {
        return character == U' ' &&
               foreground.mode() == color_mode::default_mode &&
               background.mode() == color_mode::default_mode &&
               flags == cell_flags::none;
    }

    [[nodiscard]] constexpr bool operator==(const cell& other) const {
        return character == other.character &&
               foreground == other.foreground &&
               background == other.background &&
               flags == other.flags;
    }

    [[nodiscard]] constexpr bool operator!=(const cell& other) const {
        return !(*this == other);
    }
};

/**
 * @brief 检查两个单元格是否仅在字符上不同（颜色/样式相同）
 */
[[nodiscard]] inline bool same_style(const cell& a, const cell& b) {
    return a.foreground == b.foreground &&
           a.background == b.background &&
           a.flags == b.flags;
}

/**
 * @brief 画布类
 *
 * 单缓冲终端画布，支持差异渲染（仅输出变化区域）
 */
class canvas {
public:
    canvas() = default;

    explicit canvas(int width, int height,
                    const terminal_color& bg = terminal_color::default_color())
        : width_(width), height_(height), default_bg_(bg) {
        initialize_buffer();
        sync_ansi_reset();
    }

    explicit canvas(const size& sz,
                    const terminal_color& bg = terminal_color::default_color())
        : canvas(sz.width, sz.height, bg) {}

    canvas(const canvas&) = delete;
    canvas& operator=(const canvas&) = delete;

    canvas(canvas&& other) noexcept
        : width_(other.width_)
        , height_(other.height_)
        , buffer_(std::move(other.buffer_))
        , origin_(other.origin_)
        , dirty_(other.dirty_)
        , default_bg_(other.default_bg_)
        , reset_owned_(other.reset_owned_) {
        other.reset_owned_ = false;  // 拥有权转移
    }

    canvas& operator=(canvas&& other) noexcept {
        if (this != &other) {
            if (reset_owned_) ansi::reset = "\033[0m";  // 释放旧拥有的 reset
            width_ = other.width_;
            height_ = other.height_;
            buffer_ = std::move(other.buffer_);
            origin_ = other.origin_;
            dirty_ = other.dirty_;
            default_bg_ = other.default_bg_;
            reset_owned_ = other.reset_owned_;
            other.reset_owned_ = false;
        }
        return *this;
    }

    ~canvas() {
        if (reset_owned_)
            ansi::reset = "\033[0m";
    }

    void resize(int width, int height) {
        width_ = width;
        height_ = height;
        initialize_buffer();
        dirty_ = true;
    }

    void resize(const size& sz) { resize(sz.width, sz.height); }

    [[nodiscard]] constexpr int width() const { return width_; }
    [[nodiscard]] constexpr int height() const { return height_; }
    [[nodiscard]] constexpr size dimensions() const { return size{width_, height_}; }
    [[nodiscard]] constexpr rect bounds() const { return rect{0, 0, width_, height_}; }
    [[nodiscard]] constexpr point origin() const { return origin_; }

    void set_origin(const point& pos) {
        origin_ = pos;
        dirty_ = true;
    }

    /** @brief 获取/设置全局背景色 */
    [[nodiscard]] terminal_color default_background() const { return default_bg_; }

    void set_default_background(const terminal_color& bg) {
        default_bg_ = bg;
        sync_ansi_reset();
    }

    /** @brief 清空画布（使用默认背景色） */
    void clear() {
        cell clear_cell{U' ', terminal_color::default_color(), default_bg_};
        std::fill(buffer_.begin(), buffer_.end(), clear_cell);
        dirty_ = true;
    }

    /** @brief 清空画布（指定背景色，同时设为默认背景） */
    void clear(const terminal_color& bg) {
        default_bg_ = bg;
        cell clear_cell{U' ', terminal_color::default_color(), bg};
        std::fill(buffer_.begin(), buffer_.end(), clear_cell);
        dirty_ = true;
        sync_ansi_reset();
    }

    void fill(const cell& c) {
        std::fill(buffer_.begin(), buffer_.end(), c);
        dirty_ = true;
    }

    [[nodiscard]] bool is_valid(int x, int y) const {
        return x >= 0 && x < width_ && y >= 0 && y < height_;
    }

    [[nodiscard]] bool is_valid(const point& p) const {
        return is_valid(p.x, p.y);
    }

    void set_cell(int x, int y, const cell& c) {
        if (is_valid(x, y)) {
            buffer_[y * width_ + x] = c;
            mark_dirty(x, y);
        }
    }

    void set_cell(const point& p, const cell& c) { set_cell(p.x, p.y, c); }

    void set_char(int x, int y, char32_t ch) {
        if (is_valid(x, y)) {
            buffer_[y * width_ + x].character = ch;
            mark_dirty(x, y);
        }
    }

    void set_char(const point& p, char32_t ch) { set_char(p.x, p.y, ch); }

    void set_foreground(int x, int y, const terminal_color& color) {
        if (is_valid(x, y)) {
            buffer_[y * width_ + x].foreground = color;
            mark_dirty(x, y);
        }
    }

    void set_background(int x, int y, const terminal_color& color) {
        if (is_valid(x, y)) {
            buffer_[y * width_ + x].background = color;
            mark_dirty(x, y);
        }
    }

    void set_flags(int x, int y, cell_flags flags) {
        if (is_valid(x, y)) {
            buffer_[y * width_ + x].flags = flags;
            mark_dirty(x, y);
        }
    }

    void add_flags(int x, int y, cell_flags flags) {
        if (is_valid(x, y)) {
            buffer_[y * width_ + x].flags =
                buffer_[y * width_ + x].flags | flags;
            mark_dirty(x, y);
        }
    }

    [[nodiscard]] cell get_cell(int x, int y) const {
        if (is_valid(x, y))
            return buffer_[y * width_ + x];
        return cell{};
    }

    [[nodiscard]] cell get_cell(const point& p) const { return get_cell(p.x, p.y); }

    // ---- 文本绘制 ----

    void draw_text(int x, int y, std::string_view text,
                   const terminal_color& fg = terminal_color::default_color(),
                   const terminal_color& bg = terminal_color::default_color(),
                   cell_flags flags = cell_flags::none) {
        int cur_x = x;
        size_t i = 0;
        while (i < text.length()) {
            char32_t codepoint = text_utils::decode_utf8(text, i);
            int cw = text_utils::char_width(codepoint);
            if (is_valid(cur_x, y)) {
                set_cell(cur_x, y, cell{codepoint, fg, bg, flags});
                if (cw == 2 && is_valid(cur_x + 1, y))
                    set_cell(cur_x + 1, y, cell{U'\0', fg, bg, flags});
            }
            cur_x += cw;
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
            int cw = text_utils::char_width(c);
            if (is_valid(cur_x, y)) {
                set_cell(cur_x, y, cell{c, fg, bg, flags});
                if (cw == 2 && is_valid(cur_x + 1, y))
                    set_cell(cur_x + 1, y, cell{U'\0', fg, bg, flags});
            }
            cur_x += cw;
        }
    }

    void draw_text_bounded(int x, int y, int max_width, std::string_view text,
                           const terminal_color& fg = terminal_color::default_color(),
                           const terminal_color& bg = terminal_color::default_color(),
                           cell_flags flags = cell_flags::none) {
        draw_text(x, y, text_utils::truncate_utf8(text, max_width), fg, bg, flags);
    }

    void draw_text_bounded(int x, int y, int max_width, std::u32string_view text,
                           const terminal_color& fg = terminal_color::default_color(),
                           const terminal_color& bg = terminal_color::default_color(),
                           cell_flags flags = cell_flags::none) {
        draw_text(x, y, text_utils::truncate_utf32(text, max_width), fg, bg, flags);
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

    // ---- 图形绘制 ----

    void draw_point(int x, int y, char32_t ch = U'\u2588',
                    const terminal_color& fg = terminal_color::default_color(),
                    const terminal_color& bg = terminal_color::default_color()) {
        set_cell(x, y, cell{ch, fg, bg});
    }

    void draw_point(const point& p, char32_t ch = U'\u2588',
                    const terminal_color& fg = terminal_color::default_color(),
                    const terminal_color& bg = terminal_color::default_color()) {
        draw_point(p.x, p.y, ch, fg, bg);
    }

    void draw_line(int x1, int y1, int x2, int y2, char32_t ch = U'\u2500',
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
            if (e2 > -dy) { err -= dy; x += sx; }
            if (e2 < dx)  { err += dx; y += sy; }
        }
    }

    void draw_line(const point& p1, const point& p2, char32_t ch = U'\u2500',
                   const terminal_color& fg = terminal_color::default_color(),
                   const terminal_color& bg = terminal_color::default_color()) {
        draw_line(p1.x, p1.y, p2.x, p2.y, ch, fg, bg);
    }

    void draw_line_bounded(const rect& bounds, int x1, int y1, int x2, int y2,
                           char32_t ch = U'\u2500',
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
            if (bounds.contains(x, y))
                set_cell(x, y, cell{ch, fg, bg});
            if (x == x2 && y == y2) break;
            int e2 = 2 * err;
            if (e2 > -dy) { err -= dy; x += sx; }
            if (e2 < dx)  { err += dx; y += sy; }
        }
    }

    void draw_horizontal_line(int x, int y, int length, char32_t ch = U'\u2500',
                              const terminal_color& fg = terminal_color::default_color(),
                              const terminal_color& bg = terminal_color::default_color()) {
        for (int i = 0; i < length; ++i)
            set_cell(x + i, y, cell{ch, fg, bg});
    }

    void draw_vertical_line(int x, int y, int length, char32_t ch = U'\u2502',
                            const terminal_color& fg = terminal_color::default_color(),
                            const terminal_color& bg = terminal_color::default_color()) {
        for (int i = 0; i < length; ++i)
            set_cell(x, y + i, cell{ch, fg, bg});
    }

    void draw_rect(int x, int y, int w, int h, char32_t ch = U'\u2588',
                   const terminal_color& fg = terminal_color::default_color(),
                   const terminal_color& bg = terminal_color::default_color(),
                   fill_mode mode = fill_mode::outline) {
        if (w <= 0 || h <= 0) return;

        if (mode == fill_mode::filled) {
            for (int row = y; row < y + h; ++row)
                for (int col = x; col < x + w; ++col)
                    set_cell(col, row, cell{ch, fg, bg});
        } else {
            draw_horizontal_line(x, y, w, ch, fg, bg);
            draw_horizontal_line(x, y + h - 1, w, ch, fg, bg);
            draw_vertical_line(x, y, h, ch, fg, bg);
            draw_vertical_line(x + w - 1, y, h, ch, fg, bg);
        }
    }

    void draw_rect(const rect& r, char32_t ch = U'\u2588',
                   const terminal_color& fg = terminal_color::default_color(),
                   const terminal_color& bg = terminal_color::default_color(),
                   fill_mode mode = fill_mode::outline) {
        draw_rect(r.x, r.y, r.width, r.height, ch, fg, bg, mode);
    }

    void draw_rect_bounded(const rect& bounds, int x, int y, int w, int h,
                           char32_t ch = U'\u2588',
                           const terminal_color& fg = terminal_color::default_color(),
                           const terminal_color& bg = terminal_color::default_color(),
                           fill_mode mode = fill_mode::outline) {
        if (bounds.is_empty() || w <= 0 || h <= 0) return;

        rect dr{x, y, w, h};
        rect clipped = bounds.intersected(dr);
        if (clipped.is_empty()) return;

        draw_rect(clipped.x, clipped.y, clipped.width, clipped.height, ch, fg, bg, mode);
    }

    void draw_border(int x, int y, int w, int h, border_style style = border_style::single,
                     const terminal_color& fg = terminal_color::default_color(),
                     const terminal_color& bg = terminal_color::default_color()) {
        if (w <= 0 || h <= 0) return;

        char32_t h_line, v_line, tl, tr, bl, br;
        switch (style) {
            case border_style::single:
                h_line = U'\u2500'; v_line = U'\u2502';
                tl = U'\u250C'; tr = U'\u2510'; bl = U'\u2514'; br = U'\u2518';
                break;
            case border_style::double_line:
                h_line = U'\u2550'; v_line = U'\u2551';
                tl = U'\u2554'; tr = U'\u2557'; bl = U'\u255A'; br = U'\u255D';
                break;
            case border_style::rounded:
                h_line = U'\u2500'; v_line = U'\u2502';
                tl = U'\u256D'; tr = U'\u256E'; bl = U'\u2570'; br = U'\u256F';
                break;
            case border_style::thick:
                h_line = U'\u2501'; v_line = U'\u2503';
                tl = U'\u250F'; tr = U'\u2513'; bl = U'\u2517'; br = U'\u251B';
                break;
            case border_style::ascii:
            default:
                h_line = U'-'; v_line = U'|';
                tl = U'+'; tr = U'+'; bl = U'+'; br = U'+';
                break;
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

    // ---- 渲染 ----

    /**
     * @brief 渲染整个画布到终端
     *
     * 使用差异渲染：只输出自上次渲染后发生变化的行列
     * 首次渲染会输出全部内容
     */
    void render() {
        if (width_ <= 0 || height_ <= 0) return;

        std::cout << ansi::cursor_hide;

        if (dirty_full_) {
            // 首次渲染：全部输出
            for (int y = 0; y < height_; ++y)
                render_line(y, 0, width_);
            dirty_full_ = false;
            dirty_rect_ = rect{};
        } else if (dirty_) {
            // 差异渲染：仅输出脏区域
            int start_y = (std::max)(0, dirty_rect_.y);
            int end_y = (std::min)(height_, dirty_rect_.y + dirty_rect_.height);
            int start_x = (std::max)(0, dirty_rect_.x);
            int end_x = (std::min)(width_, dirty_rect_.x + dirty_rect_.width);

            for (int y = start_y; y < end_y; ++y)
                render_line(y, start_x, end_x);

            dirty_ = false;
            dirty_rect_ = rect{};
        }

        std::cout << ansi::cursor_show << std::flush;
    }

    void render_at(int screen_x, int screen_y) {
        origin_ = point{screen_x, screen_y};
        dirty_ = true;
        dirty_full_ = true;
        render();
    }

    void render_at(const point& screen_pos) {
        render_at(screen_pos.x, screen_pos.y);
    }

    void render_region(const rect& region) {
        int start_y = (std::max)(0, region.y);
        int end_y = (std::min)(height_, region.y + region.height);
        int start_x = (std::max)(0, region.x);
        int end_x = (std::min)(width_, region.x + region.width);

        if (start_y >= end_y || start_x >= end_x) return;

        std::cout << ansi::cursor_hide;
        for (int y = start_y; y < end_y; ++y)
            render_line(y, start_x, end_x);
        std::cout << ansi::cursor_show << std::flush;
    }

    // ---- 画布间拷贝 ----

    void copy_from(const canvas& source, const point& dest_pos = point{0, 0}) {
        for (int y = 0; y < source.height_; ++y)
            for (int x = 0; x < source.width_; ++x)
                set_cell(dest_pos.x + x, dest_pos.y + y, source.get_cell(x, y));
    }

    void copy_region_from(const canvas& source, const rect& src_rect, const point& dest_pos) {
        for (int y = 0; y < src_rect.height; ++y)
            for (int x = 0; x < src_rect.width; ++x)
                set_cell(dest_pos.x + x, dest_pos.y + y,
                         source.get_cell(src_rect.x + x, src_rect.y + y));
    }

    void mark_all_dirty() {
        dirty_ = true;
        dirty_full_ = true;
        dirty_rect_ = rect{0, 0, width_, height_};
    }

private:
    int width_ = 0;
    int height_ = 0;
    std::vector<cell> buffer_;
    point origin_{0, 0};
    terminal_color default_bg_;  // 全局背景色，为 default_color() 时表示透明
    bool reset_owned_ = false;  // 是否拥有 ansi::reset 修改权

    // 脏区域追踪
    bool dirty_ = false;
    bool dirty_full_ = true;
    rect dirty_rect_{0, 0, 0, 0};

    void initialize_buffer() {
        size_t size = static_cast<size_t>(width_) * height_;
        cell bg_cell{U' ', terminal_color::default_color(), default_bg_};
        buffer_.resize(size, bg_cell);
        dirty_ = true;
        dirty_full_ = true;
        dirty_rect_ = rect{0, 0, width_, height_};
    }

    void mark_dirty(int x, int y) {
        dirty_ = true;
        if (dirty_full_) return;
        if (dirty_rect_.is_empty()) {
            dirty_rect_ = rect{x, y, 1, 1};
        } else {
            int end_x = (std::max)(dirty_rect_.x + dirty_rect_.width, x + 1);
            int end_y = (std::max)(dirty_rect_.y + dirty_rect_.height, y + 1);
            dirty_rect_.x = (std::min)(dirty_rect_.x, x);
            dirty_rect_.y = (std::min)(dirty_rect_.y, y);
            dirty_rect_.width = end_x - dirty_rect_.x;
            dirty_rect_.height = end_y - dirty_rect_.y;
        }
    }

    /**
     * @brief 同步全局 ansi::reset 到画布底色
     *
     * 使 ansi::reset 在重置终端属性的同时恢复画布背景色，
     * 避免绘制过程中因 ansi::reset 导致背景闪烁到终端默认色。
     */
    void sync_ansi_reset() {
        if (default_bg_.mode() != color_mode::default_mode && !default_bg_.is_transparent()) {
            ansi::reset = std::string("\033[0m") + default_bg_.to_background_ansi();
            reset_owned_ = true;
        } else {
            if (reset_owned_) ansi::reset = "\033[0m";
            reset_owned_ = false;
        }
    }

    /**
     * @brief 渲染单行中指定列范围的内容
     */
    void render_line(int y, int start_x, int end_x) {
        std::cout << ansi::cursor_position(origin_.y + y + 1, origin_.x + start_x + 1);

        std::string line_output;
        std::optional<terminal_color> current_fg;
        std::optional<terminal_color> current_bg;
        cell_flags current_flags = cell_flags::none;

        // 行起始先输出 canvas 全局背景色，作为该行底色
        if (default_bg_.mode() != color_mode::default_mode && !default_bg_.is_transparent()) {
            line_output += default_bg_.to_background_ansi();
            current_bg = default_bg_;
        }

        for (int x = start_x; x < end_x; ++x) {
            const cell& c = buffer_[y * width_ + x];

            if (c.foreground != current_fg) {
                line_output += c.foreground.to_foreground_ansi();
                current_fg = c.foreground;
            }
            // 仅当单元格有明确非透明背景色时才输出背景转义
            if (c.background.mode() != color_mode::default_mode && !c.background.is_transparent()
                && c.background != current_bg) {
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
                line_output += text_utils::encode_utf8(c.character);
            }
        }

        line_output += ansi::reset;
        std::cout << line_output;
    }
};

} // namespace terminal
} // namespace ui
