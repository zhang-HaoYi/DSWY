#pragma once

/// @file json_value.h
/// @brief 自研 JSON 值类型与解析/序列化
///
/// 使用 std::variant 存储 JSON 六种基本类型，提供解析和序列化功能。

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏与 DSWY_API 导出宏）
// ==============================================================================

#include "../../config.hpp"
#include <string>
#include <string_view>
#include <vector>
#include <unordered_map>
#include <variant>
#include <optional>

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名，正文不使用）
// ==============================================================================

#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================

namespace parser::json {

/// JSON 值类型枚举
enum class value_type {
    null,
    boolean,
    number,
    string,
    array,
    object
};

/// JSON 值（使用 std::variant 存储）
class DSWY_API json_value {
public:
    using array_type = std::vector<json_value>;
    using object_type = std::unordered_map<std::string, json_value>;

    json_value() : data_(nullptr) {}
    json_value(bool val) : data_(val) {}
    json_value(double val) : data_(val) {}
    json_value(int val) : data_(static_cast<double>(val)) {}
    json_value(const std::string& val) : data_(val) {}
    json_value(const char* val) : data_(std::string(val)) {}
    json_value(array_type val) : data_(std::move(val)) {}
    json_value(object_type val) : data_(std::move(val)) {}

    /// 从 JSON 字符串解析，失败返回 nullptr
    static json_value parse(std::string_view json);

    /// 序列化为 JSON 字符串
    std::string serialize() const;

    /// 获取值类型
    value_type type() const;

    /// 类型检查
    bool is_null() const { return type() == value_type::null; }
    bool is_boolean() const { return type() == value_type::boolean; }
    bool is_number() const { return type() == value_type::number; }
    bool is_string() const { return type() == value_type::string; }
    bool is_array() const { return type() == value_type::array; }
    bool is_object() const { return type() == value_type::object; }

    /// 值获取（类型不匹配抛出 std::runtime_error）
    bool as_bool() const;
    double as_number() const;
    int as_int() const;
    const std::string& as_string() const;
    const array_type& as_array() const;
    const object_type& as_object() const;

    /// 对象键访问（const 版本：键不存在返回静态 null）
    const json_value& operator[](const std::string& key) const;
    /// 对象键访问（非 const 版本：键不存在自动插入 null）
    json_value& operator[](const std::string& key);

    /// 数组下标访问（const 版本：越界抛出 std::out_of_range）
    const json_value& operator[](std::size_t index) const;
    /// 数组下标访问（非 const 版本：越界自动扩展）
    json_value& operator[](std::size_t index);

    /// 数组/对象大小；null 返回 0；其他类型返回 1
    std::size_t size() const;

    /// 相等比较
    bool operator==(const json_value& other) const;
    bool operator!=(const json_value& other) const { return !(*this == other); }

private:
    /// 内部解析器状态
    struct parser_state {
        std::string_view input;
        std::size_t pos = 0;

        void skip_whitespace();
        char peek() const;
        char advance();
        bool match(char c);
        bool match_string(std::string_view s);
        json_value parse_value();
        json_value parse_null();
        json_value parse_bool();
        json_value parse_number();
        json_value parse_string_value();
        json_value parse_array();
        json_value parse_object();
        std::string parse_string_raw();
    };

    using storage_type = std::variant<
        std::nullptr_t,
        bool,
        double,
        std::string,
        array_type,
        object_type
    >;
    storage_type data_;
};

} // namespace parser::json
