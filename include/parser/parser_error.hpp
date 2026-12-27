#pragma once

/// @file parser_error.hpp
/// @brief parser 模块统一错误类型
///
/// 定义 parser::error 领域错误枚举，提供 parser_result<T> 返回值包装。

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏与 DSWY_API 导出宏）
// ==============================================================================

#include "../config.hpp"
#include <string>
#include <optional>
#include <utility>
#include "../dswy/result.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名，正文不使用）
// ==============================================================================

#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================

namespace parser {

enum class error {
    success = 0,
    syntax_error,
    unexpected_token,
    unexpected_eof,
    invalid_argument,
    io_error,
    not_found,
    type_mismatch,
    unsupported_operation,
    parse_error,
    internal_error
};

/// error 枚举的文字描述
DSWY_API inline std::string error_message(error e) {
    switch (e) {
        case error::success:               return "成功";
        case error::syntax_error:          return "语法错误";
        case error::unexpected_token:      return "意外的标记";
        case error::unexpected_eof:        return "意外的文件结束";
        case error::invalid_argument:      return "无效参数";
        case error::io_error:              return "IO错误";
        case error::not_found:             return "未找到";
        case error::type_mismatch:         return "类型不匹配";
        case error::unsupported_operation: return "不支持的操作";
        case error::parse_error:           return "解析错误";
        case error::internal_error:        return "内部错误";
        default:                           return "未知错误";
    }
}

/// 将 parser::error 映射到项目级 ::dswy::error_code
DSWY_API inline ::dswy::error_code to_dswy_error(error e) noexcept {
    switch (e) {
        case error::success:                return ::dswy::error_code::success;
        case error::syntax_error:
        case error::unexpected_token:
        case error::unexpected_eof:
        case error::parse_error:            return ::dswy::error_code::parse_error;
        case error::invalid_argument:       return ::dswy::error_code::invalid_argument;
        case error::io_error:               return ::dswy::error_code::io_error;
        case error::not_found:              return ::dswy::error_code::not_found;
        case error::type_mismatch:          return ::dswy::error_code::invalid_argument;
        case error::unsupported_operation:  return ::dswy::error_code::unsupported;
        default:                            return ::dswy::error_code::internal_error;
    }
}

/// parser 模块统一结果类型
template<typename T>
class DSWY_API parser_result {
public:
    parser_result() : error_(error::success) {}

    static parser_result success(T value) {
        parser_result r;
        r.value_ = std::move(value);
        r.error_ = error::success;
        return r;
    }

    static parser_result failure(error err, std::string msg = "") {
        parser_result r;
        r.error_ = err;
        r.message_ = std::move(msg);
        return r;
    }

    bool ok() const noexcept { return error_ == error::success; }
    bool is_success() const noexcept { return ok(); }
    explicit operator bool() const noexcept { return ok(); }

    const T& value() const& { return value_.value(); }
    T& value() & { return value_.value(); }
    T&& value() && { return std::move(value_.value()); }

    const T& value_or(const T& default_val) const& {
        return value_.has_value() ? *value_ : default_val;
    }

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable: 4068)
#endif
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wchanges-meaning"
    error error() const noexcept { return error_; }
#pragma GCC diagnostic pop
#ifdef _MSC_VER
#pragma warning(pop)
#endif
    const std::string& message() const noexcept { return message_; }

    std::string error_string() const {
        if (ok()) return "OK";
        if (!message_.empty()) return message_;
        return error_message(error_);
    }

private:
    ::parser::error error_;
    std::optional<T> value_;
    std::string message_;
};

} // namespace parser

// ==============================================================================
// 变量别名向后兼容区（旧函数名 to_mylib_error 内联转发到 to_dswy_error）
// ==============================================================================

namespace parser {

DSWY_API inline ::dswy::error_code to_mylib_error(error e) noexcept {
    return to_dswy_error(e);
}

} // namespace parser
