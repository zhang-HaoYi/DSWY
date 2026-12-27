/**
 * @file json_field.hpp
 * @brief 最小 JSON 字段工具（实现细节）
 * @details 只做本模块需要的两件事：按顶层键取字符串/整数、把文本编码为
 *          JSON 字面量。不是通用 JSON 解析器；不引入外部依赖。
 *          约束：detail 符号跨 TU（含单测）使用，以 DSWY_API 导出（非对外承诺 API）；
 *          公共头不得包含。
 */

#pragma once
// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


#include "../llama_error.hpp"
#include <string>
#include <string_view>
#include <vector>

namespace comm::llama::detail {

/**
 * @brief 提取 JSON 顶层（深度 1）字符串字段
 * @param json 完整 JSON 文本
 * @param key 字段名（不含引号）
 * @return 字段值（已反转义）；键不存在返回 not_found，
 *         JSON 非法或值不是字符串返回 parse_error
 */
DSWY_API llama_result<std::string> json_string_field(const std::string& json, std::string_view key);

/**
 * @brief 提取 JSON 顶层整数字段
 * @return 字段值；键不存在返回 not_found，JSON 非法或值不是整数返回 parse_error
 */
DSWY_API llama_result<long long> json_int_field(const std::string& json, std::string_view key);

/**
 * @brief 把文本编码为 JSON 字符串字面量（含外层双引号）
 * @details 处理引号、反斜杠、控制字符与 UTF-8 原文透传。
 */
DSWY_API std::string json_quote(const std::string& text);

/**
 * @brief 编码字符串数组字面量（如 ["a","b"]）
 */
DSWY_API std::string json_string_array(const std::vector<std::string>& items);

} // namespace comm::llama::detail
