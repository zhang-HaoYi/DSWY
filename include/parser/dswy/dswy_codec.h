#pragma once

/// @file dswy_codec.h
/// @brief DSWY_data_json 的 JSON 读写器
///
/// 基于 parser::json::json_value 与 file::read_text/write_text 实现。
/// 读入时自动识别 protocol：无 protocol 走 legacy 分支（v 不翻转），
/// 有 protocol 必须为 DSWY_data_json 且版本可识别。未知字段原样透传。

#include <filesystem>
#include <string>
#include <string_view>

#include "mylib/result.hpp"
#include "parser/dswy/dswy_data.h"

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
inline std::string error_message(dswy_error e) {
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
void mark_dswy(dataset& data);

/// 从 JSON 文本读入数据集；read_mode 决定 legacy/DSWY 分支
dswy_result<dataset> load_string(std::string_view text, read_mode mode = read_mode::auto_detect);

/// 从文件读入数据集
dswy_result<dataset> load_file(const std::filesystem::path& path,
                               read_mode mode = read_mode::auto_detect);

/// 将数据集序列化为 JSON 文本；带 protocol 的数据集写出协议标识
std::string to_string(const dataset& data);

/// 将数据集写入文件
dswy_result<void> save_file(const std::filesystem::path& path, const dataset& data);

} // namespace parser::dswy
