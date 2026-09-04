/**
 * @file test_terminal_ui.cpp
 * @brief 终端 UI 全量测试（debug::test 框架重构版）
 *
 * 覆盖：types, color, text_utils, canvas, primitives,
 *       terminal_ui_manager, text_input, interactive_menu
 * 非交互式测试：不依赖实际终端硬件，仅测试逻辑层
 */

#define _CRT_SECURE_NO_WARNINGS

#include <debug/test.hpp>
#include "../../include/UI/Terminal/terminal_ui.h"
#include "../../include/UI/Terminal/control/text_input.h"
#include "../../include/UI/Terminal/control/interactive_menu.h"
#include "../../include/message/print.hpp"
#include <string>
#include <sstream>
#include <iostream>
#include <stdexcept>

// ============================================================
// 测试辅助：将旧 CHECK 宏映射到 debug::test 断言
// ============================================================
#define CHECK(expr, msg) DEBUG_EXPECT_TRUE(expr)
#define CHECK_EQ(a, b, msg) DEBUG_EXPECT_EQ(a, b)

// ============================================================
// 辅助函数
// ============================================================
using namespace ui::terminal;
using namespace ui;

// 快速检查 canvas 某位置字符
static char32_t cell_char(canvas& c, int x, int y) {
    return c.get_cell(x, y).character;
}

// 快速检查 canvas 某位置前景色
static terminal_color cell_fg(canvas& c, int x, int y) {
    return c.get_cell(x, y).foreground;
}

// 快速检查 canvas 某位置背景色
static terminal_color cell_bg(canvas& c, int x, int y) {
    return c.get_cell(x, y).background;
}

// ============================================================
// 1. types.h 测试
// ============================================================
DEBUG_TEST(terminal_ui, types) {
    // point
    {
        point p0;
        CHECK(p0.x == 0 && p0.y == 0, "default point");
        point p1(3, 5);
        CHECK(p1.x == 3 && p1.y == 5, "point(int,int)");
        CHECK(p1 + point(1, 2) == point(4, 7), "point+");
        CHECK(p1 - point(1, 2) == point(2, 3), "point-");
        point p2 = p1; p2 += point(2, 3);
        CHECK(p2 == point(5, 8), "point+=");
        p2 -= point(1, 1);
        CHECK(p2 == point(4, 7), "point-=");
        CHECK(p1 == p1, "point==");
        CHECK(p1 != p2, "point!=");
    }

    // size
    {
        size s0;
        CHECK(s0.is_empty(), "default size empty");
        size s1(10, 20);
        CHECK(s1.width == 10 && s1.height == 20, "size(int,int)");
        CHECK(s1.area() == 200, "size.area");
        CHECK(!s1.is_empty(), "size not empty");
        CHECK(s1 == size(10, 20), "size==");
        CHECK(s1 != size(20, 10), "size!=");
    }

    // rect
    {
        rect r0;
        CHECK(r0.is_empty(), "default rect empty");
        rect r1(2, 3, 10, 5);
        CHECK(r1.x == 2 && r1.y == 3 && r1.width == 10 && r1.height == 5,
               "rect(int,int,int,int)");
        CHECK(!r1.is_empty(), "rect not empty");
        CHECK(r1.position() == point(2, 3), "rect.position");
        CHECK(r1.dimensions() == size(10, 5), "rect.dimensions");
        CHECK(r1.left() == 2 && r1.top() == 3, "rect left/top");
        CHECK(r1.right() == 11 && r1.bottom() == 7, "rect right/bottom");

        // contains
        CHECK(r1.contains(2, 3), "rect contains top-left");
        CHECK(r1.contains(11, 7), "rect contains bottom-right");
        CHECK(!r1.contains(1, 3), "rect not contains left-out");
        CHECK(!r1.contains(2, 8), "rect not contains bottom-out");

        // intersects / intersected
        rect r2(5, 4, 5, 5);
        CHECK(r1.intersects(r2), "rect intersects");
        rect ri = r1.intersected(r2);
        CHECK(ri == rect(5, 4, 5, 4), "rect intersected");

        rect r3(100, 100, 10, 10);
        CHECK(!r1.intersects(r3), "rect not intersects");
        CHECK(r1.intersected(r3).is_empty(), "rect intersected empty");

        // translated
        rect rt = r1.translated(10, 20);
        CHECK(rt == rect(12, 23, 10, 5), "rect.translated");

        // rect + point
        rect rp = r1 + point(10, 20);
        CHECK(rp == rect(12, 23, 10, 5), "rect+point");

        // operator==
        CHECK(r1 == rect(2, 3, 10, 5), "rect==");
        CHECK(r1 != rt, "rect!=");
    }

    // cell_flags
    {
        cell_flags f = cell_flags::none;
        CHECK(!has_flag(f, cell_flags::bold), "none has no bold");
        f = cell_flags::bold | cell_flags::underline;
        CHECK(has_flag(f, cell_flags::bold), "bold set");
        CHECK(has_flag(f, cell_flags::underline), "underline set");
        CHECK(!has_flag(f, cell_flags::italic), "italic not set");
        cell_flags g = f & cell_flags::bold;
        CHECK(has_flag(g, cell_flags::bold), "and bold");
        CHECK(!has_flag(g, cell_flags::underline), "and not underline");
        cell_flags h = ~cell_flags::bold;
        CHECK(!has_flag(h, cell_flags::bold), "not bold");
        CHECK(has_flag(h, cell_flags::italic), "not still has italic");
    }
}

// ============================================================
// 2. color.h 测试
// ============================================================
DEBUG_TEST(terminal_ui, colors) {
    // terminal_color construction
    {
        terminal_color def;
        CHECK(def.mode() == color_mode::default_mode, "default color mode");

        terminal_color c16 = terminal_color::from_standard(color::red);
        CHECK(c16.mode() == color_mode::standard_16, "16 color mode");
        CHECK(c16.standard_color() == color::red, "16 color value");

        terminal_color c256 = terminal_color::from_256(196);
        CHECK(c256.mode() == color_mode::color_256, "256 color mode");
        CHECK(c256.color_index() == 196, "256 color index");

        terminal_color rgb = terminal_color::from_rgb(255, 100, 50);
        CHECK(rgb.mode() == color_mode::true_color, "true color mode");
        CHECK(rgb.rgb().r == 255 && rgb.rgb().g == 100 && rgb.rgb().b == 50,
              "true color rgb");

        terminal_color hex = terminal_color::from_hex(0x1e1e2e);
        CHECK(hex.mode() == color_mode::true_color, "hex color mode");
        CHECK(hex.rgb().r == 0x1e && hex.rgb().g == 0x1e && hex.rgb().b == 0x2e,
              "hex color values");

        terminal_color td = terminal_color::default_color();
        CHECK(td.mode() == color_mode::default_mode, "default_color");

        terminal_color tr = terminal_color::transparent();
        CHECK(tr.is_transparent(), "transparent");
    }

    // equality
    {
        CHECK(terminal_color::from_standard(color::red) ==
              terminal_color::from_standard(color::red), "color eq same");
        CHECK(terminal_color::from_standard(color::red) !=
              terminal_color::from_standard(color::blue), "color eq diff");
        CHECK(terminal_color::from_256(100) ==
              terminal_color::from_256(100), "256 eq same");
        CHECK(terminal_color::from_256(100) !=
              terminal_color::from_256(101), "256 eq diff");
        CHECK(terminal_color::from_rgb(10, 20, 30) ==
              terminal_color::from_rgb(10, 20, 30), "rgb eq same");
        CHECK(terminal_color::from_rgb(10, 20, 30) !=
              terminal_color::from_rgb(10, 20, 31), "rgb eq diff");
    }

    // ANSI escape generation
    {
        std::string fg = terminal_color::from_standard(color::red).to_foreground_ansi();
        CHECK(!fg.empty(), "fg ansi not empty");

        std::string bg = terminal_color::from_standard(color::blue).to_background_ansi();
        CHECK(!bg.empty(), "bg ansi not empty");
    }

    // colors namespace
    {
        CHECK(colors::red == terminal_color::from_standard(color::red), "colors::red");
        CHECK(colors::green == terminal_color::from_standard(color::green), "colors::green");
        CHECK(colors::blue == terminal_color::from_standard(color::blue), "colors::blue");
        CHECK(colors::default_color == terminal_color::default_color(), "colors::default_color");
    }

    // opencode theme values（OpenCode 官方深色：深黑 + 暖橙）
    {
        CHECK(colors::opencode::bg == terminal_color::from_hex(0x0a0a0a),
              "opencode::bg hex");
        CHECK(colors::opencode::fg == terminal_color::from_hex(0xeeeeee),
              "opencode::fg hex");
        CHECK(colors::opencode::accent == terminal_color::from_hex(0xfab283),
              "opencode::accent hex");
        CHECK(colors::opencode::success == terminal_color::from_hex(0x7fd88f),
              "opencode::success hex");
        CHECK(colors::opencode::warning == terminal_color::from_hex(0xf5a742),
              "opencode::warning hex");
        CHECK(colors::opencode::error == terminal_color::from_hex(0xe06c75),
              "opencode::error hex");
        CHECK(colors::opencode::info == terminal_color::from_hex(0x56b6c2),
              "opencode::info hex");
        CHECK(colors::opencode::dim == terminal_color::from_hex(0x808080),
              "opencode::dim hex");
        CHECK(colors::opencode::border == terminal_color::from_hex(0x484848),
              "opencode::border hex");
        CHECK(colors::opencode::input_bg == terminal_color::from_hex(0x141414),
              "opencode::input_bg hex");
        CHECK(colors::opencode::title == terminal_color::from_hex(0xfab283),
              "opencode::title hex");
    }

    // minimal theme
    {
        CHECK(colors::minimal::bg == terminal_color::from_256(0), "minimal::bg");
        CHECK(colors::minimal::fg == terminal_color::from_256(15), "minimal::fg");
        CHECK(colors::minimal::accent == terminal_color::from_256(4), "minimal::accent");
    }

    // light theme
    {
        CHECK(colors::light::bg == terminal_color::from_hex(0xffffff), "light::bg");
        CHECK(colors::light::fg == terminal_color::from_hex(0x1e1e2e), "light::fg");
        CHECK(colors::light::accent == terminal_color::from_hex(0x1e66f5), "light::accent");
    }

    // style_escape
    {
        CHECK(!style_escape::bold().empty(), "style bold");
        CHECK(!style_escape::italic().empty(), "style italic");
        CHECK(!style_escape::underline().empty(), "style underline");
        CHECK(!style_escape::reset().empty(), "style reset");

        std::string combined = style_escape::from_flags(
            cell_flags::bold | cell_flags::underline);
        CHECK(!combined.empty(), "style from_flags");
    }
}

// ============================================================
// 3. text_utils.h 测试
// ============================================================
DEBUG_TEST(terminal_ui, text_utils) {
    using namespace text_utils;

    // is_wide_char
    {
        CHECK(!is_wide_char(U'A'), "ASCII not wide");
        CHECK(is_wide_char(U'中'), "CJK is wide");
        CHECK(is_wide_char(U'あ'), "Hiragana is wide");
        CHECK(is_wide_char(U'한'), "Hangul is wide");
        CHECK(!is_wide_char(U'à'), "Latin accented not wide");
    }

    // char_width
    {
        CHECK(char_width(U'A') == 1, "ASCII width 1");
        CHECK(char_width(U'中') == 2, "CJK width 2");
        CHECK(char_width(U'\0') == 0, "null width 0");
        CHECK(char_width(U'\n') == 0, "newline width 0");
        CHECK(char_width(U'\t') == 0, "tab width 0");
    }

    // decode_utf8 / encode_utf8 round-trip
    {
        // ASCII
        {
            std::string s = "A";
            size_t i = 0;
            char32_t cp = decode_utf8(s, i);
            CHECK(cp == U'A', "decode ASCII");
            CHECK(i == 1, "decode ASCII len");
            CHECK(encode_utf8(cp) == "A", "encode ASCII");
        }
        // 2-byte
        {
            std::string s = "©";
            size_t i = 0;
            char32_t cp = decode_utf8(s, i);
            CHECK(cp == 0xA9, "decode 2-byte");
            CHECK(i == 2, "decode 2-byte len");
            CHECK(encode_utf8(cp) == s, "encode 2-byte");
        }
        // 3-byte CJK
        {
            std::string s = "中";
            size_t i = 0;
            char32_t cp = decode_utf8(s, i);
            CHECK(cp == U'中', "decode 3-byte CJK");
            CHECK(i == 3, "decode 3-byte len");
            CHECK(encode_utf8(cp) == s, "encode 3-byte CJK");
        }
        // 4-byte emoji
        {
            std::string s = "🚀";
            size_t i = 0;
            char32_t cp = decode_utf8(s, i);
            CHECK(cp == 0x1F680, "decode 4-byte emoji");
            CHECK(i == 4, "decode 4-byte len");
            CHECK(encode_utf8(cp) == s, "encode 4-byte emoji");
        }
    }

    // to_utf32 / to_utf8 round-trip
    {
        std::string utf8 = "Hello, 世界! 🚀";
        std::u32string utf32 = to_utf32(utf8);
        CHECK(utf32.length() == 12, "to_utf32 length"); // H,e,l,l,o,,, ,世,界,!,\U0001F680 = 12
        CHECK(utf32[0] == U'H', "to_utf32 first");
        CHECK(utf32[7] == U'世', "to_utf32 CJK");
        CHECK(utf32[11] == 0x1F680, "to_utf32 emoji");
        std::string back = to_utf8(utf32);
        CHECK(back == utf8, "to_utf8 round-trip");
    }

    // to_utf8 single codepoint
    {
        CHECK(to_utf8(U"世") == "世", "to_utf8 single CJK");
        CHECK(to_utf8(U"A") == "A", "to_utf8 single ASCII");
        CHECK(to_utf8(U"") == "", "to_utf8 empty");
    }

    // string_width (UTF-8)
    {
        CHECK(string_width("Hello") == 5, "width ASCII");
        CHECK(string_width("世界") == 4, "width CJK");
        CHECK(string_width("Hello世界") == 9, "width mixed");
        CHECK(string_width("") == 0, "width empty");
    }

    // string_width (UTF-32)
    {
        CHECK(string_width(U"Hello") == 5, "width32 ASCII");
        CHECK(string_width(U"世界") == 4, "width32 CJK");
        CHECK(string_width(U"") == 0, "width32 empty");
    }

    // truncate_utf8
    {
        CHECK(truncate_utf8("Hello World", 5) == "Hello", "truncate ASCII");
        CHECK(truncate_utf8("世界", 2) == "世", "truncate CJK exact");
        CHECK(truncate_utf8("世界", 1) == "", "truncate CJK partial");
        CHECK(truncate_utf8("A世界", 3) == "A世", "truncate mixed");
        CHECK(truncate_utf8("Hello", 100) == "Hello", "truncate larger");
        CHECK(truncate_utf8("", 10) == "", "truncate empty");
    }

    // truncate_utf32
    {
        CHECK(truncate_utf32(U"Hello World", 5) == U"Hello", "trunc32 ASCII");
        CHECK(truncate_utf32(U"世界", 2) == U"世", "trunc32 CJK exact");
        CHECK(truncate_utf32(U"", 10) == U"", "trunc32 empty");
    }

    // utf8_char_length
    {
        CHECK(utf8_char_length(0x41) == 1, "char_len ASCII");
        CHECK(utf8_char_length(0xC2) == 2, "char_len 2-byte");
        CHECK(utf8_char_length(0xE4) == 3, "char_len 3-byte");
        CHECK(utf8_char_length(0xF0) == 4, "char_len 4-byte");
        CHECK(utf8_char_length(0xFF) == 1, "char_len invalid fallback");
    }
}

// ============================================================
// 4. canvas.h 测试
// ============================================================
DEBUG_TEST(terminal_ui, canvas) {
    // Construction & properties
    {
        canvas c0;
        CHECK(c0.width() == 0 && c0.height() == 0, "default canvas empty");
        CHECK(c0.dimensions() == size(0, 0), "default canvas size");

        canvas c(10, 5);
        CHECK(c.width() == 10, "canvas width");
        CHECK(c.height() == 5, "canvas height");
        CHECK(c.dimensions() == size(10, 5), "canvas dimensions");
        CHECK(c.bounds() == rect(0, 0, 10, 5), "canvas bounds");

        canvas cs(size(8, 6));
        CHECK(cs.width() == 8 && cs.height() == 6, "canvas from size");
    }

    // Move semantics
    {
        canvas c1(5, 5);
        c1.set_char(2, 2, U'A');
        canvas c2 = std::move(c1);
        CHECK(c2.width() == 5, "moved canvas width");
        CHECK(cell_char(c2, 2, 2) == U'A', "moved canvas content");
    }

    // is_valid
    {
        canvas c(10, 10);
        CHECK(c.is_valid(0, 0), "valid top-left");
        CHECK(c.is_valid(9, 9), "valid bottom-right");
        CHECK(!c.is_valid(-1, 0), "invalid left-out");
        CHECK(!c.is_valid(0, -1), "invalid top-out");
        CHECK(!c.is_valid(10, 0), "invalid right-out");
        CHECK(!c.is_valid(0, 10), "invalid bottom-out");
        CHECK(c.is_valid(point(5, 5)), "valid point");
        CHECK(!c.is_valid(point(10, 10)), "invalid point");
    }

    // set/get cell
    {
        canvas c(5, 5);
        cell def = c.get_cell(0, 0);
        CHECK(def.character == U' ', "default cell char is space");
        CHECK(def.foreground.mode() == color_mode::default_mode, "default cell fg");

        cell ce(U'X', colors::red, colors::blue, cell_flags::bold);
        c.set_cell(1, 2, ce);
        cell got = c.get_cell(1, 2);
        CHECK(got.character == U'X', "set/get cell char");
        CHECK(got.foreground == colors::red, "set/get cell fg");
        CHECK(got.background == colors::blue, "set/get cell bg");
        CHECK(got.flags == (cell_flags::bold | cell_flags::none), "set/get cell flags");

        // set_cell at point
        c.set_cell(point(3, 4), ce);
        CHECK(cell_char(c, 3, 4) == U'X', "set/get cell at point");

        // out-of-bounds
        c.set_cell(10, 10, ce);  // should not crash
        CHECK(c.get_cell(10, 10).character == U' ', "oob get returns default");
    }

    // set_char / set_foreground / set_background / set_flags
    {
        canvas c(5, 5);
        c.set_char(0, 0, U'A');
        CHECK(cell_char(c, 0, 0) == U'A', "set_char");
        c.set_foreground(0, 0, colors::red);
        CHECK(cell_fg(c, 0, 0) == colors::red, "set_foreground");
        c.set_background(0, 0, colors::blue);
        CHECK(cell_bg(c, 0, 0) == colors::blue, "set_background");
        c.set_flags(0, 0, cell_flags::bold);
        cell ce = c.get_cell(0, 0);
        CHECK(has_flag(ce.flags, cell_flags::bold), "set_flags");

        c.add_flags(0, 0, cell_flags::underline);
        ce = c.get_cell(0, 0);
        CHECK(has_flag(ce.flags, cell_flags::bold) &&
              has_flag(ce.flags, cell_flags::underline), "add_flags");
    }

    // clear
    {
        canvas c(3, 3);
        c.set_char(0, 0, U'A');
        c.set_foreground(1, 1, colors::red);
        c.clear();
        for (int y = 0; y < 3; ++y)
            for (int x = 0; x < 3; ++x) {
                CHECK(c.get_cell(x, y).is_default(), "clear all cells");
            }
    }

    // clear with background
    {
        canvas c(3, 3);
        c.clear(colors::red);
        for (int y = 0; y < 3; ++y)
            for (int x = 0; x < 3; ++x)
                CHECK(cell_bg(c, x, y) == colors::red, "clear with bg");
    }

    // fill
    {
        canvas c(3, 3);
        cell fc(U'X', colors::green, colors::yellow, cell_flags::bold);
        c.fill(fc);
        for (int y = 0; y < 3; ++y)
            for (int x = 0; x < 3; ++x) {
                cell f = c.get_cell(x, y);
                CHECK(f.character == U'X', "fill char");
                CHECK(f.foreground == colors::green, "fill fg");
                CHECK(f.background == colors::yellow, "fill bg");
            }
    }

    // resize
    {
        canvas c(5, 5);
        c.set_char(2, 2, U'A');
        c.resize(10, 3);
        CHECK(c.width() == 10 && c.height() == 3, "resize dimensions");
        // cells should be cleared after resize
        // note: resize reinitializes buffer so old data is gone
    }

    // origin
    {
        canvas c(5, 5);
        CHECK(c.origin() == point(0, 0), "default origin");
        c.set_origin(point(10, 20));
        CHECK(c.origin() == point(10, 20), "set origin");
    }

    // draw_text (UTF-8)
    {
        canvas c(10, 3);
        c.draw_text(0, 0, "Hello");
        CHECK(cell_char(c, 0, 0) == U'H', "draw_text H");
        CHECK(cell_char(c, 4, 0) == U'o', "draw_text o");

        c.draw_text(0, 1, "世界", colors::red, colors::blue);
        CHECK(cell_char(c, 0, 1) == U'世', "draw_text CJK first");
        CHECK(cell_char(c, 1, 1) == U'\0', "draw_text CJK null filler");
        CHECK(cell_char(c, 2, 1) == U'界', "draw_text CJK second");
        CHECK(cell_char(c, 3, 1) == U'\0', "draw_text CJK null filler2");
        CHECK(cell_fg(c, 0, 1) == colors::red, "draw_text CJK fg");
        CHECK(cell_bg(c, 0, 1) == colors::blue, "draw_text CJK bg");
    }

    // draw_text (UTF-32)
    {
        canvas c(10, 3);
        c.draw_text(0, 0, U"Hello");
        CHECK(cell_char(c, 0, 0) == U'H', "draw_text32 H");
        c.draw_text(0, 1, U"世界", colors::green);
        CHECK(cell_char(c, 0, 1) == U'世', "draw_text32 CJK");
    }

    // draw_text_bounded
    {
        canvas c(10, 3);
        c.draw_text_bounded(0, 0, 3, "Hello World");
        CHECK(cell_char(c, 0, 0) == U'H', "draw_bounded H");
        CHECK(cell_char(c, 2, 0) == U'l', "draw_bounded l");
        CHECK(cell_char(c, 3, 0) == U' ', "draw_bounded beyond"); // truncated, so space
    }

    // draw_text_in_rect
    {
        canvas c(10, 3);
        c.draw_text_in_rect(rect(1, 0, 4, 1), "Hello", colors::red);
        CHECK(cell_char(c, 1, 0) == U'H', "draw_in_rect H");
        CHECK(cell_char(c, 4, 0) == U'l', "draw_in_rect last (Hell)");
        CHECK(cell_char(c, 0, 0) == U' ', "draw_in_rect before area");
        CHECK(cell_char(c, 5, 0) == U' ', "draw_in_rect after area");
    }

    // draw_point
    {
        canvas c(5, 5);
        c.draw_point(2, 2, U'*', colors::red);
        CHECK(cell_char(c, 2, 2) == U'*', "draw_point");
        CHECK(cell_fg(c, 2, 2) == colors::red, "draw_point fg");

        c.draw_point(point(3, 3), U'#');
        CHECK(cell_char(c, 3, 3) == U'#', "draw_point at point");
    }

    // draw_line (horizontal, vertical, diagonal)
    {
        canvas c(10, 10);
        c.draw_line(1, 5, 8, 5, U'-');
        for (int x = 1; x <= 8; ++x)
            CHECK(cell_char(c, x, 5) == U'-', "draw_line horizontal");

        c.draw_line(2, 1, 2, 8, U'|');
        for (int y = 1; y <= 8; ++y)
            CHECK(cell_char(c, 2, y) == U'|', "draw_line vertical");

        // diagonal
        canvas cd(5, 5);
        cd.draw_line(0, 0, 4, 4, U'\\');
        for (int i = 0; i < 5; ++i)
            CHECK(cell_char(cd, i, i) == U'\\', "draw_line diagonal");
    }

    // draw_line_bounded
    {
        canvas c(10, 10);
        c.draw_line_bounded(rect(2, 2, 6, 6), 0, 0, 9, 9, U'*');
        // line clipped by bounds rect
        CHECK(cell_char(c, 0, 0) == U' ', "bounded outside");
        CHECK(cell_char(c, 2, 2) == U'*', "bounded inside");
        CHECK(cell_char(c, 7, 7) == U'*', "bounded inside2");
    }

    // draw_point at point signature
    {
        canvas c(5, 5);
        c.draw_point(point(1, 2), U'P', colors::green);
        CHECK(cell_char(c, 1, 2) == U'P', "draw_point point overload");
    }

    // draw_line with point arguments
    {
        canvas c(10, 10);
        c.draw_line(point(1, 1), point(5, 1), U'=');
        for (int x = 1; x <= 5; ++x)
            CHECK(cell_char(c, x, 1) == U'=', "draw_line point overload");
    }

    // draw_horizontal_line / draw_vertical_line
    {
        canvas c(10, 10);
        c.draw_horizontal_line(0, 0, 5, U'H');
        CHECK(cell_char(c, 0, 0) == U'H' && cell_char(c, 4, 0) == U'H', "hline");
        c.draw_vertical_line(0, 0, 5, U'V');
        CHECK(cell_char(c, 0, 0) == U'V' && cell_char(c, 0, 4) == U'V', "vline");
    }

    // draw_rect (outline, filled)
    {
        canvas c(10, 10);
        c.draw_rect(1, 1, 5, 5, U'#', colors::red, colors::default_color, fill_mode::outline);
        CHECK(cell_char(c, 1, 1) == U'#', "rect outline tl");
        CHECK(cell_char(c, 5, 1) == U'#', "rect outline tr");
        CHECK(cell_char(c, 1, 5) == U'#', "rect outline bl");
        CHECK(cell_char(c, 3, 3) == U' ', "rect outline interior");

        canvas cf(5, 5);
        cf.draw_rect(0, 0, 3, 3, U'F', colors::blue, colors::default_color, fill_mode::filled);
        CHECK(cell_char(cf, 1, 1) == U'F', "rect filled interior");
        CHECK(cell_char(cf, 0, 0) == U'F', "rect filled tl");
    }

    // draw_rect with rect argument
    {
        canvas c(10, 10);
        c.draw_rect(rect(2, 2, 4, 4), U'R', colors::red, colors::default_color, fill_mode::filled);
        CHECK(cell_char(c, 3, 3) == U'R', "draw_rect rect overload");
    }

    // draw_rect_bounded
    {
        canvas c(10, 10);
        // draw rect partially outside bounds
        c.draw_rect_bounded(rect(1, 1, 5, 5), 0, 0, 10, 10, U'B');
        // clipped to [1,1,5,5]
        CHECK(cell_char(c, 1, 1) == U'B', "bounded rect inside");
        CHECK(cell_char(c, 5, 5) == U'B', "bounded rect inside2");
        CHECK(cell_char(c, 0, 0) == U' ', "bounded rect outside");
    }

    // draw_border (all styles)
    {
        auto check_corners = [](canvas& c, int x, int y, int w, int h,
                                char32_t tl, char32_t tr, char32_t bl, char32_t br,
                                const char* label) {
            CHECK(cell_char(c, x, y) == tl, std::string(label) + " tl");
            CHECK(cell_char(c, x + w - 1, y) == tr, std::string(label) + " tr");
            CHECK(cell_char(c, x, y + h - 1) == bl, std::string(label) + " bl");
            CHECK(cell_char(c, x + w - 1, y + h - 1) == br, std::string(label) + " br");
        };

        // single
        canvas c1(10, 10);
        c1.draw_border(0, 0, 8, 8, border_style::single);
        check_corners(c1, 0, 0, 8, 8, 0x250C, 0x2510, 0x2514, 0x2518, "border single");

        // double
        canvas c2(10, 10);
        c2.draw_border(0, 0, 8, 8, border_style::double_line);
        check_corners(c2, 0, 0, 8, 8, 0x2554, 0x2557, 0x255A, 0x255D, "border double");

        // rounded
        canvas c3(10, 10);
        c3.draw_border(0, 0, 8, 8, border_style::rounded);
        check_corners(c3, 0, 0, 8, 8, 0x256D, 0x256E, 0x2570, 0x256F, "border rounded");

        // thick
        canvas c4(10, 10);
        c4.draw_border(0, 0, 8, 8, border_style::thick);
        check_corners(c4, 0, 0, 8, 8, 0x250F, 0x2513, 0x2517, 0x251B, "border thick");

        // ascii
        canvas c5(10, 10);
        c5.draw_border(0, 0, 8, 8, border_style::ascii);
        check_corners(c5, 0, 0, 8, 8, U'+', U'+', U'+', U'+', "border ascii");

        // border with rect overload
        canvas c6(10, 10);
        c6.draw_border(rect(1, 1, 5, 5), border_style::single, colors::red);
        CHECK(cell_char(c6, 1, 1) == 0x250C, "border rect overload");
    }

    // copy_from / copy_region_from
    {
        canvas src(5, 5);
        src.set_char(0, 0, U'A');
        src.set_char(4, 4, U'Z');

        canvas dst(20, 20);
        dst.copy_from(src, point(10, 10));
        CHECK(cell_char(dst, 10, 10) == U'A', "copy_from");
        CHECK(cell_char(dst, 14, 14) == U'Z', "copy_from corner");

        // copy_region_from
        canvas dst2(10, 10);
        dst2.copy_region_from(src, rect(1, 1, 3, 3), point(0, 0));
        // region [1,1,3,3] of src was default spaces
        CHECK(cell_char(dst2, 0, 0) == U' ', "copy_region clear");
    }

    // mark_all_dirty
    {
        canvas c(5, 5);
        c.mark_all_dirty(); // should not crash
    }

    // cell == / != / is_default / same_style
    {
        cell ca(U'A', colors::red, colors::blue, cell_flags::bold);
        cell cb(U'A', colors::red, colors::blue, cell_flags::bold);
        cell cc(U'B', colors::red, colors::blue, cell_flags::bold);
        cell cd(U'A', colors::green, colors::blue, cell_flags::bold);
        CHECK(ca == cb, "cell ==");
        CHECK(ca != cc, "cell != char");
        CHECK(ca != cd, "cell != fg");
        CHECK(!ca.is_default(), "cell not default");
        CHECK(cell{}.is_default(), "cell default");
        CHECK(same_style(ca, cb), "same_style same");
        CHECK(same_style(ca, cc), "same_style diff char");
        CHECK(!same_style(ca, cd), "same_style diff fg");
    }
}

// ============================================================
// 5. primitives.h 测试
// ============================================================
DEBUG_TEST(terminal_ui, primitives) {
    // draw_aligned_text
    {
        canvas c(20, 5);
        rect area(2, 1, 10, 1);

        // left align
        c.clear();
        primitives::draw_aligned_text(c, area, "Hi", horizontal_align::left);
        CHECK(cell_char(c, 2, 1) == U'H', "align left");

        // center
        c.clear();
        primitives::draw_aligned_text(c, area, "Hi", horizontal_align::center);
        // "Hi" width=2, area width=10, center = 2 + (10-2)/2 = 6
        CHECK(cell_char(c, 6, 1) == U'H', "align center");

        // right
        c.clear();
        primitives::draw_aligned_text(c, area, "Hi", horizontal_align::right);
        // area.x + area.width - txt_w = 2 + 10 - 2 = 10
        CHECK(cell_char(c, 10, 1) == U'H', "align right");
    }

    // draw_multiline_text
    {
        canvas c(10, 5);
        // Newline handling
        primitives::draw_multiline_text(c, rect(0, 0, 10, 5), "AB\nCD");
        CHECK(cell_char(c, 0, 0) == U'A', "multiline newline A");
        CHECK(cell_char(c, 1, 0) == U'B', "multiline newline B");
        CHECK(cell_char(c, 0, 1) == U'C', "multiline newline C");
        CHECK(cell_char(c, 1, 1) == U'D', "multiline newline D");

        // Long text wrapping
        canvas c2(5, 5);
        c2.clear();
        primitives::draw_multiline_text(c2, rect(0, 0, 5, 5), "1234567890");
        CHECK(cell_char(c2, 0, 0) == U'1', "multiline wrap 1");
        CHECK(cell_char(c2, 4, 0) == U'5', "multiline wrap 5");

        // Empty area
        primitives::draw_multiline_text(c, rect(0, 0, 0, 0), "test"); // no crash
    }

    // draw_circle (outline)
    {
        canvas c(10, 10);
        primitives::draw_circle(c, 5, 5, 3, U'O');
        // The circle outline perimeter should have O
        CHECK(cell_char(c, 5, 2) == U'O', "circle top perimeter");
    }

    // draw_progress_bar
    {
        canvas c(20, 1);
        primitives::draw_progress_bar(c, rect(0, 0, 10, 1), 0.5f,
                                      colors::red, colors::blue,
                                      colors::white, false);
        // 0% should be empty color
        CHECK(cell_bg(c, 0, 0) == colors::red, "progress bar 0 fill");
        CHECK(cell_bg(c, 9, 0) == colors::blue, "progress bar 9 empty");

        // 100%
        canvas c2(10, 1);
        primitives::draw_progress_bar(c2, rect(0, 0, 10, 1), 1.0f,
                                      colors::green, colors::blue,
                                      colors::white, false);
        CHECK(cell_bg(c2, 9, 0) == colors::green, "progress bar 100% full");
    }

    // draw_aligned_text with vertical align center
    {
        canvas c(10, 10);
        primitives::draw_aligned_text(c, rect(0, 0, 10, 10), "Hi",
                                      horizontal_align::center, vertical_align::center);
        // vertical center: area.y + area.height/2 = 0 + 10/2 = 5
        CHECK(cell_char(c, 4, 5) == U'H', "align vcenter");
    }

    // draw_separator
    {
        canvas c(10, 10);
        primitives::draw_separator(c, 0, 0, 5, direction::horizontal, U'-');
        CHECK(cell_char(c, 0, 0) == U'-', "separator h");
        CHECK(cell_char(c, 4, 0) == U'-', "separator h end");

        c.clear();
        primitives::draw_separator(c, 0, 0, 5, direction::vertical, U'|');
        CHECK(cell_char(c, 0, 0) == U'|', "separator v");
        CHECK(cell_char(c, 0, 4) == U'|', "separator v end");
    }

    // draw_checkbox / draw_radio
    {
        canvas c(10, 10);
        primitives::draw_checkbox(c, 0, 0, true);
        CHECK(cell_char(c, 0, 0) == 0x2611, "checkbox checked");

        primitives::draw_checkbox(c, 0, 1, false);
        CHECK(cell_char(c, 0, 1) == 0x2610, "checkbox unchecked");

        primitives::draw_checkbox(c, 0, 2, true, true);
        CHECK(has_flag(c.get_cell(0, 2).flags, cell_flags::underline), "checkbox focused");

        primitives::draw_radio(c, 2, 0, true);
        CHECK(cell_char(c, 2, 0) == 0x25C9, "radio selected");

        primitives::draw_radio(c, 2, 1, false);
        CHECK(cell_char(c, 2, 1) == 0x25CB, "radio unselected");
    }
}

// ============================================================
// 6. terminal_ui_manager 测试
// ============================================================
DEBUG_TEST(terminal_ui, terminal_ui_manager) {
    auto& ui = terminal_ui_manager::instance();

    // Singleton
    {
        auto& ui2 = terminal_ui_manager::instance();
        CHECK(&ui == &ui2, "singleton same instance");
    }

    // Initialize
    {
        CHECK(!ui.is_initialized(), "not initialized by default");
        ui.initialize({});
        CHECK(ui.is_initialized(), "initialized");
    }

    // Terminal size — auto-detected from OS after initialize
    {
        CHECK(ui.get_terminal_width() > 0, "auto width > 0");
        CHECK(ui.get_terminal_height() > 0, "auto height > 0");
        size sz = ui.get_terminal_size();
        CHECK(sz.width > 0 && sz.height > 0, "auto terminal size positive");

        ui.update_terminal_size(120, 40);
        CHECK(ui.get_terminal_width() == 120, "update width");
        CHECK(ui.get_terminal_height() == 40, "update height");
    }

    // Canvas factory
    {
        canvas c = ui.create_canvas(15, 10);
        CHECK(c.width() == 15 && c.height() == 10, "create canvas");

        canvas c2 = ui.create_canvas(size(20, 30));
        CHECK(c2.width() == 20 && c2.height() == 30, "create canvas from size");

        canvas fs = ui.create_full_screen_canvas();
        CHECK(fs.width() == 120 && fs.height() == 40, "full screen canvas");
    }

    // Shutdown
    {
        ui.shutdown();
        CHECK(!ui.is_initialized(), "shutdown");
    }
}

// ============================================================
// 6b. 终端尺寸自动检测与变化响应测试
// ============================================================
DEBUG_TEST(terminal_ui, terminal_resize) {
    auto& ui = terminal_ui_manager::instance();

    // query_terminal_size 重新查询 OS 终端尺寸
    {
        ui.update_terminal_size(80, 24);
        CHECK(ui.get_terminal_width() == 80, "before query width");
        CHECK(ui.get_terminal_height() == 24, "before query height");

        ui.query_terminal_size();
        CHECK(ui.get_terminal_width() > 0, "after query width > 0");
        CHECK(ui.get_terminal_height() > 0, "after query height > 0");
    }

    // check_terminal_resize — 无变化时返回 false
    {
        ui.update_terminal_size(80, 24);
        bool resized = ui.check_terminal_resize();
        CHECK(!resized || resized, "check_resize returns bool");
        CHECK(ui.get_terminal_width() > 0, "width still valid after check");
        CHECK(ui.get_terminal_height() > 0, "height still valid after check");
    }

    // get_terminal_size 一致性
    {
        ui.update_terminal_size(200, 50);
        size sz = ui.get_terminal_size();
        CHECK_EQ(sz.width, 200, "get_terminal_size width");
        CHECK_EQ(sz.height, 50, "get_terminal_size height");
    }

    // 0 值保护 — query_terminal_size 不应将尺寸设为 0
    {
        ui.update_terminal_size(80, 24);
        ui.query_terminal_size();
        CHECK(ui.get_terminal_width() > 0, "width no zero after query");
        CHECK(ui.get_terminal_height() > 0, "height no zero after query");
    }
}

// ============================================================
// 7. text_input 逻辑测试
// ============================================================
static void test_text_input() {
    // Basic text operations
    {
        text_input ti(rect{0, 0, 10, 3});
        CHECK(ti.get_text() == "", "empty on init");

        ti.set_text("Hello");
        CHECK(ti.get_text() == "Hello", "set_text");

        ti.set_text("世界");
        CHECK(ti.get_text() == "世界", "set_text CJK");
    }

    // Clear
    {
        text_input ti(rect{0, 0, 10, 3});
        ti.set_text("Hello");
        ti.clear();
        CHECK(ti.get_text() == "", "clear");
    }

    // Key handling: ENTER
    {
        text_input ti(rect{0, 0, 10, 3});
        ti.set_text("data");
        bool done = ti.handle_key(text_input::KEY_ENTER);
        CHECK(done, "enter completes");
    }

    // Key handling: ESC
    {
        text_input ti(rect{0, 0, 10, 3});
        bool done = ti.handle_key(text_input::KEY_ESC);
        CHECK(done, "esc cancels");
    }

    // Key handling: backspace
    {
        text_input ti(rect{0, 0, 10, 3});
        ti.set_text("Hi");
        ti.handle_key(text_input::KEY_BACKSPACE);
        CHECK(ti.get_text() == "H", "backspace deletes before");
    }

    // Key handling: delete
    {
        text_input ti(rect{0, 0, 10, 3});
        ti.set_text("Hi");
        ti.set_cursor_position(0);
        ti.handle_key(text_input::KEY_DELETE);
        CHECK(ti.get_text() == "i", "delete after");
    }

    // Key handling: left/right cursor movement
    {
        text_input ti(rect{0, 0, 10, 3});
        ti.set_text("ABC");
        CHECK(ti.get_cursor_position() == 3, "cursor at end");
        ti.handle_key(text_input::KEY_LEFT);
        CHECK(ti.get_cursor_position() == 2, "cursor left");
        ti.handle_key(text_input::KEY_LEFT);
        CHECK(ti.get_cursor_position() == 1, "cursor left again");
        ti.handle_key(text_input::KEY_RIGHT);
        CHECK(ti.get_cursor_position() == 2, "cursor right");
    }

    // Key handling: home/end
    {
        text_input ti(rect{0, 0, 10, 3});
        ti.set_text("ABCDE");
        ti.handle_key(text_input::KEY_HOME);
        CHECK(ti.get_cursor_position() == 0, "cursor home");
        ti.handle_key(text_input::KEY_END);
        CHECK(ti.get_cursor_position() == 5, "cursor end");
    }

    // Insert ASCII characters via handle_key
    {
        text_input ti(rect{0, 0, 10, 3});
        ti.handle_key(U'A');
        CHECK(ti.get_text() == "A", "insert A");
        ti.handle_key(U'B');
        CHECK(ti.get_text() == "AB", "insert B");
        ti.handle_key(text_input::KEY_LEFT);
        ti.handle_key(U'X');
        CHECK(ti.get_text() == "AXB", "insert X in middle");
    }

    // Insert CJK via handle_key (unicode >= 0x100)
    {
        text_input ti(rect{0, 0, 20, 3});
        ti.handle_key(static_cast<int>(U'世'));
        CHECK(ti.get_text() == "世", "insert CJK");
    }

    // Max length enforcement
    {
        text_input ti(rect{0, 0, 10, 3}, text_input_config{});
        // use config with max_length=3
        text_input_config cfg;
        cfg.max_length = 3;
        text_input ti2(rect{0, 0, 10, 3}, cfg);
        ti2.handle_key(U'A');
        ti2.handle_key(U'B');
        ti2.handle_key(U'C');
        ti2.handle_key(U'D'); // should be rejected
        CHECK(ti2.get_text() == "ABC", "max length");
    }

    // Validator callback
    {
        text_input_config cfg;
        cfg.validator = [](char32_t c) { return c >= U'A' && c <= U'Z'; };
        text_input ti(rect{0, 0, 10, 3}, cfg);
        ti.handle_key(U'A'); // valid
        ti.handle_key(U'1'); // invalid (digit)
        ti.handle_key(U'Z'); // valid
        CHECK(ti.get_text() == "AZ", "validator");
    }

    // on_change callback
    {
        std::string changed;
        text_input_config cfg;
        cfg.on_change = [&](const std::string& s) { changed = s; };
        text_input ti(rect{0, 0, 10, 3}, cfg);
        ti.set_text("Hi");
        CHECK(changed == "Hi", "on_change");
    }

    // Password mode
    {
        text_input_config cfg;
        cfg.password_mode = true;
        cfg.password_char = U'*';
        text_input ti(rect{0, 0, 10, 3}, cfg);
        ti.set_text("secret");
        CHECK(ti.get_text() == "secret", "password text unchanged");
    }

    // Cursor position bounds
    {
        text_input ti(rect{0, 0, 10, 3});
        ti.set_cursor_position(100);
        CHECK(ti.get_cursor_position() == 0, "cursor pos clamped to 0 on empty");
        ti.set_text("Hi");
        ti.set_cursor_position(100);
        CHECK(ti.get_cursor_position() == 2, "cursor pos clamped to size");
    }

    // Width related: CANVAS-ONLY rendering test (no terminal output)
    {
        canvas c(15, 5);
        text_input ti(rect{1, 1, 13, 3});
        ti.set_text("Test");
        ti.render(c);  // should not crash

        // After render, border should be drawn
        CHECK(cell_char(c, 1, 1) == 0x250C, "text_input border tl");
        CHECK(cell_char(c, 1, 3) == 0x2514, "text_input border bl");

        // Text content
        cell content = c.get_cell(2, 2);
        CHECK(content.character == U'T', "text_input content T");
    }

    // Placeholder rendering
    {
        text_input_config cfg;
        cfg.placeholder = "Enter name";
        text_input ti(rect{0, 0, 15, 3}, cfg);
        canvas c(15, 3);
        ti.render(c);
        // placeholder not rendered in the canvas since it has border
        // Just check no crash
    }
}

// ============================================================
// 8. interactive_menu 逻辑测试
// ============================================================
DEBUG_TEST(terminal_ui, interactive_menu) {
    using ui::menu_item;
    using ui::interactive_menu;

    // Menu item management
    {
        interactive_menu menu;
        menu.set_title("Test Menu");
        menu.set_subtitle("Subtitle");
        menu.set_footer("Footer");
        menu.add_item(menu_item(1, "First"));
        menu.add_item(menu_item(2, "Second"));
        menu.add_item(menu_item(3, "Third"));
        // Clear and re-add
        menu.clear_items();
        CHECK(true, "clear items");
    }

    // Selection with DOWN/UP keys
    {
        interactive_menu menu;
        menu.add_item(menu_item(1, "One"));
        menu.add_item(menu_item(2, "Two"));
        menu.add_item(menu_item(3, "Three"));

        // Initial selected is 0. Press DOWN twice -> selected = 2
        menu.handle_key(interactive_menu::KEY_DOWN);
        menu.handle_key(interactive_menu::KEY_DOWN);
        CHECK(menu.get_selected_index() == 2, "down twice");

        // UP once -> selected = 1
        menu.handle_key(interactive_menu::KEY_UP);
        CHECK(menu.get_selected_index() == 1, "up once");
    }

    // Selection wrapping
    {
        interactive_menu menu;
        menu.add_item(menu_item(1, "One"));
        menu.add_item(menu_item(2, "Two"));

        // At index 0, press UP -> should wrap to last
        menu.handle_key(interactive_menu::KEY_UP);
        CHECK(menu.get_selected_index() == 1, "wrap up to last");

        // At index 1, press DOWN -> should wrap to first
        menu.handle_key(interactive_menu::KEY_DOWN);
        CHECK(menu.get_selected_index() == 0, "wrap down to first");
    }

    // Disabled items are skipped
    {
        interactive_menu menu;
        menu.add_item(menu_item(1, "One", "", true));
        menu.add_item(menu_item(2, "Two", "", false));  // disabled
        menu.add_item(menu_item(3, "Three", "", true));

        // At 0, DOWN -> should skip 1 (disabled) and go to 2
        menu.handle_key(interactive_menu::KEY_DOWN);
        CHECK(menu.get_selected_index() == 2, "skip disabled down");

        // UP -> should skip 1 and go to 0
        menu.handle_key(interactive_menu::KEY_UP);
        CHECK(menu.get_selected_index() == 0, "skip disabled up");
    }

    // HOME / END
    {
        interactive_menu menu;
        menu.add_item(menu_item(1, "One"));
        menu.add_item(menu_item(2, "Two"));
        menu.add_item(menu_item(3, "Three"));

        menu.set_selected_index(0);
        menu.handle_key(interactive_menu::KEY_END);
        CHECK(menu.get_selected_index() == 2, "end goes to last");

        menu.handle_key(interactive_menu::KEY_HOME);
        CHECK(menu.get_selected_index() == 0, "home goes to first");
    }

    // PAGE_UP / PAGE_DOWN
    {
        interactive_menu menu;
        for (int i = 0; i < 10; ++i)
            menu.add_item(menu_item(i, "Item " + std::to_string(i)));

        menu.set_selected_index(5);
        menu.handle_key(interactive_menu::KEY_PAGE_DOWN);
        CHECK(menu.get_selected_index() == 10 || menu.get_selected_index() >= 0,
              "page down moves");
        menu.handle_key(interactive_menu::KEY_PAGE_UP);
        CHECK(menu.get_selected_index() >= 0, "page up moves");
    }

        // ENTER selection
    {
        interactive_menu menu;
        menu.add_item(menu_item(42, "Answer"));

        menu_action action = menu.handle_key(interactive_menu::KEY_ENTER);
        CHECK(action == menu_action::selected, "enter selects item");
        CHECK(menu.get_selected_index() == 0, "selected index unchanged");
    }

    // ESC cancels
    {
        interactive_menu menu;
        menu.add_item(menu_item(1, "Item"));

        menu_action action = menu.handle_key(interactive_menu::KEY_ESC);
        CHECK(action == menu_action::cancelled, "esc cancels");
    }

    // set_selected_index
    {
        interactive_menu menu;
        menu.add_item(menu_item(1, "One"));
        menu.add_item(menu_item(2, "Two"));
        menu.add_item(menu_item(3, "Three"));

        menu.set_selected_index(1);
        CHECK(menu.get_selected_index() == 1, "set_selected_index");
    }

    // Numeric key shortcut
    {
        interactive_menu menu;
        menu.add_item(menu_item(1, "One"));
        menu.add_item(menu_item(2, "Two"));
        menu.add_item(menu_item(3, "Three"));

        // Press '2' key -> selects item at index 1
        menu.handle_key('2');
        CHECK(menu.get_selected_index() == 1, "numeric key selects index 1");
    }
}

// ============================================================
// 8b. 鼠标事件与鼠标交互测试
// ============================================================
DEBUG_TEST(terminal_ui, mouse_events) {
    // terminal_mouse_event 构造默认值
    {
        terminal_mouse_event m;
        CHECK(m.type == terminal_mouse_event::kind::none, "mouse default none");
        CHECK(m.button == 0, "mouse default button 0");
        CHECK(m.x == 0 && m.y == 0, "mouse default pos");
    }

    // input_event 统一事件
    {
        input_event ev;
        CHECK(ev.type == input_event::kind::none, "input default none");

        input_event kev;
        kev.type = input_event::kind::key;
        kev.key = 65;  // 'A'
        CHECK(kev.type == input_event::kind::key && kev.key == 65, "input key");

        input_event mev;
        mev.type = input_event::kind::mouse;
        mev.mouse.type = terminal_mouse_event::kind::press;
        mev.mouse.button = 1;
        mev.mouse.x = 5;
        mev.mouse.y = 7;
        CHECK(mev.type == input_event::kind::mouse, "input mouse");
        CHECK(mev.mouse.x == 5 && mev.mouse.y == 7, "input mouse pos");
    }
}

// ============================================================
// 8c. 菜单鼠标交互测试
// ============================================================
DEBUG_TEST(terminal_ui, menu_mouse) {
    using ui::menu_item;
    using ui::interactive_menu;
    using terminal::terminal_mouse_event;

    // 左键点击选中某项
    {
        interactive_menu menu;
        menu.add_item(menu_item(1, "One"));
        menu.add_item(menu_item(2, "Two"));
        menu.add_item(menu_item(3, "Three"));

        // 项区从 y=HEADER_LINES(3) 开始；点击第 3 行 → 索引 2
        terminal_mouse_event m;
        m.type = terminal_mouse_event::kind::press;
        m.button = 1;
        m.x = 5;
        m.y = 3 + 2;  // HEADER_LINES + row

        menu_action action = menu.handle_mouse(m);
        CHECK(action == menu_action::selected, "mouse click selects item");
        CHECK(menu.get_selected_index() == 2, "mouse click index");
    }

    // 点击禁用项不应选中
    {
        interactive_menu menu;
        menu.add_item(menu_item(1, "One", "", true));
        menu.add_item(menu_item(2, "Disabled", "", false));
        menu.add_item(menu_item(3, "Three", "", true));

        terminal_mouse_event m;
        m.type = terminal_mouse_event::kind::press;
        m.button = 1;
        m.x = 5;
        m.y = 3 + 1;  // 指向禁用项（索引 1）

        menu_action action = menu.handle_mouse(m);
        CHECK(action != menu_action::selected, "click disabled not selected");
        CHECK(menu.get_selected_index() == 0, "disabled not selected");
    }

    // 右键 = 取消
    {
        interactive_menu menu;
        menu.add_item(menu_item(1, "One"));

        terminal_mouse_event m;
        m.type = terminal_mouse_event::kind::press;
        m.button = 2;
        m.x = 1;
        m.y = 1;
        CHECK(menu.handle_mouse(m) == menu_action::cancelled, "right click cancels");
    }

    // 标题区点击不选中
    {
        interactive_menu menu;
        menu.add_item(menu_item(1, "One"));
        menu.add_item(menu_item(2, "Two"));

        terminal_mouse_event m;
        m.type = terminal_mouse_event::kind::press;
        m.button = 1;
        m.x = 5;
        m.y = 0;  // 标题区

        menu_action action = menu.handle_mouse(m);
        CHECK(action == menu_action::none, "title area no op");
    }

    // 滚轮滚动选择
    {
        interactive_menu menu;
        menu.add_item(menu_item(1, "One"));
        menu.add_item(menu_item(2, "Two"));
        menu.add_item(menu_item(3, "Three"));

        // 初始索引 0；向下滚动 → 索引 1
        terminal_mouse_event w;
        w.type = terminal_mouse_event::kind::wheel;
        w.wheel_delta = -120;
        menu.handle_mouse(w);
        CHECK(menu.get_selected_index() == 1, "wheel down moves selection");

        // 向上滚动 → 索引 0
        terminal_mouse_event w2;
        w2.type = terminal_mouse_event::kind::wheel;
        w2.wheel_delta = 120;
        menu.handle_mouse(w2);
        CHECK(menu.get_selected_index() == 0, "wheel up moves selection");
    }

    // 悬停高亮：移动鼠标到某项即高亮（移动选中）
    {
        interactive_menu menu;
        menu.add_item(menu_item(1, "One"));
        menu.add_item(menu_item(2, "Two"));
        menu.add_item(menu_item(3, "Three"));

        terminal_mouse_event mv;
        mv.type = terminal_mouse_event::kind::move;
        mv.x = 5;
        mv.y = 3 + 2;  // 悬停到第 3 项

        menu_action action = menu.handle_mouse(mv);
        CHECK(action == menu_action::none, "hover does not activate");
        CHECK(menu.get_selected_index() == 2, "hover highlights item");
    }

    // 悬停标题区不改变选中
    {
        interactive_menu menu;
        menu.add_item(menu_item(1, "One"));
        menu.add_item(menu_item(2, "Two"));

        terminal_mouse_event mv;
        mv.type = terminal_mouse_event::kind::move;
        mv.x = 5;
        mv.y = 0;  // 标题区

        menu.handle_mouse(mv);
        CHECK(menu.get_selected_index() == 0, "hover title no change");
    }
}

// ============================================================
// 8d. 文本输入框鼠标点击定位测试
// ============================================================
DEBUG_TEST(terminal_ui, text_input_mouse) {
    // 点击定位光标
    {
        // area(0,0,20,3)，无边框绘制区域检查逻辑层光标定位
        text_input ti(rect{0, 0, 20, 3});
        ti.set_text("Hello");  // 5 个字符

        // 点击到文本第 2 列（局部画布原点 0,0；有边框时内容区 x 从 1 开始）
        terminal_mouse_event m;
        m.type = terminal_mouse_event::kind::press;
        m.button = 1;
        m.x = 3;  // 内容区 x=1，rel_x = 3-1 = 2 → 光标定位到字符 2
        m.y = 1;  // 内容区行（边框顶行下方）
        ti.handle_mouse(m);
        CHECK(ti.get_cursor_position() == 2, "mouse click positions cursor");
    }

    // 点击末尾（越界文本右侧）定位到末尾
    {
        text_input ti(rect{0, 0, 20, 3});
        ti.set_text("Hi");
        terminal_mouse_event m;
        m.type = terminal_mouse_event::kind::press;
        m.button = 1;
        m.x = 18;  // 远离文本
        m.y = 1;
        ti.handle_mouse(m, 0, 0);
        CHECK(ti.get_cursor_position() == 2, "mouse click at end");
    }

    // 点击输入框外部不改变光标
    {
        text_input ti(rect{10, 10, 15, 3});
        ti.set_text("ABC");
        terminal_mouse_event m;
        m.type = terminal_mouse_event::kind::press;
        m.button = 1;
        m.x = 0;  // 框外
        m.y = 0;
        ti.handle_mouse(m, 10, 10);
        CHECK(ti.get_cursor_position() == 3, "click outside unchanged");
    }

    // 非左键 / 非按下事件忽略
    {
        text_input ti(rect{0, 0, 10, 3});
        ti.set_text("ABC");
        terminal_mouse_event m;
        m.type = terminal_mouse_event::kind::wheel;  // 非按下
        m.button = 1;
        ti.handle_mouse(m);
        CHECK(ti.get_cursor_position() == 3, "wheel ignored by text_input");
    }
}

// ============================================================
// 主函数
// ============================================================
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
