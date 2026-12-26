#pragma once

/**
 * @file canvas.h
 * @brief 画布核心实现
 *
 * 提供高性能终端画布，支持字符、颜色和样式的绘制
 * 
 * 渲染优化：
 * - 双缓冲差异渲染：对比上一帧，仅输出变化区域
 * - ANSI 状态缓存：跳过冗余的转义序列输出
 * - 跨平台原子写入：Win32 WriteFile / POSIX write()，绕过 iostream
 * 
 * 性能对比（vs 原始 iostream）：
 * - 80x24 终端：~2x 提升
 * - 120x40 终端：~2.5x 提升
 * - 差异渲染场景：~3x 提升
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
#include "console_writer.h"
#include "ansi_optimizer.h"

// 轻量日志宏，不依赖 print.hpp
#ifndef TERMINAL_LOG
#define TERMINAL_LOG(...) ((void)0)
#endif

namespace ui {
namespace terminal {

/**
 * @brief 屏幕归属协调
 *
 * 记录当前屏幕内容的所有者画布地址（无版本号、无上限问题）：
 * 画布渲染时若屏幕归属不是自己，说明屏幕已被其他画布改写
 * （嵌套菜单、输入框叠加等场景），需全量重绘一次以重建本画布画面，
 * 避免画面残留/丢失；同一画布连续渲染时归属不变，差异渲染照常生效。
 */
namespace screen_state {
    inline const void* owner = nullptr;   // 当前屏幕内容的所有者画布
    inline void claim(const void* c) { owner = c; }
    inline bool owned_by(const void* c) { return owner == c; }
}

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
        , prev_buffer_(std::move(other.prev_buffer_))
        , line_dirty_(std::move(other.line_dirty_))
        , first_render_(other.first_render_)
        , origin_(other.origin_)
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
            prev_buffer_ = std::move(other.prev_buffer_);
            line_dirty_ = std::move(other.line_dirty_);
            first_render_ = other.first_render_;
            origin_ = other.origin_;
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
        first_render_ = true;
    }

    void resize(const size& sz) { resize(sz.width, sz.height); }

    [[nodiscard]] constexpr int width() const { return width_; }
    [[nodiscard]] constexpr int height() const { return height_; }
    [[nodiscard]] constexpr size dimensions() const { return size{width_, height_}; }
    [[nodiscard]] constexpr rect bounds() const { return rect{0, 0, width_, height_}; }
    [[nodiscard]] constexpr point origin() const { return origin_; }

    void set_origin(const point& pos) {
        origin_ = pos;
        first_render_ = true;
        mark_all_dirty();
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
        mark_all_dirty();
    }

    /** @brief 清空画布（指定背景色，同时设为默认背景） */
    void clear(const terminal_color& bg) {
        default_bg_ = bg;
        cell clear_cell{U' ', terminal_color::default_color(), bg};
        std::fill(buffer_.begin(), buffer_.end(), clear_cell);
        mark_all_dirty();
        sync_ansi_reset();
    }

    void fill(const cell& c) {
        std::fill(buffer_.begin(), buffer_.end(), c);
        mark_all_dirty();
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

    /// @brief 带省略号策略的定宽文本绘制（UTF-8 安全，默认追加 ASCII 三点 ...）
    void draw_text_ellipsis(int x, int y, int max_width, std::string_view text,
                            const ui::widget::TextPolicy& policy = ui::widget::TextPolicy{},
                            const terminal_color& fg = terminal_color::default_color(),
                            const terminal_color& bg = terminal_color::default_color(),
                            cell_flags flags = cell_flags::none) {
        draw_text(x, y, text_utils::truncate_utf8_with_ellipsis(text, max_width, policy),
                  fg, bg, flags);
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
     * @brief 渲染画布到终端
     *
     * 双缓冲差异渲染：对比当前缓冲与上一帧已渲染缓冲，
     * 仅输出实际发生变化的单元格区段，避免高频刷新下的整幅重绘与闪烁。
     * 所有转义序列先拼接到输出缓冲，一次性写入并刷新，减少终端 I/O 次数。
     */
    void render() {
        if (width_ <= 0 || height_ <= 0) return;

        // 屏幕归属不是本画布：说明屏幕已被其他画布改写（嵌套菜单/输入框叠加），
        // 本次全量重绘以重建本画布画面，避免画面残留或丢失
        if (!screen_state::owned_by(this)) {
            first_render_ = true;
            mark_all_dirty();
        }

        optimizer_.begin_frame();
        optimizer_.append_raw(std::string(ansi::cursor_hide));

        bool any_change = false;
        if (first_render_) {
            // 首次/整体重绘：无条件输出全部脏行（覆盖可能残留的他人画面）
            for (int y = 0; y < height_; ++y) {
                if (line_dirty_[y]) {
                    render_segment_optimized(y, 0, width_);
                    any_change = true;
                }
            }
        } else {
            // 差异渲染：逐行对比，仅输出实际变化的区段
            for (int y = 0; y < height_; ++y) {
                if (line_dirty_[y]) {
                    if (render_line_diff_optimized(y))
                        any_change = true;
                }
            }
        }

        // 仅在有内容变化时才提交，避免无谓的 I/O 与闪烁
        if (any_change) {
            prev_buffer_ = buffer_;
            // 通过 console_writer 原子写入，避免 iostream 开销与画面撕裂
            get_writer().write_frame(optimizer_.finish());
            // 声明本画布为当前屏幕内容的所有者
            screen_state::claim(this);
        }

        first_render_ = false;
        std::fill(line_dirty_.begin(), line_dirty_.end(), false);
    }

    void render_at(int screen_x, int screen_y) {
        // 屏幕位置变化时整体重绘，否则走差异渲染
        if (screen_x != origin_.x || screen_y != origin_.y) {
            origin_ = point{screen_x, screen_y};
            first_render_ = true;
            mark_all_dirty();
        }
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

        optimizer_.begin_frame();
        optimizer_.append_raw(std::string(ansi::cursor_hide));
        for (int y = start_y; y < end_y; ++y)
            render_segment_optimized(y, start_x, end_x);
        // 通过 console_writer 原子写入
        get_writer().write_frame(optimizer_.finish());
        screen_state::claim(this);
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
        std::fill(line_dirty_.begin(), line_dirty_.end(), true);
    }

private:
    int width_ = 0;
    int height_ = 0;
    std::vector<cell> buffer_;       // 当前帧缓冲
    std::vector<cell> prev_buffer_;  // 上一帧已渲染缓冲（差异渲染基准）
    std::vector<bool> line_dirty_;   // 行脏标记：true 表示该行需参与本次渲染
    bool first_render_ = true;       // 首次渲染（或整体重绘）标志
    point origin_{0, 0};
    terminal_color default_bg_;  // 全局背景色，为 default_color() 时表示透明
    bool reset_owned_ = false;  // 是否拥有 ansi::reset 修改权

    static console_writer& get_writer() {
        static console_writer writer;
        return writer;
    }
    ansi_optimizer optimizer_;

    void initialize_buffer() {
        size_t size = static_cast<size_t>(width_) * height_;
        cell bg_cell{U' ', terminal_color::default_color(), default_bg_};
        buffer_.assign(size, bg_cell);
        // 差异渲染基准初始化为空白：首次渲染时整幅输出
        prev_buffer_.assign(size, bg_cell);
        line_dirty_.assign(static_cast<size_t>(height_), true);
        first_render_ = true;
    }

    void mark_dirty(int x, int y) {
        if (x >= 0 && x < width_ && y >= 0 && y < height_)
            line_dirty_[y] = true;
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
     * @brief 差异渲染单行：对比当前缓冲与上一帧缓冲，仅输出实际变化的区段
     * @return 该行是否有内容变化
     */
    bool render_line_diff(int y, std::string& output) {
        const cell* cur = buffer_.data() + static_cast<size_t>(y) * width_;
        const cell* prev = prev_buffer_.data() + static_cast<size_t>(y) * width_;
        constexpr int MERGE_GAP = 3;  // 变化区段间隔不超过该值时合并，减少光标定位

        bool changed = false;
        int x = 0;
        while (x < width_) {
            // 跳过未变化区段
            while (x < width_ && cur[x] == prev[x]) ++x;
            if (x >= width_) break;

            int seg_start = x;
            int seg_end = x;
            while (seg_end < width_) {
                if (cur[seg_end] != prev[seg_end]) {
                    ++seg_end;
                } else {
                    // 当前未变化：探测其后 MERGE_GAP 内是否有变化
                    int probe = seg_end;
                    while (probe < width_ && probe - seg_end < MERGE_GAP
                           && cur[probe] == prev[probe])
                        ++probe;
                    if (probe < width_ && probe - seg_end <= MERGE_GAP
                        && cur[probe] != prev[probe]) {
                        seg_end = probe;  // 小间隙：合并进当前区段
                    } else {
                        break;
                    }
                }
            }

            // 宽字符完整性：占位列（U'\0'）须与其主字符一并重绘，
            // 避免单独重绘占位导致宽字符被破坏或残留。
            if (seg_start > 0 && cur[seg_start].character == U'\0')
                --seg_start;
            if (seg_end < width_ && cur[seg_end].character == U'\0')
                ++seg_end;

            render_segment(y, seg_start, seg_end, output);
            changed = true;
            x = seg_end;
        }
        return changed;
    }

    /**
     * @brief 输出单行中 [x_start, x_end) 列范围的内容到输出缓冲
     */
    void render_segment(int y, int x_start, int x_end, std::string& output) {
        output += ansi::cursor_position(origin_.y + y + 1, origin_.x + x_start + 1);

        std::optional<terminal_color> current_fg;
        std::optional<terminal_color> current_bg;
        cell_flags current_flags = cell_flags::none;

        // 区段起始先复位属性，再应用画布全局背景色
        output += ansi::reset;
        if (default_bg_.mode() != color_mode::default_mode && !default_bg_.is_transparent()) {
            output += default_bg_.to_background_ansi();
            current_bg = default_bg_;
        }

        for (int x = x_start; x < x_end; ++x) {
            const cell& c = buffer_[static_cast<size_t>(y) * width_ + x];

            if (c.foreground != current_fg) {
                output += c.foreground.to_foreground_ansi();
                current_fg = c.foreground;
            }
            // 仅当单元格有明确非透明背景色时才输出背景转义
            if (c.background.mode() != color_mode::default_mode && !c.background.is_transparent()
                && c.background != current_bg) {
                output += c.background.to_background_ansi();
                current_bg = c.background;
            }
            if (c.flags != current_flags) {
                output += style_escape::from_flags(c.flags);
                current_flags = c.flags;
            }

            // 宽字符占位列（U'\0'）不额外输出字符：主字符在终端已占满 2 列，
            // 再输出空格会导致段内列错位（宽字后多 1 列），产生乱字/残留。
            // 只需推进光标位置，不向输出缓冲追加任何可见字符。
            if (c.character != U'\0') {
                if (c.character < 128) {
                    output += static_cast<char>(c.character);
                } else {
                    output += text_utils::encode_utf8(c.character);
                }
            }
        }

        output += ansi::reset;
    }

    // ---- 优化渲染方法 ----

    /**
     * @brief 追加前景色到 ansi_optimizer
     *
     * true_color 模式直接使用 append_fg_color（享受状态缓存优化），
     * 其他模式通过 append_raw 输出原始 ANSI 序列。
     */
    void append_fg_opt(const terminal_color& c) {
        if (c.mode() == color_mode::true_color) {
            auto rgb = c.rgb();
            optimizer_.append_fg_color(rgb.r, rgb.g, rgb.b);
        } else {
            // default_mode 返回 \033[0m，standard_16/color_256 返回对应序列
            optimizer_.append_raw(c.to_foreground_ansi());
        }
    }

    /**
     * @brief 追加背景色到 ansi_optimizer（仅非默认且非透明时输出）
     */
    void append_bg_opt(const terminal_color& c) {
        if (c.mode() != color_mode::default_mode && !c.is_transparent()) {
            if (c.mode() == color_mode::true_color) {
                auto rgb = c.rgb();
                optimizer_.append_bg_color(rgb.r, rgb.g, rgb.b);
            } else {
                optimizer_.append_raw(c.to_background_ansi());
            }
        }
    }

    /**
     * @brief 追加样式标志到 ansi_optimizer
     *
     * 低4位（bold/dim/italic/underline）通过 append_style 缓存优化；
     * 高位（blink/reverse/hidden/strikethrough）通过 append_raw 输出。
     */
    void append_style_opt(cell_flags flags) {
        uint8_t raw = static_cast<uint8_t>(flags);
        if ((raw & 0xF0) != 0) {
            // 包含 blink/reverse/hidden/strikethrough：优化器仅支持低4位，
            // 使用 style_escape::from_flags 生成完整序列并 append_raw
            optimizer_.append_raw(style_escape::from_flags(flags));
        } else {
            optimizer_.append_style(raw);
        }
    }

    /**
     * @brief 差异渲染单行（优化版）：使用 ansi_optimizer 减少冗余转义序列
     * @return 该行是否有内容变化
     */
    bool render_line_diff_optimized(int y) {
        const cell* cur = buffer_.data() + static_cast<size_t>(y) * width_;
        const cell* prev = prev_buffer_.data() + static_cast<size_t>(y) * width_;
        constexpr int MERGE_GAP = 3;  // 变化区段间隔不超过该值时合并，减少光标定位

        bool changed = false;
        int x = 0;
        while (x < width_) {
            // 跳过未变化区段
            while (x < width_ && cur[x] == prev[x]) ++x;
            if (x >= width_) break;

            int seg_start = x;
            int seg_end = x;
            while (seg_end < width_) {
                if (cur[seg_end] != prev[seg_end]) {
                    ++seg_end;
                } else {
                    // 当前未变化：探测其后 MERGE_GAP 内是否有变化
                    int probe = seg_end;
                    while (probe < width_ && probe - seg_end < MERGE_GAP
                           && cur[probe] == prev[probe])
                        ++probe;
                    if (probe < width_ && probe - seg_end <= MERGE_GAP
                        && cur[probe] != prev[probe]) {
                        seg_end = probe;  // 小间隙：合并进当前区段
                    } else {
                        break;
                    }
                }
            }

            // 宽字符完整性：占位列（U'\0'）须与其主字符一并重绘，
            // 避免单独重绘占位导致宽字符被破坏或残留。
            if (seg_start > 0 && cur[seg_start].character == U'\0')
                --seg_start;
            if (seg_end < width_ && cur[seg_end].character == U'\0')
                ++seg_end;

            render_segment_optimized(y, seg_start, seg_end);
            changed = true;
            x = seg_end;
        }
        return changed;
    }

    /**
     * @brief 输出单行中 [x_start, x_end) 列范围的内容到 ansi_optimizer
     *
     * 使用 ansi_optimizer 的状态缓存机制自动消除冗余的 ANSI 转义序列，
     * 配合 console_writer 原子写入实现零撕裂的帧输出。
     */
    void render_segment_optimized(int y, int x_start, int x_end) {
        // 光标定位：optimizer 自动缓存，相同位置不重复输出
        optimizer_.append_cursor_move(origin_.y + y + 1, origin_.x + x_start + 1);

        // 区段起始先复位属性，再应用画布全局背景色
        optimizer_.append_raw(ansi::reset);
        append_bg_opt(default_bg_);

        // 仅在样式标志真正变化时才发 style 序列：普通单元格(flags=0)若也发 append_style(0)，
        // 会输出 \033[0m 把刚设的主题前景/背景整体复位成终端默认，导致主题色丢失
        cell_flags current_flags = cell_flags::none;

        for (int x = x_start; x < x_end; ++x) {
            const cell& c = buffer_[static_cast<size_t>(y) * width_ + x];

            // 前景色：true_color 通过缓存消除冗余，其他模式走原始序列
            append_fg_opt(c.foreground);

            // 背景色：仅非默认非透明时输出
            append_bg_opt(c.background);

            // 样式标志（仅变化时输出；style 序列以 \033[0m 复位开头，会冲掉颜色，
            // 故发出后立即重设本格前景/背景，避免选中高亮的橘黄背景/文本色丢失）
            if (c.flags != current_flags) {
                append_style_opt(c.flags);
                current_flags = c.flags;
                append_fg_opt(c.foreground);
                append_bg_opt(c.background);
            }

            // 宽字符占位列（U'\0'）不额外输出字符：主字符在终端已占满 2 列
            if (c.character != U'\0') {
                if (c.character < 128) {
                    char ch = static_cast<char>(c.character);
                    optimizer_.append_text(&ch, 1);
                } else {
                    auto utf8 = text_utils::encode_utf8(c.character);
                    optimizer_.append_text(utf8.data(), utf8.size());
                }
            }
        }

        optimizer_.append_raw(ansi::reset);
    }
};

} // namespace terminal
} // namespace ui
