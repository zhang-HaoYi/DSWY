#pragma once

/**
 * @file config_error.hpp
 * @brief 配置模块统一错误类型
 *
 * 定义 config::error 领域错误枚举，并为其提供 ADL 可用的 error_message 重载，
 * 使 config 模块统一使用 dswy::result<T, config::error> 作为返回值。
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏与依赖引入）
// ==============================================================================

#include <string>

#include "../config.hpp"
#include "dswy/result.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_API -> DSWY_API；mylib::result 兼容别名由
// dswy/result.hpp 别名区提供，模块正文仅用 dswy:: 规范名）
// ==============================================================================

#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================

namespace config {

/**
 * @brief 配置模块领域错误枚举
 *
 * 第一项必须为 success = 0，以符合统一 result<T, E> 的成功判定约定。
 */
enum class error {
    success = 0,          // 成功
    file_not_found,       // 配置文件不存在
    cannot_open_file,     // 无法打开配置文件
    parse_error,          // JSON 解析失败
    not_loaded,           // 配置尚未加载
    key_not_found,        // 配置项不存在
    type_mismatch,        // 配置项类型不匹配
    language_not_loaded,  // 语言未加载
    translation_not_found,// 翻译不存在
    unsupported_operation,// 不支持的操作（如从字符串加载后重载）
    internal_error        // 内部错误
};

/**
 * @brief 配置模块统一结果类型别名
 */
template<typename T>
using config_result = dswy::result<T, config::error>;

/**
 * @brief config::error 的文字描述（ADL）
 *
 * 该重载位于 config 命名空间内，result 的 error_string() 会通过 ADL
 * 优先找到此函数，从而输出模块级精确错误描述。
 */
inline std::string error_message(error e) {
    switch (e) {
        case error::success:               return "成功";
        case error::file_not_found:        return "配置文件不存在";
        case error::cannot_open_file:      return "无法打开配置文件";
        case error::parse_error:           return "JSON解析失败";
        case error::not_loaded:            return "配置尚未加载";
        case error::key_not_found:         return "配置项不存在";
        case error::type_mismatch:         return "配置项类型不匹配";
        case error::language_not_loaded:   return "语言未加载";
        case error::translation_not_found: return "翻译不存在";
        case error::unsupported_operation: return "不支持的操作";
        case error::internal_error:        return "内部错误";
        default:                           return "未知错误";
    }
}

/**
 * @brief 将 config::error 映射到项目级 dswy::error_code
 *
 * 便于跨模块调用方做通用错误处理。
 */
inline dswy::error_code to_dswy_error(error e) noexcept {
    switch (e) {
        case error::success:                return dswy::error_code::success;
        case error::file_not_found:
        case error::cannot_open_file:       return dswy::error_code::io_error;
        case error::parse_error:            return dswy::error_code::parse_error;
        case error::not_loaded:
        case error::language_not_loaded:    return dswy::error_code::not_initialized;
        case error::key_not_found:
        case error::translation_not_found:  return dswy::error_code::not_found;
        case error::type_mismatch:          return dswy::error_code::invalid_argument;
        case error::unsupported_operation:  return dswy::error_code::unsupported;
        default:                            return dswy::error_code::internal_error;
    }
}

} // namespace config

// ==============================================================================
// 变量别名向后兼容区（旧函数名 to_mylib_error 内联转发到 to_dswy_error）
// ==============================================================================

namespace config {

inline dswy::error_code to_mylib_error(error e) noexcept {
    return to_dswy_error(e);
}

} // namespace config
