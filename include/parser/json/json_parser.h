#pragma once

/**
 * @file json_parser.h
 * @brief JSON 解析器（预留接口）
 *
 * 为未来自研 JSON 库预留的接口定义。
 * 当前实现委托给 nlohmann-json，后续可平滑替换。
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏与 DSWY_API 导出宏）
// ==============================================================================

#include "../../config.hpp"
#include <string>
#include <string_view>
#include <memory>
#include "../parser_error.hpp"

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

/**
 * @brief JSON 值类型枚举
 */
enum class value_type {
    null,
    boolean,
    number,
    string,
    array,
    object
};

/**
 * @brief JSON 值（接口定义）
 *
 * 为后续自研 JSON 解析器预留的值类型接口。
 * 当前版本可选择性实现或委托给现有库。
 */
class DSWY_API json_value {
public:
    virtual ~json_value() = default;

    virtual value_type type() const = 0;
    virtual bool is_null() const { return type() == value_type::null; }
    virtual bool is_boolean() const { return type() == value_type::boolean; }
    virtual bool is_number() const { return type() == value_type::number; }
    virtual bool is_string() const { return type() == value_type::string; }
    virtual bool is_array() const { return type() == value_type::array; }
    virtual bool is_object() const { return type() == value_type::object; }

    virtual bool as_boolean() const { return false; }
    virtual double as_number() const { return 0.0; }
    virtual const std::string& as_string() const {
        static const std::string empty;
        return empty;
    }
};

/**
 * @brief JSON 解析器接口
 */
class DSWY_API json_parser {
public:
    /**
     * @brief 解析 JSON 字符串
     */
    virtual ::dswy::result<std::shared_ptr<json_value>, parser::error>
    parse(std::string_view json) = 0;

    /**
     * @brief 解析 JSON 文件
     */
    virtual ::dswy::result<std::shared_ptr<json_value>, parser::error>
    parse_file(const std::string& file_path) = 0;

    virtual ~json_parser() = default;
};

} // namespace parser::json
