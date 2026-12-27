#pragma once

/// @file dswy_validator.h
/// @brief DSWY_data_json 校验器，实现协议 §8 的 V1 至 V12
///
/// 每条规则逐条可判定；V12 为提示级（不报错，仅产出提示文本），
/// 其余规则违反时记入 validation_report 并判整体不通过。

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏与 DSWY_API 导出宏）
// ==============================================================================

#include "../../config.hpp"
#include <string>
#include <string_view>
#include <vector>

#include "parser/dswy/dswy_data.h"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名，正文不使用）
// ==============================================================================

#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================

namespace parser::dswy {

/// 校验规则编号：V1 至 V12
enum class rule_id {
    v1, v2, v3, v4, v5, v6, v7, v8, v9, v10, v11, v12
};

/// 单条规则的校验结果
struct DSWY_API validation_issue {
    rule_id rule = rule_id::v1;
    bool is_warning = false;  ///< V12 为提示级
    std::string message;
};

/// 校验报告
struct DSWY_API validation_report {
    std::vector<validation_issue> issues;

    /// 是否存在强制级违规（忽略提示级）
    bool has_error() const;

    /// 是否存在提示级信息
    bool has_warning() const;

    /// 汇总所有违规文本，便于诊断
    std::string to_string() const;
};

/// 规则编号转字符串，如 V1
DSWY_API std::string rule_name(rule_id rule);

/// 校验整个数据集；dataset 必须已由读写器解析完成
DSWY_API validation_report validate(const dataset& data);

/// 仅校验单条规则，便于逐条定位
DSWY_API validation_report validate_rule(const dataset& data, rule_id rule);

/// 判断 protocol_version 是否可识别
DSWY_API bool is_supported_version(std::string_view version);

} // namespace parser::dswy
