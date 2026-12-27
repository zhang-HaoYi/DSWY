#pragma once

/// @file nlohmann_compat.h
/// @brief nlohmann::json 与 parser::json::json_value 的兼容适配层
///
/// 当定义 DSWY_USE_NLOHMANN_JSON_COMPAT 宏（兼容旧名 MYLIB_USE_NLOHMANN_JSON_COMPAT）时，提供双向转换支持。
/// 旧代码可通过此层平滑过渡到自研 JSON 库。

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏与 DSWY_API 导出宏）
// ==============================================================================

#include "../../config.hpp"

#include <parser/json/json_value.h>
#include <nlohmann/json.hpp>

#ifndef DSWY_USE_NLOHMANN_JSON_COMPAT
#  ifdef MYLIB_USE_NLOHMANN_JSON_COMPAT
#    define DSWY_USE_NLOHMANN_JSON_COMPAT MYLIB_USE_NLOHMANN_JSON_COMPAT
#  endif
#endif

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名，正文不使用）
// ==============================================================================

#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

#if defined(DSWY_USE_NLOHMANN_JSON_COMPAT) && DSWY_USE_NLOHMANN_JSON_COMPAT && !defined(MYLIB_USE_NLOHMANN_JSON_COMPAT)
#  define MYLIB_USE_NLOHMANN_JSON_COMPAT 1
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================

#ifdef DSWY_USE_NLOHMANN_JSON_COMPAT
namespace nlohmann {

template<>
struct DSWY_API adl_serializer<parser::json::json_value> {
    static void to_json(json& j, const parser::json::json_value& val) {
        switch (val.type()) {
            case parser::json::value_type::null:
                j = nullptr;
                break;
            case parser::json::value_type::boolean:
                j = val.as_bool();
                break;
            case parser::json::value_type::number:
                j = val.as_number();
                break;
            case parser::json::value_type::string:
                j = val.as_string();
                break;
            case parser::json::value_type::array: {
                j = json::array();
                for (const auto& item : val.as_array()) {
                    j.push_back(item);
                }
                break;
            }
            case parser::json::value_type::object: {
                j = json::object();
                for (const auto& [key, value] : val.as_object()) {
                    j[key] = value;
                }
                break;
            }
        }
    }

    static void from_json(const json& j, parser::json::json_value& val) {
        switch (j.type()) {
            case json::value_t::null:
                val = parser::json::json_value();
                break;
            case json::value_t::boolean:
                val = parser::json::json_value(j.get<bool>());
                break;
            case json::value_t::number_integer:
                val = parser::json::json_value(j.get<double>());
                break;
            case json::value_t::number_unsigned:
                val = parser::json::json_value(j.get<double>());
                break;
            case json::value_t::number_float:
                val = parser::json::json_value(j.get<double>());
                break;
            case json::value_t::string:
                val = parser::json::json_value(j.get<std::string>());
                break;
            case json::value_t::array: {
                parser::json::json_value::array_type arr;
                for (const auto& item : j) {
                    parser::json::json_value v;
                    from_json(item, v);
                    arr.push_back(v);
                }
                val = parser::json::json_value(arr);
                break;
            }
            case json::value_t::object: {
                parser::json::json_value::object_type obj;
                for (auto it = j.begin(); it != j.end(); ++it) {
                    parser::json::json_value v;
                    from_json(it.value(), v);
                    obj[it.key()] = v;
                }
                val = parser::json::json_value(obj);
                break;
            }
            default:
                break;
        }
    }
};

} // namespace nlohmann

#endif // DSWY_USE_NLOHMANN_JSON_COMPAT