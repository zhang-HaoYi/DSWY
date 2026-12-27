#pragma once

/// @file yaml_parser.h
/// @brief 通用 YAML 解析器（自研，无第三方依赖）
///
/// 在 parser 模块中提供通用的 YAML 文件/文本解析能力，返回
/// parser::yaml::yaml_value 树形结构，支持：
///   - 标量（字符串/数字/布尔/null，含引号与注释剥离）
///   - 序列（'-' 列表，含内联 '[a, b, c]'）
///   - 映射（'key: value'，含内联 '{a: 1, b: 2}'）
///   - 基于缩进的嵌套块结构
///
/// 错误通过 parser_result<yaml_value> 以值返回，不抛异常。

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏与 DSWY_API 导出宏）
// ==============================================================================

#include "../../config.hpp"
#include <string>
#include <string_view>
#include "../parser_error.hpp"
#include "yaml_value.h"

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

/// 通用 YAML 解析结果
using yaml_result = parser_result<yaml_value>;

/// 通用 YAML 解析器（无状态，可重复使用）
class DSWY_API yaml_parser {
public:
    /// 解析 YAML 文本
    yaml_result parse(std::string_view text);

    /// 解析 YAML 文件
    yaml_result parse_file(const std::string& path);
};

/// 便捷接口：解析 YAML 文本为根节点
DSWY_API yaml_result parse(std::string_view text);

/// 便捷接口：解析 YAML 文件为根节点
DSWY_API yaml_result parse_file(const std::string& path);

} // namespace parser::yaml
