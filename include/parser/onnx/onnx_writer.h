// onnx_writer.h - 标准 ONNX 模型序列化（自研，纯 C++）
//
// 将 parser::onnx::model 中间表示编码为标准 ONNX protobuf 字节流。
// 与 onnx_parser.h 配套，提供标准格式的导出能力（输出文件可被外部生态解析）。

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "../parser_error.hpp"
#include "onnx_proto.h"

namespace parser {
namespace onnx {

// 将 model 编码为标准 ONNX protobuf 字节流
parser_result<std::vector<uint8_t>> to_buffer(const model& m);

// 将 model 写为标准 ONNX 文件
parser_result<bool> to_file(const model& m, const std::string& path);

} // namespace onnx
} // namespace parser