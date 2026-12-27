#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include <string>
#include <cstddef>
#include <cstdint>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {

    /**
     * @brief UTF-8 解码辅助函数：从字符串中获取下一个 Unicode 码点
     * 
     * 支持 1-4 字节的 UTF-8 编码序列解码，遇到无效序列时跳过当前字节
     * 并返回 Unicode 替换字符 U+FFFD。
     * 
     * @param str 输入的 UTF-8 编码字符串
     * @param index 当前解码位置（会被更新到下一个字符的起始位置）
     * @return char32_t 解码后的 Unicode 码点，字符串结束时返回 0
     */
    inline char32_t utf8_decode_next(const std::string& str, size_t& index) {
        if (index >= str.size()) return 0;
        
        unsigned char c1 = static_cast<unsigned char>(str[index]);
        
        // 单字节字符 (0xxxxxxx)
        if ((c1 & 0x80) == 0) {
            index++;
            return static_cast<char32_t>(c1);
        }
        
        // 双字节字符 (110xxxxx 10xxxxxx)
        if ((c1 & 0xE0) == 0xC0 && index + 1 < str.size()) {
            unsigned char c2 = static_cast<unsigned char>(str[index + 1]);
            if ((c2 & 0xC0) == 0x80) {
                index += 2;
                return static_cast<char32_t>(((c1 & 0x1F) << 6) | (c2 & 0x3F));
            }
        }
        
        // 三字节字符 (1110xxxx 10xxxxxx 10xxxxxx)
        if ((c1 & 0xF0) == 0xE0 && index + 2 < str.size()) {
            unsigned char c2 = static_cast<unsigned char>(str[index + 1]);
            unsigned char c3 = static_cast<unsigned char>(str[index + 2]);
            if ((c2 & 0xC0) == 0x80 && (c3 & 0xC0) == 0x80) {
                index += 3;
                return static_cast<char32_t>(((c1 & 0x0F) << 12) | ((c2 & 0x3F) << 6) | (c3 & 0x3F));
            }
        }
        
        // 四字节字符 (11110xxx 10xxxxxx 10xxxxxx 10xxxxxx)
        if ((c1 & 0xF8) == 0xF0 && index + 3 < str.size()) {
            unsigned char c2 = static_cast<unsigned char>(str[index + 1]);
            unsigned char c3 = static_cast<unsigned char>(str[index + 2]);
            unsigned char c4 = static_cast<unsigned char>(str[index + 3]);
            if ((c2 & 0xC0) == 0x80 && (c3 & 0xC0) == 0x80 && (c4 & 0xC0) == 0x80) {
                index += 4;
                return static_cast<char32_t>(((c1 & 0x07) << 18) | ((c2 & 0x3F) << 12) | ((c3 & 0x3F) << 6) | (c4 & 0x3F));
            }
        }
        
        // 无效的 UTF-8 序列，跳过当前字节
        index++;
        return 0xFFFD; // Unicode 替换字符
    }

} // namespace rhi