#pragma once

/// @file dswy_flags.h
/// @brief DSWY 与文件2 口径的可见性 flag 翻转工具
///
/// 文件2 口径：1=准确、2=遮挡；DSWY 口径：1=遮挡、2=准确。
/// 转换是机械翻转 1 与 2，0 保持不变，双向无损（A4）。

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏与 DSWY_API 导出宏）
// ==============================================================================

#include "../../config.hpp"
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

/// 翻转单个可见性值：1 与 2 互换，0 不变
DSWY_API int flip_visibility_value(int value);

/// 翻转 visibility 枚举值
DSWY_API visibility flip_visibility(visibility v);

/// 翻转 dataset 内全部所属关键点三元组与通识关键点的 v 值
DSWY_API void flip_dataset_flags(dataset& data);

/// 翻转 JSON 树内 annotations[].keypoints 与 generic_keypoints[].v，
/// 供转换器在 JSON 层直接使用；未知字段不动。
DSWY_API void flip_json_flags(json::json_value& root);

} // namespace parser::dswy
