#pragma once

/**
 * @file types.h
 * @brief 终端UI库基础类型定义
 * 
 * 定义画布坐标、尺寸、矩形等基础数据结构
 */

#include <cstdint>
#include <string>
#include <string_view>
#include <algorithm>

namespace ui {
namespace terminal {

/**
 * @brief 二维坐标点
 */
struct point {
    int x = 0;
    int y = 0;

    constexpr point() = default;
    constexpr point(int x, int y) : x(x), y(y) {}

    constexpr point operator+(const point& other) const {
        return point{x + other.x, y + other.y};
    }

    constexpr point operator-(const point& other) const {
        return point{x - other.x, y - other.y};
    }

    constexpr point& operator+=(const point& other) {
        x += other.x;
        y += other.y;
        return *this;
    }

    constexpr point& operator-=(const point& other) {
        x -= other.x;
        y -= other.y;
        return *this;
    }

    constexpr bool operator==(const point& other) const {
        return x == other.x && y == other.y;
    }

    constexpr bool operator!=(const point& other) const {
        return !(*this == other);
    }
};

/**
 * @brief 尺寸结构
 */
struct size {
    int width = 0;
    int height = 0;

    constexpr size() = default;
    constexpr size(int w, int h) : width(w), height(h) {}

    constexpr bool is_empty() const {
        return width <= 0 || height <= 0;
    }

    constexpr int area() const {
        return width * height;
    }

    constexpr bool operator==(const size& other) const {
        return width == other.width && height == other.height;
    }

    constexpr bool operator!=(const size& other) const {
        return !(*this == other);
    }
};

/**
 * @brief 矩形区域
 */
struct rect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;

    constexpr rect() = default;
    constexpr rect(int x, int y, int w, int h) : x(x), y(y), width(w), height(h) {}
    constexpr rect(const point& pos, const terminal::size& sz) 
        : x(pos.x), y(pos.y), width(sz.width), height(sz.height) {}

    constexpr point position() const { return point{x, y}; }
    constexpr terminal::size dimensions() const { return terminal::size{width, height}; }
    
    constexpr int left() const { return x; }
    constexpr int top() const { return y; }
    constexpr int right() const { return x + width - 1; }
    constexpr int bottom() const { return y + height - 1; }

    constexpr bool is_empty() const {
        return width <= 0 || height <= 0;
    }

    constexpr bool contains(const point& p) const {
        return p.x >= x && p.x < x + width && p.y >= y && p.y < y + height;
    }

    constexpr bool contains(int px, int py) const {
        return contains(point{px, py});
    }

    constexpr bool intersects(const rect& other) const {
        return !(other.x >= x + width || other.x + other.width <= x ||
                 other.y >= y + height || other.y + other.height <= y);
    }

    constexpr rect intersected(const rect& other) const {
        if (!intersects(other)) return rect{};
        int nx = (std::max)(x, other.x);
        int ny = (std::max)(y, other.y);
        int nw = (std::min)(x + width, other.x + other.width) - nx;
        int nh = (std::min)(y + height, other.y + other.height) - ny;
        return rect{nx, ny, nw, nh};
    }

    constexpr rect translated(int dx, int dy) const {
        return rect{x + dx, y + dy, width, height};
    }

    constexpr rect operator+(const point& offset) const {
        return translated(offset.x, offset.y);
    }

    constexpr bool operator==(const rect& other) const {
        return x == other.x && y == other.y && 
               width == other.width && height == other.height;
    }

    constexpr bool operator!=(const rect& other) const {
        return !(*this == other);
    }
};

/**
 * @brief 单元格属性标志
 */
enum class cell_flags : uint8_t {
    none = 0,
    bold = 1 << 0,
    dim = 1 << 1,
    italic = 1 << 2,
    underline = 1 << 3,
    blink = 1 << 4,
    reverse = 1 << 5,
    hidden = 1 << 6,
    strikethrough = 1 << 7
};

constexpr cell_flags operator|(cell_flags a, cell_flags b) {
    return static_cast<cell_flags>(static_cast<uint8_t>(a) | static_cast<uint8_t>(b));
}

constexpr cell_flags operator&(cell_flags a, cell_flags b) {
    return static_cast<cell_flags>(static_cast<uint8_t>(a) & static_cast<uint8_t>(b));
}

constexpr cell_flags operator~(cell_flags a) {
    return static_cast<cell_flags>(~static_cast<uint8_t>(a));
}

constexpr bool has_flag(cell_flags flags, cell_flags flag) {
    return (static_cast<uint8_t>(flags) & static_cast<uint8_t>(flag)) != 0;
}

/**
 * @brief 水平对齐方式
 */
enum class horizontal_align {
    left,
    center,
    right
};

/**
 * @brief 垂直对齐方式
 */
enum class vertical_align {
    top,
    center,
    bottom
};

/**
 * @brief 边框样式
 */
enum class border_style {
    none,
    single,
    double_line,
    rounded,
    thick,
    ascii
};

/**
 * @brief 线条方向
 */
enum class direction {
    horizontal,
    vertical
};

/**
 * @brief 填充模式
 */
enum class fill_mode {
    outline,
    filled
};

/**
 * @brief 文本宽度计算工具
 * 
 * 用于计算中英文混合文本的显示宽度
 * 中文字符（CJK字符）通常占用2个终端单元格宽度
 * 英文字符和ASCII字符占用1个终端单元格宽度
 */
namespace text_width {

/**
 * @brief 判断字符是否为宽字符（CJK字符等）
 * @param c Unicode码点
 * @return true 如果是宽字符，占用2个单元格宽度
 */
inline bool is_wide_char(char32_t c) {
    if (c < 0x1100) return false;
    
    if (c >= 0x1100 && c <= 0x115F) return true;
    if (c >= 0x2329 && c <= 0x232A) return true;
    if (c >= 0x2E80 && c <= 0x303E) return true;
    if (c >= 0x3040 && c <= 0xA4CF) return true;
    if (c >= 0xAC00 && c <= 0xD7A3) return true;
    if (c >= 0xF900 && c <= 0xFAFF) return true;
    if (c >= 0xFE10 && c <= 0xFE1F) return true;
    if (c >= 0xFE30 && c <= 0xFE6F) return true;
    if (c >= 0xFF00 && c <= 0xFF60) return true;
    if (c >= 0xFFE0 && c <= 0xFFE6) return true;
    if (c >= 0x20000 && c <= 0x2FFFD) return true;
    if (c >= 0x30000 && c <= 0x3FFFD) return true;
    
    return false;
}

/**
 * @brief 获取字符的显示宽度
 * @param c Unicode码点
 * @return 字符占用的单元格宽度（1或2）
 */
inline int char_width(char32_t c) {
    if (c == 0) return 0;
    if (c < 32 || (c >= 0x7F && c < 0xA0)) return 0;
    if (is_wide_char(c)) return 2;
    return 1;
}

/**
 * @brief 计算UTF-8字符串的显示宽度
 * @param text UTF-8编码的字符串
 * @return 字符串的总显示宽度
 */
inline int calculate_width(std::string_view text) {
    int width = 0;
    size_t i = 0;
    
    while (i < text.length()) {
        char32_t codepoint = 0;
        unsigned char c = static_cast<unsigned char>(text[i]);
        
        if (c < 0x80) {
            codepoint = c;
            i += 1;
        } else if ((c & 0xE0) == 0xC0) {
            if (i + 1 < text.length()) {
                codepoint = (static_cast<char32_t>(c & 0x1F) << 6) |
                           (static_cast<char32_t>(text[i + 1]) & 0x3F);
                i += 2;
            } else {
                i += 1;
            }
        } else if ((c & 0xF0) == 0xE0) {
            if (i + 2 < text.length()) {
                codepoint = (static_cast<char32_t>(c & 0x0F) << 12) |
                           (static_cast<char32_t>(text[i + 1] & 0x3F) << 6) |
                           (static_cast<char32_t>(text[i + 2] & 0x3F));
                i += 3;
            } else {
                i += 1;
            }
        } else if ((c & 0xF8) == 0xF0) {
            if (i + 3 < text.length()) {
                codepoint = (static_cast<char32_t>(c & 0x07) << 18) |
                           (static_cast<char32_t>(text[i + 1] & 0x3F) << 12) |
                           (static_cast<char32_t>(text[i + 2] & 0x3F) << 6) |
                           (static_cast<char32_t>(text[i + 3] & 0x3F));
                i += 4;
            } else {
                i += 1;
            }
        } else {
            i += 1;
        }
        
        width += char_width(codepoint);
    }
    
    return width;
}

/**
 * @brief 计算UTF-32字符串的显示宽度
 * @param text UTF-32编码的字符串
 * @return 字符串的总显示宽度
 */
inline int calculate_width(std::u32string_view text) {
    int width = 0;
    for (char32_t c : text) {
        width += char_width(c);
    }
    return width;
}

/**
 * @brief 在指定宽度内截断UTF-8字符串
 * @param text 原始字符串
 * @param max_width 最大显示宽度
 * @return 截断后的字符串
 */
inline std::string truncate_by_width(std::string_view text, int max_width) {
    std::string result;
    int current_width = 0;
    size_t i = 0;
    
    while (i < text.length() && current_width < max_width) {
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
        
        int char_w = char_width(codepoint);
        if (current_width + char_w > max_width) {
            break;
        }
        
        result.append(text.substr(i, char_len));
        current_width += char_w;
        i += char_len;
    }
    
    return result;
}

/**
 * @brief 在指定宽度内截断UTF-32字符串
 * @param text 原始字符串
 * @param max_width 最大显示宽度
 * @return 截断后的字符串
 */
inline std::u32string truncate_by_width(std::u32string_view text, int max_width) {
    std::u32string result;
    int current_width = 0;
    
    for (char32_t c : text) {
        int char_w = char_width(c);
        if (current_width + char_w > max_width) {
            break;
        }
        result += c;
        current_width += char_w;
    }
    
    return result;
}

}

}
}
