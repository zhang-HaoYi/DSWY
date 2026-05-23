#pragma once

/**
 * @file color.h
 * @brief 终端颜色系统
 * 
 * 基于 message 模块的 ASNI_Escape_code 实现颜色管理
 * 支持16色、256色和RGB真彩色模式
 */

#include "../../message/ASNI_Escape_code.h"
#include "types.h"
#include <cstdint>
#include <string>
#include <string_view>

namespace ui {
namespace terminal {

/**
 * @brief 标准颜色枚举（16色）
 */
enum class color : uint8_t {
    black = 0,
    red,
    green,
    yellow,
    blue,
    magenta,
    cyan,
    white,
    bright_black,
    bright_red,
    bright_green,
    bright_yellow,
    bright_blue,
    bright_magenta,
    bright_cyan,
    bright_white,
    default_color,
    transparent
};

/**
 * @brief RGB颜色结构
 */
struct rgb_color {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;

    constexpr rgb_color() = default;
    constexpr rgb_color(uint8_t r, uint8_t g, uint8_t b) : r(r), g(g), b(b) {}

    constexpr bool operator==(const rgb_color& other) const {
        return r == other.r && g == other.g && b == other.b;
    }

    constexpr bool operator!=(const rgb_color& other) const {
        return !(*this == other);
    }

    static constexpr rgb_color from_hex(uint32_t hex) {
        return rgb_color{
            static_cast<uint8_t>((hex >> 16) & 0xFF),
            static_cast<uint8_t>((hex >> 8) & 0xFF),
            static_cast<uint8_t>(hex & 0xFF)
        };
    }
};

/**
 * @brief 颜色类型标识
 */
enum class color_mode : uint8_t {
    default_mode,
    standard_16,
    color_256,
    true_color
};

/**
 * @brief 终端颜色类
 * 
 * 统一管理前景色和背景色，支持多种颜色模式
 */
class terminal_color {
public:
    constexpr terminal_color() = default;

    constexpr static terminal_color from_standard(color c) {
        terminal_color tc;
        tc.mode_ = color_mode::standard_16;
        tc.standard_color_ = c;
        return tc;
    }

    constexpr static terminal_color from_256(uint8_t index) {
        terminal_color tc;
        tc.mode_ = color_mode::color_256;
        tc.color_index_ = index;
        return tc;
    }

    constexpr static terminal_color from_rgb(uint8_t r, uint8_t g, uint8_t b) {
        terminal_color tc;
        tc.mode_ = color_mode::true_color;
        tc.rgb_ = rgb_color{r, g, b};
        return tc;
    }

    constexpr static terminal_color from_rgb(const rgb_color& rgb) {
        terminal_color tc;
        tc.mode_ = color_mode::true_color;
        tc.rgb_ = rgb;
        return tc;
    }

    constexpr static terminal_color from_hex(uint32_t hex) {
        return from_rgb(rgb_color::from_hex(hex));
    }

    constexpr static terminal_color default_color() {
        terminal_color tc;
        tc.mode_ = color_mode::default_mode;
        return tc;
    }

    constexpr static terminal_color transparent() {
        terminal_color tc;
        tc.mode_ = color_mode::default_mode;
        tc.is_transparent_ = true;
        return tc;
    }

    [[nodiscard]] std::string to_foreground_ansi() const {
        switch (mode_) {
            case color_mode::default_mode:
                return std::string(ansi::reset);
            case color_mode::standard_16:
                return standard_to_foreground_ansi();
            case color_mode::color_256:
                return ansi::color_256(color_index_);
            case color_mode::true_color:
                return ansi::true_color(rgb_.r, rgb_.g, rgb_.b);
        }
        return std::string(ansi::reset);
    }

    [[nodiscard]] std::string to_background_ansi() const {
        switch (mode_) {
            case color_mode::default_mode:
                return std::string(ansi::reset);
            case color_mode::standard_16:
                return standard_to_background_ansi();
            case color_mode::color_256:
                return ansi::bg_color_256(color_index_);
            case color_mode::true_color:
                return ansi::bg_true_color(rgb_.r, rgb_.g, rgb_.b);
        }
        return std::string(ansi::reset);
    }

    [[nodiscard]] constexpr color_mode mode() const { return mode_; }
    [[nodiscard]] constexpr bool is_transparent() const { return is_transparent_; }
    [[nodiscard]] constexpr color standard_color() const { return standard_color_; }
    [[nodiscard]] constexpr uint8_t color_index() const { return color_index_; }
    [[nodiscard]] constexpr rgb_color rgb() const { return rgb_; }

    constexpr bool operator==(const terminal_color& other) const {
        if (mode_ != other.mode_) return false;
        switch (mode_) {
            case color_mode::default_mode:
                return true;
            case color_mode::standard_16:
                return standard_color_ == other.standard_color_;
            case color_mode::color_256:
                return color_index_ == other.color_index_;
            case color_mode::true_color:
                return rgb_ == other.rgb_;
        }
        return false;
    }

private:
    color_mode mode_ = color_mode::default_mode;
    color standard_color_ = color::default_color;
    uint8_t color_index_ = 0;
    rgb_color rgb_;
    bool is_transparent_ = false;

    [[nodiscard]] std::string standard_to_foreground_ansi() const {
        switch (standard_color_) {
            case color::black: return std::string(ansi::black);
            case color::red: return std::string(ansi::red);
            case color::green: return std::string(ansi::green);
            case color::yellow: return std::string(ansi::yellow);
            case color::blue: return std::string(ansi::blue);
            case color::magenta: return std::string(ansi::magenta);
            case color::cyan: return std::string(ansi::cyan);
            case color::white: return std::string(ansi::white);
            case color::bright_black: return std::string(ansi::bright_black);
            case color::bright_red: return std::string(ansi::bright_red);
            case color::bright_green: return std::string(ansi::bright_green);
            case color::bright_yellow: return std::string(ansi::bright_yellow);
            case color::bright_blue: return std::string(ansi::bright_blue);
            case color::bright_magenta: return std::string(ansi::bright_magenta);
            case color::bright_cyan: return std::string(ansi::bright_cyan);
            case color::bright_white: return std::string(ansi::bright_white);
            default: return std::string(ansi::reset);
        }
    }

    [[nodiscard]] std::string standard_to_background_ansi() const {
        switch (standard_color_) {
            case color::black: return std::string(ansi::bg_black);
            case color::red: return std::string(ansi::bg_red);
            case color::green: return std::string(ansi::bg_green);
            case color::yellow: return std::string(ansi::bg_yellow);
            case color::blue: return std::string(ansi::bg_blue);
            case color::magenta: return std::string(ansi::bg_magenta);
            case color::cyan: return std::string(ansi::bg_cyan);
            case color::white: return std::string(ansi::bg_white);
            case color::bright_black: return std::string(ansi::bg_bright_black);
            case color::bright_red: return std::string(ansi::bg_bright_red);
            case color::bright_green: return std::string(ansi::bg_bright_green);
            case color::bright_yellow: return std::string(ansi::bg_bright_yellow);
            case color::bright_blue: return std::string(ansi::bg_bright_blue);
            case color::bright_magenta: return std::string(ansi::bg_bright_magenta);
            case color::bright_cyan: return std::string(ansi::bg_bright_cyan);
            case color::bright_white: return std::string(ansi::bg_bright_white);
            default: return std::string(ansi::reset);
        }
    }
};

namespace colors {
    constexpr auto black = terminal_color::from_standard(color::black);
    constexpr auto red = terminal_color::from_standard(color::red);
    constexpr auto green = terminal_color::from_standard(color::green);
    constexpr auto yellow = terminal_color::from_standard(color::yellow);
    constexpr auto blue = terminal_color::from_standard(color::blue);
    constexpr auto magenta = terminal_color::from_standard(color::magenta);
    constexpr auto cyan = terminal_color::from_standard(color::cyan);
    constexpr auto white = terminal_color::from_standard(color::white);
    constexpr auto bright_black = terminal_color::from_standard(color::bright_black);
    constexpr auto bright_red = terminal_color::from_standard(color::bright_red);
    constexpr auto bright_green = terminal_color::from_standard(color::bright_green);
    constexpr auto bright_yellow = terminal_color::from_standard(color::bright_yellow);
    constexpr auto bright_blue = terminal_color::from_standard(color::bright_blue);
    constexpr auto bright_magenta = terminal_color::from_standard(color::bright_magenta);
    constexpr auto bright_cyan = terminal_color::from_standard(color::bright_cyan);
    constexpr auto bright_white = terminal_color::from_standard(color::bright_white);
    constexpr auto default_col = terminal_color::default_color();
    constexpr auto default_color = terminal_color::default_color();
    constexpr auto transparent = terminal_color::transparent();

    constexpr auto dark_gray = bright_black;
    constexpr auto gray = bright_black;
    constexpr auto light_gray = terminal_color::from_256(252);

    constexpr auto orange = terminal_color::from_rgb(255, 165, 0);
    constexpr auto pink = terminal_color::from_rgb(255, 192, 203);
    constexpr auto purple = terminal_color::from_rgb(128, 0, 128);
    constexpr auto brown = terminal_color::from_rgb(139, 69, 19);
    constexpr auto lime = terminal_color::from_rgb(0, 255, 0);
    constexpr auto aqua = terminal_color::from_rgb(0, 255, 255);
    constexpr auto navy = terminal_color::from_rgb(0, 0, 128);
    constexpr auto teal = terminal_color::from_rgb(0, 128, 128);
    constexpr auto maroon = terminal_color::from_rgb(128, 0, 0);
    constexpr auto olive = terminal_color::from_rgb(128, 128, 0);
    constexpr auto silver = terminal_color::from_rgb(192, 192, 192);
    constexpr auto fuchsia = terminal_color::from_rgb(255, 0, 255);

    namespace opencode {
        constexpr auto bg = terminal_color::from_256(235);
        constexpr auto fg = terminal_color::from_256(253);
        constexpr auto accent = terminal_color::from_256(215);
        constexpr auto success = terminal_color::from_256(150);
        constexpr auto warning = terminal_color::from_256(216);
        constexpr auto error = terminal_color::from_256(210);
        constexpr auto info = terminal_color::from_256(117);
        constexpr auto dim = terminal_color::from_256(246);
        constexpr auto border = terminal_color::from_256(60);
        constexpr auto input_bg = terminal_color::from_256(237);
    }
}

/**
 * @brief 样式转义序列生成
 */
struct style_escape {
    [[nodiscard]] static std::string bold() { return std::string(ansi::bold); }
    [[nodiscard]] static std::string dim() { return std::string(ansi::dim); }
    [[nodiscard]] static std::string italic() { return std::string(ansi::italic); }
    [[nodiscard]] static std::string underline() { return std::string(ansi::underline); }
    [[nodiscard]] static std::string blink() { return std::string(ansi::blink); }
    [[nodiscard]] static std::string reverse() { return std::string(ansi::reverse); }
    [[nodiscard]] static std::string hidden() { return std::string(ansi::hidden); }
    [[nodiscard]] static std::string strikethrough() { return std::string(ansi::strikethrough); }
    [[nodiscard]] static std::string reset() { return std::string(ansi::reset); }

    [[nodiscard]] static std::string from_flags(cell_flags flags) {
        std::string result;
        if (has_flag(flags, cell_flags::bold)) result += ansi::bold;
        if (has_flag(flags, cell_flags::dim)) result += ansi::dim;
        if (has_flag(flags, cell_flags::italic)) result += ansi::italic;
        if (has_flag(flags, cell_flags::underline)) result += ansi::underline;
        if (has_flag(flags, cell_flags::blink)) result += ansi::blink;
        if (has_flag(flags, cell_flags::reverse)) result += ansi::reverse;
        if (has_flag(flags, cell_flags::hidden)) result += ansi::hidden;
        if (has_flag(flags, cell_flags::strikethrough)) result += ansi::strikethrough;
        return result;
    }
};

}
}
