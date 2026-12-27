#pragma once

/// @file yaml_value.h
/// @brief 通用 YAML 值类型
///
/// 与 parser::json 的 json_value 风格保持一致：使用 std::variant 存储
/// YAML 的标量（null/bool/number/string）与容器（sequence/mapping）。
/// mapping 采用保序容器，便于保留 YAML 源文件中的键顺序。

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏与 DSWY_API 导出宏）
// ==============================================================================

#include "../../config.hpp"
#include <string>
#include <string_view>
#include <vector>
#include <variant>
#include <utility>

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名，正文不使用）
// ==============================================================================

#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================

namespace parser::yaml {

/// YAML 值类型枚举
enum class value_type {
    null,
    boolean,
    number,
    string,
    sequence,
    mapping
};

/// 通用的 YAML 值（可递归嵌套）
class DSWY_API yaml_value {
public:
    using sequence_type = std::vector<yaml_value>;
    using pair_type = std::pair<std::string, yaml_value>;
    /// 保序映射：内部以数组存储，保留插入顺序
    using mapping_type = std::vector<pair_type>;

    yaml_value() : data_(nullptr) {}
    yaml_value(bool val) : data_(val) {}
    yaml_value(double val) : data_(val) {}
    yaml_value(int val) : data_(static_cast<double>(val)) {}
    yaml_value(const std::string& val) : data_(val) {}
    yaml_value(const char* val) : data_(std::string(val)) {}
    yaml_value(sequence_type val) : data_(std::move(val)) {}
    yaml_value(mapping_type val) : data_(std::move(val)) {}

    /// 值类型
    value_type type() const;

    /// 类型检查
    bool is_null() const { return type() == value_type::null; }
    bool is_boolean() const { return type() == value_type::boolean; }
    bool is_number() const { return type() == value_type::number; }
    bool is_string() const { return type() == value_type::string; }
    bool is_sequence() const { return type() == value_type::sequence; }
    bool is_mapping() const { return type() == value_type::mapping; }

    /// 标量取值（类型不匹配抛出 std::runtime_error）
    bool as_boolean() const;
    double as_number() const;
    int as_int() const;
    double as_float() const { return as_number(); }
    const std::string& as_string() const;

    /// 序列取值
    const sequence_type& as_sequence() const;
    sequence_type& as_sequence();
    /// 映射取值
    const mapping_type& as_mapping() const;
    mapping_type& as_mapping();

    /// 映射键访问（const：键不存在返回静态 null）
    const yaml_value& operator[](const std::string& key) const;
    /// 映射键访问（非 const：键不存在时追加 null 并返回）
    yaml_value& operator[](const std::string& key);
    /// 序列下标访问（越界抛出 std::out_of_range）
    const yaml_value& operator[](std::size_t index) const;
    yaml_value& operator[](std::size_t index);

    /// 元素个数；标量/null 返回 0 或 1
    std::size_t size() const;

    /// 是否包含指定映射键
    bool has(const std::string& key) const;
    /// 保序获取所有映射键
    std::vector<std::string> keys() const;

    /// 相等比较
    bool operator==(const yaml_value& other) const;
    bool operator!=(const yaml_value& other) const { return !(*this == other); }

private:
    using storage_type = std::variant<
        std::nullptr_t,
        bool,
        double,
        std::string,
        sequence_type,
        mapping_type
    >;
    storage_type data_;
};

} // namespace parser::yaml
