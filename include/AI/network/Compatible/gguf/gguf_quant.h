// gguf_quant.h - GGUF 量化数据类型定义与反量化
// 支持 GGML 标准量化格式：F32, F16, Q4_0, Q4_1, Q8_0
//
// 注意：此文件已重构，核心量化功能移至 AI/network/core/quantization.h
// 本文件保留向后兼容，并映射到核心层接口

#pragma once

#include "../../core/quantization.h"
#include <vector>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <algorithm>

namespace AI {
namespace network {
namespace compatible {
namespace gguf {

// ========== 类型映射（向后兼容） ==========

// GGML 量化类型枚举（映射到核心层）
using ggml_type = ::AI::network::core::quantization_type;

// 类型名称（映射到核心层）
inline const char* ggml_type_name(ggml_type t) {
    return ::AI::network::core::quantization_type_name(t);
}

// 获取类型的大小（字节数），0 表示变长
inline size_t ggml_type_size(ggml_type t) {
    return ::AI::network::core::quantization_type_size(t);
}

// 每个 block 包含的元素数
inline int ggml_blck_size(ggml_type t) {
    return ::AI::network::core::quantization_block_size(t);
}

// ========== 量化块结构（映射到核心层） ==========

using block_q4_0 = ::AI::network::core::block_q4_0;
using block_q4_1 = ::AI::network::core::block_q4_1;
using block_q8_0 = ::AI::network::core::block_q8_0;

// 常量映射
constexpr int QK4_0 = ::AI::network::core::QK4_0;
constexpr int QK4_1 = ::AI::network::core::QK4_1;
constexpr int QK8_0 = ::AI::network::core::QK8_0;

// ========== 批量反量化工具（映射到核心层） ==========

// 将任意量化类型的张量数据反量化为 F32
// data: 原始量化数据指针
// type: 量化类型
// nelements: 元素总数
// output: 输出的 F32 数组
inline void dequantize(const void* data, ggml_type type,
                       size_t nelements, std::vector<float>& output) {
    ::AI::network::core::dequantize_to_f32(data, type, nelements, output);
}

// 获取量化数据的总字节数
inline size_t quantized_size(ggml_type type, size_t nelements) {
    return ::AI::network::core::quantized_data_size(type, nelements);
}

} // namespace gguf
} // namespace compatible
} // namespace network
} // namespace AI
