#pragma once

/**
 * @file ASNI_Escape_code.h
 * @brief ANSI 转义码定义和颜色支持
 * 
 * 提供完整的 ANSI 转义码常量定义，用于控制台颜色输出和光标控制
 * 支持 16 色、256 色和 RGB True Color 模式
 */

#include <string_view>

namespace ansi {

    // ==================== 基础颜色定义（前景色）====================
    
    /**
     * @brief 标准 8 种前景色
     * 使用 constexpr string_view 替代宏定义，提高类型安全性和性能
     */
    inline constexpr std::string_view reset = "\033[0m";      // 重置所有属性
    inline constexpr std::string_view black = "\033[30m";     // 黑色
    inline constexpr std::string_view red = "\033[31m";       // 红色
    inline constexpr std::string_view green = "\033[32m";     // 绿色
    inline constexpr std::string_view yellow = "\033[33m";    // 黄色
    inline constexpr std::string_view blue = "\033[34m";      // 蓝色
    inline constexpr std::string_view magenta = "\033[35m";   // 洋红色
    inline constexpr std::string_view cyan = "\033[36m";      // 青色
    inline constexpr std::string_view white = "\033[37m";     // 白色

    // ==================== 背景色定义 ====================
    
    /**
     * @brief 标准 8 种背景色
     */
    inline constexpr std::string_view bg_black = "\033[40m";    // 黑色背景
    inline constexpr std::string_view bg_red = "\033[41m";      // 红色背景
    inline constexpr std::string_view bg_green = "\033[42m";    // 绿色背景
    inline constexpr std::string_view bg_yellow = "\033[43m";   // 黄色背景
    inline constexpr std::string_view bg_blue = "\033[44m";     // 蓝色背景
    inline constexpr std::string_view bg_magenta = "\033[45m";  // 洋红色背景
    inline constexpr std::string_view bg_cyan = "\033[46m";     // 青色背景
    inline constexpr std::string_view bg_white = "\033[47m";    // 白色背景

    // ==================== 文本样式 ====================
    
    /**
     * @brief 文本样式控制
     */
    inline constexpr std::string_view bold = "\033[1m";          // 粗体
    inline constexpr std::string_view dim = "\033[2m";           // 淡色
    inline constexpr std::string_view italic = "\033[3m";        // 斜体
    inline constexpr std::string_view underline = "\033[4m";     // 下划线
    inline constexpr std::string_view blink = "\033[5m";         // 闪烁
    inline constexpr std::string_view reverse = "\033[7m";       // 反色
    inline constexpr std::string_view hidden = "\033[8m";        // 隐藏
    inline constexpr std::string_view strikethrough = "\033[9m"; // 删除线

    // ==================== 高亮颜色（前景色）====================
    
    /**
     * @brief 高亮前景色（Bright Colors）
     */
    inline constexpr std::string_view bright_black = "\033[90m";   // 亮黑色（灰色）
    inline constexpr std::string_view bright_red = "\033[91m";     // 亮红色
    inline constexpr std::string_view bright_green = "\033[92m";   // 亮绿色
    inline constexpr std::string_view bright_yellow = "\033[93m";  // 亮黄色
    inline constexpr std::string_view bright_blue = "\033[94m";    // 亮蓝色
    inline constexpr std::string_view bright_magenta = "\033[95m"; // 亮洋红色
    inline constexpr std::string_view bright_cyan = "\033[96m";    // 亮青色
    inline constexpr std::string_view bright_white = "\033[97m";   // 亮白色

    // ==================== 高亮背景色 ====================
    
    /**
     * @brief 高亮背景色（Bright Background Colors）
     */
    inline constexpr std::string_view bg_bright_black = "\033[100m";   // 亮黑色背景
    inline constexpr std::string_view bg_bright_red = "\033[101m";     // 亮红色背景
    inline constexpr std::string_view bg_bright_green = "\033[102m";   // 亮绿色背景
    inline constexpr std::string_view bg_bright_yellow = "\033[103m";  // 亮黄色背景
    inline constexpr std::string_view bg_bright_blue = "\033[104m";    // 亮蓝色背景
    inline constexpr std::string_view bg_bright_magenta = "\033[105m"; // 亮洋红色背景
    inline constexpr std::string_view bg_bright_cyan = "\033[106m";    // 亮青色背景
    inline constexpr std::string_view bg_bright_white = "\033[107m";   // 亮白色背景

    // ==================== 光标控制 ====================
    
    /**
     * @brief 光标移动控制序列
     */
    inline constexpr std::string_view cursor_hide = "\033[?25l";       // 隐藏光标
    inline constexpr std::string_view cursor_show = "\033[?25h";       // 显示光标
    inline constexpr std::string_view cursor_home = "\033[H";          // 光标回到左上角
    inline constexpr std::string_view cursor_save = "\033[s";          // 保存光标位置
    inline constexpr std::string_view cursor_restore = "\033[u";       // 恢复光标位置
    inline constexpr std::string_view clear_screen = "\033[2J";        // 清屏
    inline constexpr std::string_view clear_line = "\033[K";           // 清除当前行
    inline constexpr std::string_view clear_line_to_end = "\033[0K";   // 清除到行尾
    inline constexpr std::string_view clear_line_to_begin = "\033[1K"; // 清除到行首

    // ==================== 256 色模式支持 ====================
    
    /**
     * @brief 生成 256 色模式的前景色的 ANSI 转义序列
     * @param color_index 颜色索引 (0-255)
     * @return 格式化的 ANSI 转义序列字符串
     */
    [[nodiscard]] inline std::string color_256(unsigned int color_index) {
        if (color_index > 255) {
            color_index = 255;
        }
        return "\033[38;5;" + std::to_string(color_index) + "m";
    }

    /**
     * @brief 生成 256 色模式的背景色的 ANSI 转义序列
     * @param color_index 颜色索引 (0-255)
     * @return 格式化的 ANSI 转义序列字符串
     */
    [[nodiscard]] inline std::string bg_color_256(unsigned int color_index) {
        if (color_index > 255) {
            color_index = 255;
        }
        return "\033[48;5;" + std::to_string(color_index) + "m";
    }

    // ==================== True Color (RGB) 模式支持 ====================
    
    /**
     * @brief 生成 True Color 模式的前景色的 ANSI 转义序列
     * @param r 红色分量 (0-255)
     * @param g 绿色分量 (0-255)
     * @param b 蓝色分量 (0-255)
     * @return 格式化的 ANSI 转义序列字符串
     */
    [[nodiscard]] inline std::string true_color(unsigned char r, unsigned char g, unsigned char b) {
        return "\033[38;2;" + std::to_string(static_cast<int>(r)) + ";" + 
               std::to_string(static_cast<int>(g)) + ";" + 
               std::to_string(static_cast<int>(b)) + "m";
    }

    /**
     * @brief 生成 True Color 模式的背景色的 ANSI 转义序列
     * @param r 红色分量 (0-255)
     * @param g 绿色分量 (0-255)
     * @param b 蓝色分量 (0-255)
     * @return 格式化的 ANSI 转义序列字符串
     */
    [[nodiscard]] inline std::string bg_true_color(unsigned char r, unsigned char g, unsigned char b) {
        return "\033[48;2;" + std::to_string(static_cast<int>(r)) + ";" + 
               std::to_string(static_cast<int>(g)) + ";" + 
               std::to_string(static_cast<int>(b)) + "m";
    }

    // ==================== 光标位置控制函数 ====================
    
    /**
     * @brief 生成设置光标位置的 ANSI 转义序列
     * @param row 行号（从 1 开始）
     * @param col 列号（从 1 开始）
     * @return 格式化的 ANSI 转义序列字符串
     */
    [[nodiscard]] inline std::string cursor_position(unsigned int row, unsigned int col) {
        return "\033[" + std::to_string(row) + ";" + std::to_string(col) + "H";
    }

    /**
     * @brief 生成移动光标位置的 ANSI 转义序列（相对移动）
     * @param rows 行数（正数向下，负数向上）
     * @param cols 列数（正数向右，负数向左）
     * @return 格式化的 ANSI 转义序列字符串
     */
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
    
    /**
     * @brief 向后兼容的宏定义
     * 保留旧的宏名称以便旧代码能够继续编译
     */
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
