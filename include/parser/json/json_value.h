#pragma once

/// @file json_value.h
/// @brief 自研 JSON 值类型（预留，未来替换 nlohmann-json）
///
/// 目前仅定义基本类型枚举和值类框架，不实现完整功能。
/// 后续可在此基础上实现完整的 JSON 解析器。

#include <string>
#include <vector>
#include <unordered_map>
#include <variant>
#include <optional>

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
/// 当前为占位实现，后续将完善解析和序列化功能
class json_value {
public:
    using array_type = std::vector<json_value>;
    using object_type = std::unordered_map<std::string, json_value>;

    json_value() : data_(nullptr) {}
    explicit json_value(bool val) : data_(val) {}
    explicit json_value(double val) : data_(val) {}
    explicit json_value(int val) : data_(static_cast<double>(val)) {}
    explicit json_value(const std::string& val) : data_(val) {}
    explicit json_value(const char* val) : data_(std::string(val)) {}
    explicit json_value(array_type val) : data_(std::move(val)) {}
    explicit json_value(object_type val) : data_(std::move(val)) {}

    /// 获取值类型
    value_type type() const;

    /// 类型检查
    bool is_null() const { return type() == value_type::null; }
    bool is_boolean() const { return type() == value_type::boolean; }
    bool is_number() const { return type() == value_type::number; }
    bool is_string() const { return type() == value_type::string; }
    bool is_array() const { return type() == value_type::array; }
    bool is_object() const { return type() == value_type::object; }

    /// 值获取（失败返回 nullopt）
    bool as_bool() const;
    double as_number() const;
    int as_int() const;
    const std::string& as_string() const;
    const array_type& as_array() const;
    const object_type& as_object() const;

    /// 对象键访问
    const json_value& operator[](const std::string& key) const;
    json_value& operator[](const std::string& key);

    /// 数组下标访问
    const json_value& operator[](std::size_t index) const;
    json_value& operator[](std::size_t index);

    /// 数组大小
    std::size_t size() const;

private:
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
