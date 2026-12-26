#pragma once

/**
 * @file text_utils.h
 * @brief UTF-8/UTF-32 文本宽度计算与转换工具
 *
 * 集中管理所有文本处理逻辑，消除框架中 6 处重复的 UTF-8 解析。
 * 提供统一的 CJK 宽度计算、编码转换、截断功能。
 */

#include "../Widget/text_policy.h"
#include <string>
#include <string_view>

namespace ui {
namespace terminal {
namespace text_utils {

/**
 * @brief 判断 Unicode 码点是否为宽字符（CJK 等双宽度字符）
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
 * @brief 获取 Unicode 码点的终端显示宽度（1 或 2）
 */
inline int char_width(char32_t c) {
    if (c == 0) return 0;
    if (c < 32 || (c >= 0x7F && c < 0xA0)) return 0;
    if (is_wide_char(c)) return 2;
    return 1;
}

/**
 * @brief 将 UTF-8 字符串的第一个字符解码为 Unicode 码点
 * @param text  UTF-8 字符串视图
 * @param i     [in/out] 起始偏移，返回时指向下一个字符
 * @return 解码后的码点（解码失败返回 0）
 */
inline char32_t decode_utf8(std::string_view text, size_t& i) {
    if (i >= text.length()) return 0;

    unsigned char c = static_cast<unsigned char>(text[i]);
    char32_t codepoint = 0;
    size_t char_len = 1;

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

    i += char_len;
    return codepoint;
}

/**
 * @brief 获取 UTF-8 字符串第一个字符的字节长度
 * @return 字节长度（1-4），无效起始字节返回 1
 */
inline size_t utf8_char_length(unsigned char lead) {
    if (lead < 0x80) return 1;
    if ((lead & 0xE0) == 0xC0) return 2;
    if ((lead & 0xF0) == 0xE0) return 3;
    if ((lead & 0xF8) == 0xF0) return 4;
    return 1;
}

/**
 * @brief 计算 UTF-8 字符串的终端显示宽度
 */
inline int string_width(std::string_view text) {
    int width = 0;
    size_t i = 0;
    while (i < text.length()) {
        char32_t cp = decode_utf8(text, i);
        width += char_width(cp);
    }
    return width;
}

/**
 * @brief 计算 UTF-32 字符串的终端显示宽度
 */
inline int string_width(std::u32string_view text) {
    int width = 0;
    for (char32_t c : text)
        width += char_width(c);
    return width;
}

/**
 * @brief 按显示宽度截断 UTF-8 字符串
 */
inline std::string truncate_utf8(std::string_view text, int max_width) {
    std::string result;
    int current_width = 0;
    size_t i = 0;

    while (i < text.length() && current_width < max_width) {
        size_t start = i;
        char32_t cp = decode_utf8(text, i);
        int cw = char_width(cp);
        if (current_width + cw > max_width)
            break;
        result.append(text.substr(start, i - start));
        current_width += cw;
    }
    return result;
}

/**
 * @brief 按显示宽度截断 UTF-32 字符串
 */
inline std::u32string truncate_utf32(std::u32string_view text, int max_width) {
    std::u32string result;
    int current_width = 0;
    for (char32_t c : text) {
        int cw = char_width(c);
        if (current_width + cw > max_width)
            break;
        result += c;
        current_width += cw;
    }
    return result;
}

/**
 * @brief 按显示宽度截断 UTF-8 并追加省略号，保证不切坏多字节字符
 */
inline std::string truncate_utf8_with_ellipsis(
    std::string_view text, int max_width,
    const ui::widget::TextPolicy& policy = ui::widget::TextPolicy{})
{
    const auto width_of = [](const std::string& s) {
        return string_width(s);
    };
    return ui::widget::truncate_with_ellipsis(std::string(text), max_width,
                                              policy, width_of);
}

/**
 * @brief 将 UTF-8 字符串转换为 UTF-32
 */
inline std::u32string to_utf32(std::string_view utf8) {
    std::u32string utf32;
    size_t i = 0;
    while (i < utf8.length()) {
        char32_t cp = decode_utf8(utf8, i);
        utf32 += cp;
    }
    return utf32;
}

/**
 * @brief 将 UTF-32 字符串转换为 UTF-8
 */
inline std::string to_utf8(std::u32string_view utf32) {
    std::string utf8;
    for (char32_t cp : utf32) {
        if (cp <= 0x7F) {
            utf8 += static_cast<char>(cp);
        } else if (cp <= 0x7FF) {
            utf8 += static_cast<char>(0xC0 | ((cp >> 6) & 0x1F));
            utf8 += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp <= 0xFFFF) {
            utf8 += static_cast<char>(0xE0 | ((cp >> 12) & 0x0F));
            utf8 += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            utf8 += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp <= 0x10FFFF) {
            utf8 += static_cast<char>(0xF0 | ((cp >> 18) & 0x07));
            utf8 += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            utf8 += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            utf8 += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }
    return utf8;
}

/**
 * @brief 将单个 Unicode 码点编码为 UTF-8 字符串
 */
inline std::string encode_utf8(char32_t codepoint) {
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

} // namespace text_utils
} // namespace terminal
} // namespace ui
