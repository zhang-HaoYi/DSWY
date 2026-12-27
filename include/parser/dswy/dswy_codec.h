#pragma once

/// @file dswy_codec.h
/// @brief DSWY_data_json 的 JSON 读写器
///
/// 基于 parser::json::json_value 与 file::read_text/write_text 实现。
/// 读入时自动识别 protocol：无 protocol 走 legacy 分支（v 不翻转），
/// 有 protocol 必须为 DSWY_data_json 且版本可识别。未知字段原样透传。

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏与 DSWY_API 导出宏）
// ==============================================================================

#include "../../config.hpp"
#include <filesystem>
#include <string>
#include <string_view>

#include "mylib/result.hpp"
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

/// DSWY 读写错误码
enum class dswy_error {
    success = 0,       ///< 成功
    io_error,          ///< 文件读写失败
    parse_error,       ///< JSON 解析失败或结构类型不符
    invalid_protocol,  ///< protocol 或 protocol_version 不合法
    validation_error   ///< 校验失败
};

/// 错误描述（供 mylib::error_message 的 ADL 查找）
DSWY_API inline std::string error_message(dswy_error e) {
    switch (e) {
        case dswy_error::success: return "成功";
        case dswy_error::io_error: return "文件读写失败";
        case dswy_error::parse_error: return "JSON 解析失败";
        case dswy_error::invalid_protocol: return "协议标识或版本不合法";
        case dswy_error::validation_error: return "校验失败";
        default: return "未知错误";
    }
}

/// 数据集读写结果
template<typename T>
using dswy_result = mylib::result<T, dswy_error>;

/// 将数据集标记为 DSWY（写入 protocol 与 protocol_version）
DSWY_API void mark_dswy(dataset& data);

/// 从 JSON 文本读入数据集；read_mode 决定 legacy/DSWY 分支
DSWY_API dswy_result<dataset> load_string(std::string_view text, read_mode mode = read_mode::auto_detect);

/// 从文件读入数据集
DSWY_API dswy_result<dataset> load_file(const std::filesystem::path& path,
                               read_mode mode = read_mode::auto_detect);

/// 将数据集序列化为 JSON 文本；带 protocol 的数据集写出协议标识
DSWY_API std::string to_string(const dataset& data);

/// 将数据集写入文件
DSWY_API dswy_result<void> save_file(const std::filesystem::path& path, const dataset& data);

} // namespace parser::dswy
