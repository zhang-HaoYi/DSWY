// onnx_parser.h - 标准 ONNX 模型解析器（自研，纯 C++）
//
// 直接解析 ONNX protobuf wire-format，得到 parser::onnx::model 通用中间表示。
// 零第三方依赖，通过 mylib_file 读取文件字节后解析。
// 与 onnx_writer.h 配套：可对标准 ONNX 文件进行完整解析（读），亦能导出标准 ONNX（写）。

#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏与 DSWY_API 导出宏）
// ==============================================================================

#include "../../config.hpp"
#include <cstdint>
#include <string>
#include <vector>

#include "../parser_error.hpp"
#include "onnx_proto.h"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名，正文不使用）
// ==============================================================================

#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================

namespace parser {
namespace onnx {

// 从字节缓冲区解析标准 ONNX 模型（ModelProto）
// 返回 model 中间表示；失败时 error=true 并带中文错误描述
DSWY_API parser_result<model> parse_from_buffer(const std::vector<uint8_t>& bytes);

// 从文件路径读取并解析标准 ONNX 模型
DSWY_API parser_result<model> parse_from_file(const std::string& path);

// 从字节缓冲区快速判别是否为合法 ONNX 文件（读前两个字节版本 + magic）
// 提供轻量探测，供 can_load 使用；返回 false 表示几乎不含 protobuf 魔数
DSWY_API bool is_onnx_buffer(const std::vector<uint8_t>& bytes);

} // namespace onnx
} // namespace parser
