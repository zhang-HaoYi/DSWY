#pragma once

/// @file text_stream.h
/// @brief 通用文本流 / 词法分析辅助工具
///
/// 提供逐字符读取、跳过空白、前瞻、匹配等基础词法操作，
/// 供 html_parser、json_parser 等解析器复用。

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏与 DSWY_API 导出宏）
// ==============================================================================

#include "../../config.hpp"
#include <string>
#include <string_view>
#include <cstddef>
#include <functional>

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名，正文不使用）
// ==============================================================================

#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================

namespace parser::core {

/// 文本流：对 string_view 的薄封装，提供词法分析所需的基本操作
class DSWY_API text_stream {
public:
    explicit text_stream(std::string_view input)
        : data_(input), pos_(0) {}

    bool eof() const { return pos_ >= data_.size(); }

    char peek() const {
        return eof() ? '\0' : data_[pos_];
    }

    char advance() {
        return eof() ? '\0' : data_[pos_++];
    }

    char peek_next() const {
        return (pos_ + 1 >= data_.size()) ? '\0' : data_[pos_ + 1];
    }

    void skip_whitespace() {
        while (!eof() && is_whitespace(peek()))
            advance();
    }

    bool match(char expected) {
        if (eof() || peek() != expected) return false;
        advance();
        return true;
    }

    bool match(std::string_view str) {
        if (pos_ + str.size() > data_.size()) return false;
        if (data_.substr(pos_, str.size()) != str) return false;
        pos_ += str.size();
        return true;
    }

    bool skip(char c) {
        if (eof() || peek() != c) return false;
        advance();
        return true;
    }

    bool consume(std::string_view str) {
        return match(str);
    }

    std::string read_until(char delimiter) {
        std::size_t start = pos_;
        while (!eof() && peek() != delimiter)
            advance();
        std::string result(data_.substr(start, pos_ - start));
        return result;
    }

    std::string_view read_while(auto predicate) {
        std::size_t start = pos_;
        while (!eof() && predicate(peek()))
            advance();
        return data_.substr(start, pos_ - start);
    }

    std::string read_alnum() {
        std::string result;
        while (!eof()) {
            char c = peek();
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.') {
                result += c;
                advance();
            } else {
                break;
            }
        }
        return result;
    }

    std::string_view read(std::size_t count) {
        std::size_t available = data_.size() - pos_;
        std::size_t to_read = (count < available) ? count : available;
        std::string_view result = data_.substr(pos_, to_read);
        pos_ += to_read;
        return result;
    }

    std::string_view remaining() const {
        return data_.substr(pos_);
    }

    std::size_t position() const { return pos_; }

    void seek(std::size_t pos) { pos_ = (pos <= data_.size()) ? pos : data_.size(); }

    std::size_t save() const { return pos_; }

    void restore(std::size_t saved) { pos_ = saved; }

private:
    static bool is_whitespace(char c) {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n';
    }

    std::string_view data_;
    std::size_t pos_;
};

} // namespace parser::core
