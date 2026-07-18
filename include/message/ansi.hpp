#pragma once

/**
 * @file ansi.hpp
 * @brief ANSI 转义码定义和颜色支持
 * 
 * 提供完整的 ANSI 转义码常量定义，用于控制台颜色输出和光标控制
 * 支持 16 色、256 色和 RGB True Color 模式
 */

#include <string_view>
#include <string>

namespace ansi {

    // ==================== 可变变量定义====================
    
    // 重置 颜色 == 
    inline std::string reset = "\033[0m";

    // ==================== 基础颜色定义（前景色）====================
    inline constexpr std::string_view black = "\033[30m";
    inline constexpr std::string_view red = "\033[31m";
    inline constexpr std::string_view green = "\033[32m";
    inline constexpr std::string_view yellow = "\033[33m";
    inline constexpr std::string_view blue = "\033[34m";
    inline constexpr std::string_view magenta = "\033[35m";
    inline constexpr std::string_view cyan = "\033[36m";
    inline constexpr std::string_view white = "\033[37m";

    // ==================== 背景色定义 ====================
    
    inline constexpr std::string_view bg_black = "\033[40m";
    inline constexpr std::string_view bg_red = "\033[41m";
    inline constexpr std::string_view bg_green = "\033[42m";
    inline constexpr std::string_view bg_yellow = "\033[43m";
    inline constexpr std::string_view bg_blue = "\033[44m";
    inline constexpr std::string_view bg_magenta = "\033[45m";
    inline constexpr std::string_view bg_cyan = "\033[46m";
    inline constexpr std::string_view bg_white = "\033[47m";

    // ==================== 文本样式 ====================
    
    inline constexpr std::string_view bold = "\033[1m";
    inline constexpr std::string_view dim = "\033[2m";
    inline constexpr std::string_view italic = "\033[3m";
    inline constexpr std::string_view underline = "\033[4m";
    inline constexpr std::string_view blink = "\033[5m";
    inline constexpr std::string_view reverse = "\033[7m";
    inline constexpr std::string_view hidden = "\033[8m";
    inline constexpr std::string_view strikethrough = "\033[9m";

    // ==================== 高亮颜色（前景色）====================
    
    inline constexpr std::string_view bright_black = "\033[90m";
    inline constexpr std::string_view bright_red = "\033[91m";
    inline constexpr std::string_view bright_green = "\033[92m";
    inline constexpr std::string_view bright_yellow = "\033[93m";
    inline constexpr std::string_view bright_blue = "\033[94m";
    inline constexpr std::string_view bright_magenta = "\033[95m";
    inline constexpr std::string_view bright_cyan = "\033[96m";
    inline constexpr std::string_view bright_white = "\033[97m";

    // ==================== 高亮背景色 ====================
    
    inline constexpr std::string_view bg_bright_black = "\033[100m";
    inline constexpr std::string_view bg_bright_red = "\033[101m";
    inline constexpr std::string_view bg_bright_green = "\033[102m";
    inline constexpr std::string_view bg_bright_yellow = "\033[103m";
    inline constexpr std::string_view bg_bright_blue = "\033[104m";
    inline constexpr std::string_view bg_bright_magenta = "\033[105m";
    inline constexpr std::string_view bg_bright_cyan = "\033[106m";
    inline constexpr std::string_view bg_bright_white = "\033[107m";

    // ==================== 光标控制 ====================
    
    inline constexpr std::string_view cursor_hide = "\033[?25l";
    inline constexpr std::string_view cursor_show = "\033[?25h";
    inline constexpr std::string_view cursor_home = "\033[H";
    inline constexpr std::string_view cursor_save = "\033[s";
    inline constexpr std::string_view cursor_restore = "\033[u";
    inline constexpr std::string_view clear_screen = "\033[2J";
    inline constexpr std::string_view clear_line = "\033[K";
    inline constexpr std::string_view clear_line_to_end = "\033[0K";
    inline constexpr std::string_view clear_line_to_begin = "\033[1K";

    // ==================== 256 色模式支持 ====================
    
    [[nodiscard]] inline std::string color_256(unsigned int color_index) {
        if (color_index > 255) {
            color_index = 255;
        }
        return "\033[38;5;" + std::to_string(color_index) + "m";
    }

    [[nodiscard]] inline std::string bg_color_256(unsigned int color_index) {
        if (color_index > 255) {
            color_index = 255;
        }
        return "\033[48;5;" + std::to_string(color_index) + "m";
    }

    // ==================== True Color (RGB) 模式支持 ====================
    
    [[nodiscard]] inline std::string true_color(unsigned char r, unsigned char g, unsigned char b) {
        return "\033[38;2;" + std::to_string(static_cast<int>(r)) + ";" + 
               std::to_string(static_cast<int>(g)) + ";" + 
               std::to_string(static_cast<int>(b)) + "m";
    }

    [[nodiscard]] inline std::string bg_true_color(unsigned char r, unsigned char g, unsigned char b) {
        return "\033[48;2;" + std::to_string(static_cast<int>(r)) + ";" + 
               std::to_string(static_cast<int>(g)) + ";" + 
               std::to_string(static_cast<int>(b)) + "m";
    }

    // ==================== 光标位置控制函数 ====================
    
    [[nodiscard]] inline std::string cursor_position(unsigned int row, unsigned int col) {
        return "\033[" + std::to_string(row) + ";" + std::to_string(col) + "H";
    }

    [[nodiscard]] inline std::string cursor_move(int rows, int cols) {
        std::string result;
        if (rows > 0) {
            result += "\033[" + std::to_string(rows) + "B";
        } else if (rows < 0) {
            result += "\033[" + std::to_string(-rows) + "A";
        }
        if (cols > 0) {
            result += "\033[" + std::to_string(cols) + "C";
        } else if (cols < 0) {
            result += "\033[" + std::to_string(-cols) + "D";
        }
        return result;
    }

    // ==================== 兼容性宏定义（向后兼容）====================
    
    #define RESET       ansi::reset.data()
    #define BLACK       ansi::black.data()
    #define RED         ansi::red.data()
    #define GREEN       ansi::green.data()
    #define YELLOW      ansi::yellow.data()
    #define BLUE        ansi::blue.data()
    #define MAGENTA     ansi::magenta.data()
    #define CYAN        ansi::cyan.data()
    #define WHITE       ansi::white.data()
    #define BOLD        ansi::bold.data()
    
    #define BG_BLACK    ansi::bg_black.data()
    #define BG_RED      ansi::bg_red.data()
    #define BG_GREEN    ansi::bg_green.data()
    #define BG_YELLOW   ansi::bg_yellow.data()
    #define BG_BLUE     ansi::bg_blue.data()
    #define BG_MAGENTA  ansi::bg_magenta.data()
    #define BG_CYAN     ansi::bg_cyan.data()
    #define BG_WHITE    ansi::bg_white.data()

} // namespace ansi
