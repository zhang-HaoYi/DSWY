#pragma once

/**
 * @file parse_error.h
 * @brief 解析器公共错误定义
 *
 * 提供解析器统一的错误信息结构，包含行号、列号等上下文信息。
 * 接入 mylib::result 作为返回值类型。
 */

#include <string>
#include <sstream>
#include "../parser_error.hpp"

namespace parser::core {

/**
 * @brief 解析错误详情
 *
 * 包含错误位置（行号、列号）和错误消息，便于定位问题。
 */
struct parse_error_info {
    std::string message;      // 错误消息
    size_t line = 0;          // 错误所在行号（0 表示未知）
    size_t column = 0;        // 错误所在列号（0 表示未知）
    std::string context;      // 错误上下文（出错位置附近的文本片段）

    /**
     * @brief 格式化错误信息，包含位置信息
     */
    std::string format() const {
        std::ostringstream oss;
        if (line > 0) {
            oss << "行 " << line;
            if (column > 0) {
                oss << " 列 " << column;
            }
            oss << ": ";
        }
        oss << message;
        if (!context.empty()) {
            oss << "\n上下文: " << context;
        }
        return oss.str();
    }
};

/**
 * @brief 从 parse_error_info 构造 parser_result
 */
inline parser::parser_result<std::monostate> make_error(
    const std::string& msg, size_t line = 0, size_t column = 0, const std::string& ctx = "")
{
    parse_error_info info{msg, line, column, ctx};
    return mylib::result<std::monostate, parser::error>(
        mylib::error_tag::failure, parser::error::parse_error
    );
}

} // namespace parser::core
