// onnx_writer.h - 标准 ONNX 模型序列化（自研，纯 C++）
//
// 将 parser::onnx::model 中间表示编码为标准 ONNX protobuf 字节流。
// 与 onnx_parser.h 配套，提供标准格式的导出能力（输出文件可被外部生态解析）。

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

// 将 model 编码为标准 ONNX protobuf 字节流
DSWY_API parser_result<std::vector<uint8_t>> to_buffer(const model& m);

// 将 model 写为标准 ONNX 文件
DSWY_API parser_result<bool> to_file(const model& m, const std::string& path);

} // namespace onnx
} // namespace parser
