#pragma once

// P3-7: 字符度量抽象层
// 消除 UI 控件中所有硬编码字符宽度（如 size * 9、font_size * 3/5）
// 提供统一的文本度量接口，支持等宽/变宽字体和中英文混排

#include "ui_renderer.h"
#include <string>
#include <cstdint>
#include <vector>
#include <cstring>

namespace ui {

/**
 * @brief 文本度量工具类（纯静态）
 *
 * 使用 font->measure_text() 获取精确像素宽度，
 * 对单字符度量提供快速路径（缓存等宽字符宽度）。
 *
 * 设计原则：
 * - 零分配：所有方法纯函数，无状态
 * - 降级安全：font 为 nullptr 时返回合理默认值
 * - CJK 感知：is_cjk() 用于 word wrap 等场景
 */
class text_metrics {
public:
    // ===== 单字符度量 =====

    /// 返回单个 ASCII 字符的像素宽度
    /// font 为 nullptr 时降级为 font_size * 3/5（近似等宽字体）
    static int char_width(ui_font* font, char ch, int font_size = 16) {
        if (!font) return fallback_char_width(font_size);
        // 等宽字体快速路径：测量 'M' 作为基准
        char buf[2] = { ch, '\0' };
        auto sz = font->measure_text(buf);
        return sz.width > 0 ? sz.width : fallback_char_width(font_size);
    }

    /// 返回单个 UTF-8 字符（可能多字节）的像素宽度
    static int char_width_utf8(ui_font* font, const char* utf8_char, int font_size = 16) {
        if (!font || !utf8_char || !*utf8_char) return fallback_char_width(font_size);
        auto sz = font->measure_text(utf8_char);
        return sz.width > 0 ? sz.width : fallback_char_width(font_size);
    }

    // ===== 文本度量 =====

    /// 返回完整字符串的像素宽度
    static int text_width(ui_font* font, const std::string& text, int font_size = 16) {
        if (text.empty()) return 0;
        if (!font) return static_cast<int>(text.size()) * fallback_char_width(font_size);
        auto sz = font->measure_text(text);
        return sz.width > 0 ? sz.width : static_cast<int>(text.size()) * fallback_char_width(font_size);
    }

    /// 返回文本行高（ascent - descent + 行间距）
    static int line_height(ui_font* font) {
        if (!font) return 20;  // 默认行高
        return font->get_ascent() - font->get_descent() + 4;  // 4px 行间距
    }

    // ===== 字符分类 =====

    /// 判断 Unicode 码点是否为中日韩字符（全角字符）
    static bool is_cjk(uint32_t codepoint) {
        // CJK Unified Ideographs
        if (codepoint >= 0x4E00 && codepoint <= 0x9FFF) return true;
        // CJK Extension A
        if (codepoint >= 0x3400 && codepoint <= 0x4DBF) return true;
        // CJK Compatibility Ideographs
        if (codepoint >= 0xF900 && codepoint <= 0xFAFF) return true;
        // CJK Unified Extension B-F
        if (codepoint >= 0x20000 && codepoint <= 0x3FFFF) return true;
        // 全角 ASCII 可见范围（！ ～ ～）
        if (codepoint >= 0xFF01 && codepoint <= 0xFF60) return true;
        // 全角空格
        if (codepoint == 0x3000) return true;
        // 日文假名
        if (codepoint >= 0x3040 && codepoint <= 0x309F) return true;  // 平假名
        if (codepoint >= 0x30A0 && codepoint <= 0x30FF) return true;  // 片假名
        // 韩文
        if (codepoint >= 0xAC00 && codepoint <= 0xD7AF) return true;
        return false;
    }

    /// 从 UTF-8 字符串解码第一个码点（不验证合法性）
    static uint32_t decode_utf8(const char* s) {
        if (!s || !*s) return 0;
        auto u = static_cast<uint8_t>(*s);
        if (u < 0x80) return u;

        uint32_t cp = 0;
        int bytes = 0;
        if ((u & 0xE0) == 0xC0) { cp = u & 0x1F; bytes = 1; }
        else if ((u & 0xF0) == 0xE0) { cp = u & 0x0F; bytes = 2; }
        else if ((u & 0xF8) == 0xF0) { cp = u & 0x07; bytes = 3; }
        else return 0;  // 非法 UTF-8

        for (int i = 0; i < bytes; ++i) {
            ++s;
            if (!*s || (*s & 0xC0) != 0x80) return 0;
            cp = (cp << 6) | (*s & 0x3F);
        }
        return cp;
    }

    /// 判断 UTF-8 字符是否为 CJK
    static bool is_cjk_utf8(const char* utf8_char) {
        return is_cjk(decode_utf8(utf8_char));
    }

    /// 从 UTF-8 字符串中获取下一个字符的字节长度
    static int utf8_char_len(const char* s) {
        if (!s || !*s) return 0;
        auto u = static_cast<uint8_t>(*s);
        if (u < 0x80) return 1;
        if ((u & 0xE0) == 0xC0) return 2;
        if ((u & 0xF0) == 0xE0) return 3;
        if ((u & 0xF8) == 0xF0) return 4;
        return 1;  // 非法字符按 1 字节处理
    }

    // ===== 文本布局 =====

    /// 自动换行：将文本按 max_width 拆分为多行
    /// 支持 CJK 感知（CJK 字符前可断行）
    static std::vector<std::string> wrap_text(
        ui_font* font, const std::string& text, int max_width, int font_size = 16)
    {
        std::vector<std::string> lines;
        if (text.empty() || max_width <= 0) {
            lines.push_back(text);
            return lines;
        }

        // 按 '\n' 先拆分显式换行
        std::string::size_type start = 0;
        while (start <= text.size()) {
            auto nl = text.find('\n', start);
            std::string paragraph = (nl != std::string::npos)
                ? text.substr(start, nl - start)
                : text.substr(start);
            start = (nl != std::string::npos) ? nl + 1 : text.size() + 1;

            if (paragraph.empty()) {
                lines.emplace_back();
                continue;
            }

            // 对单段落执行像素级换行
            std::string current_line;
            int current_width = 0;
            int last_break_pos = -1;     // 最近可断点的字符字节位置
            int last_break_width = 0;    // 断点处的累计宽度
            size_t idx = 0;

            while (idx < paragraph.size()) {
                size_t char_start = idx;
                char32_t cp = decode_utf8(paragraph.c_str() + idx);
                int char_len = utf8_char_len(paragraph.c_str() + idx);
                idx += (char_len > 0) ? char_len : 1;
                if (cp == 0) break;

                int char_w = 0;
                if (font) {
                    char buf[8] = {};
                    int len = static_cast<int>(idx - char_start);
                    if (len > 0 && len < 8) {
                        std::memcpy(buf, paragraph.c_str() + char_start, len);
                    }
                    auto sz = font->measure_text(buf);
                    char_w = sz.width > 0 ? sz.width : fallback_char_width(font_size);
                } else {
                    char_w = fallback_char_width(font_size);
                }

                // 检查是否为可断点（空格后、CJK 字符后）
                bool is_breakable = (cp == ' ') || is_cjk(cp);

                if (current_width + char_w > max_width && !current_line.empty()) {
                    // 需要换行
                    if (last_break_pos >= 0) {
                        // 在最近的断点处换行
                        std::string line = current_line.substr(0, last_break_pos);
                        lines.push_back(line);
                        // 断点后的部分成为新行的开头
                        current_line = current_line.substr(last_break_pos);
                        // 去掉断点处的空格（如果是空格断点）
                        if (!current_line.empty() && current_line[0] == ' ') {
                            current_line = current_line.substr(1);
                        }
                        current_width = text_width(font, current_line, font_size);
                        last_break_pos = -1;
                        last_break_width = 0;
                    } else {
                        // 无合适断点，强制在当前字符前断行
                        lines.push_back(current_line);
                        current_line.clear();
                        current_width = 0;
                    }
                }

                current_line.append(paragraph, char_start, idx - char_start);
                current_width += char_w;

                if (is_breakable) {
                    last_break_pos = static_cast<int>(current_line.size());
                    last_break_width = current_width;
                }
            }

            if (!current_line.empty()) {
                lines.push_back(current_line);
            }
        }

        return lines;
    }

    /// 文本对齐：返回行文本在容器中的起始 x 坐标
    /// align: 0=左对齐, 1=居中, 2=右对齐
    static int align_x(
        ui_font* font, const std::string& line, int container_width,
        int font_size = 16, int align = 0)
    {
        int line_w = text_width(font, line, font_size);
        switch (align) {
            case 1:  // 居中
                return (container_width - line_w) / 2;
            case 2:  // 右对齐
                return container_width - line_w;
            default: // 左对齐
                return 0;
        }
    }

private:
    /// 无字体时的降级字符宽度
    static int fallback_char_width(int font_size) {
        // 3/5 近似于等宽字体的平均字符宽度比
        return font_size * 3 / 5;
    }
};

} // namespace ui
