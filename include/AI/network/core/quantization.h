// quantization.h - 神经网络量化核心组件
// 提供通用的量化/反量化功能，支持多种量化格式
//
// 功能：
// - 定义量化类型枚举（通用）
// - 提供量化/反量化接口
// - 支持 GGML 量化格式（Q4_0, Q4_1, Q8_0）
// - 支持 FP16 量化
// - 为 GPU 加速提供基础

#pragma once

#include <vector>
#include <cstdint>
#include <cstring>
#include <cassert>
#include <cmath>
#include <algorithm>

namespace AI {
namespace network {
namespace core {

// ========== 量化类型定义 ==========

// 量化类型枚举（通用）
enum class quantization_type : uint32_t {
    F32     = 0,   // 32 位浮点（无量化）
    F16     = 1,   // 16 位浮点（半精度）
    Q4_0    = 2,   // 4 位块量化（对称）
    Q4_1    = 3,   // 4 位块量化（非对称）
    Q8_0    = 8,   // 8 位块量化（对称）
    // 扩展类型（未来）
    Q5_0    = 10,  // 5 位块量化（对称）
    Q5_1    = 11,  // 5 位块量化（非对称）
    Q8_1    = 12,  // 8 位块量化（非对称）
};

// 量化类型名称
inline const char* quantization_type_name(quantization_type type) {
    switch (type) {
        case quantization_type::F32:  return "F32";
        case quantization_type::F16:  return "F16";
        case quantization_type::Q4_0: return "Q4_0";
        case quantization_type::Q4_1: return "Q4_1";
        case quantization_type::Q8_0: return "Q8_0";
        case quantization_type::Q5_0: return "Q5_0";
        case quantization_type::Q5_1: return "Q5_1";
        case quantization_type::Q8_1: return "Q8_1";
        default:              return "UNKNOWN";
    }
}

// ========== 量化块结构 ==========

// Q4_0: 对称 4 位量化，每 32 个元素一个块
// 结构: [float d] [4位量化值 × 32]
// d: 缩放因子，实际值 = 量化值 × d
static constexpr int QK4_0 = 32;

#pragma pack(push, 1)
struct block_q4_0 {
    float  d;           // 缩放因子 (delta)
    uint8_t qs[QK4_0 / 2]; // 4位量化值，每字节2个

    // 反量化到 F32 数组
    void dequantize(float* out, int n = QK4_0) const {
        const int count = (std::min)(n, QK4_0);
        for (int i = 0; i < count; ++i) {
            const uint8_t q = qs[i / 2];
            const int8_t val = (i % 2 == 0)
                ? static_cast<int8_t>(q & 0x0F) - 8   // 低4位，有符号偏移
                : static_cast<int8_t>(q >> 4) - 8;     // 高4位
            out[i] = static_cast<float>(val) * d;
        }
    }

    // 从 F32 数组量化
    static void quantize(const float* in, block_q4_0* out, int n) {
        const int block_count = (n + QK4_0 - 1) / QK4_0;

        for (int b = 0; b < block_count; ++b) {
            const int offset = b * QK4_0;
            const int block_size = (std::min)(QK4_0, n - offset);

            // 计算最大绝对值（缩放因子）
            float max_abs = 0.0f;
            for (int i = 0; i < block_size; ++i) {
                max_abs = (std::max)(max_abs, std::abs(in[offset + i]));
            }

            // 避免除零
            out[b].d = max_abs / 7.0f;
            if (out[b].d == 0.0f) out[b].d = 1.0f;

            // 量化
            for (int i = 0; i < block_size; ++i) {
                float val = in[offset + i] / out[b].d;
                int8_t q = static_cast<int8_t>(std::round(val)) + 8;
                q = (std::max)(0, (std::min)(15, static_cast<int>(q)));

                if (i % 2 == 0) {
                    out[b].qs[i / 2] = (q & 0x0F);
                } else {
                    out[b].qs[i / 2] |= (q << 4);
                }
            }
        }
    }
};
#pragma pack(pop)

// Q4_1: 非对称 4 位量化，每 32 个元素一个块
// 结构: [float d] [float m] [4位量化值 × 32]
// d: 缩放因子, m: 最小值偏置，实际值 = 量化值 × d + m
static constexpr int QK4_1 = 32;

#pragma pack(push, 1)
struct block_q4_1 {
    float  d;           // 缩放因子
    float  m;           // 最小值偏置
    uint8_t qs[QK4_1 / 2]; // 4位量化值

    // 反量化到 F32 数组
    void dequantize(float* out, int n = QK4_1) const {
        const int count = (std::min)(n, QK4_1);
        for (int i = 0; i < count; ++i) {
            const uint8_t q = qs[i / 2];
            const uint8_t val = (i % 2 == 0)
                ? (q & 0x0F)       // 低4位
                : (q >> 4);        // 高4位
            out[i] = static_cast<float>(val) * d + m;
        }
    }
};
#pragma pack(pop)

// Q8_0: 对称 8 位量化，每 32 个元素一个块
// 结构: [float d] [int8_t 量化值 × 32]
// d: 缩放因子，实际值 = 量化值 × d
static constexpr int QK8_0 = 32;

#pragma pack(push, 1)
struct block_q8_0 {
    float  d;           // 缩放因子
    int8_t qs[QK8_0];  // 8位量化值

    // 反量化到 F32 数组
    void dequantize(float* out, int n = QK8_0) const {
        const int count = (std::min)(n, QK8_0);
        for (int i = 0; i < count; ++i) {
            out[i] = static_cast<float>(qs[i]) * d;
        }
    }

    // 从 F32 数组量化
    static void quantize(const float* in, block_q8_0* out, int n) {
        const int block_count = (n + QK8_0 - 1) / QK8_0;

        for (int b = 0; b < block_count; ++b) {
            const int offset = b * QK8_0;
            const int block_size = (std::min)(QK8_0, n - offset);

            // 计算最大绝对值（缩放因子）
            float max_abs = 0.0f;
            for (int i = 0; i < block_size; ++i) {
                max_abs = (std::max)(max_abs, std::abs(in[offset + i]));
            }

            // 避免除零
            out[b].d = max_abs / 127.0f;
            if (out[b].d == 0.0f) out[b].d = 1.0f;

            // 量化
            for (int i = 0; i < block_size; ++i) {
                float val = in[offset + i] / out[b].d;
                out[b].qs[i] = static_cast<int8_t>(std::round(val));
            }
        }
    }
};
#pragma pack(pop)

// ========== 量化工具函数 ==========

// 获取量化类型的大小（字节数），0 表示变长
inline size_t quantization_type_size(quantization_type type) {
    switch (type) {
        case quantization_type::F32:  return 4;
        case quantization_type::F16:  return 2;
        case quantization_type::Q4_0: return sizeof(block_q4_0);
        case quantization_type::Q4_1: return sizeof(block_q4_1);
        case quantization_type::Q8_0: return sizeof(block_q8_0);
        default:              return 0;
    }
}

// 每个 block 包含的元素数
inline int quantization_block_size(quantization_type type) {
    switch (type) {
        case quantization_type::F32:  return 1;
        case quantization_type::F16:  return 1;
        case quantization_type::Q4_0: return QK4_0;
        case quantization_type::Q4_1: return QK4_1;
        case quantization_type::Q8_0: return QK8_0;
        default:              return 1;
    }
}

// 获取量化数据的总字节数
inline size_t quantized_data_size(quantization_type type, size_t nelements) {
    if (type == quantization_type::F32) return nelements * 4;
    if (type == quantization_type::F16) return nelements * 2;

    const int block_size = quantization_block_size(type);
    const size_t block_count = (nelements + block_size - 1) / block_size;
    return block_count * quantization_type_size(type);
}

// ========== 批量反量化工具 ==========

// 将任意量化类型的张量数据反量化为 F32
// data: 原始量化数据指针
// type: 量化类型
// nelements: 元素总数
// output: 输出的 F32 数组
inline void dequantize_to_f32(const void* data, quantization_type type,
                             size_t nelements, std::vector<float>& output) {
    output.resize(nelements);

    assert(data != nullptr && "dequantize_to_f32: data 指针为空");
    assert(nelements > 0 && "dequantize_to_f32: nelements 为 0");

    switch (type) {
        case quantization_type::F32: {
            // F32 直接拷贝
            assert(output.size() == nelements &&
                   "dequantize F32: output.size() != nelements");
            std::memcpy(output.data(), data, nelements * sizeof(float));
            break;
        }
        case quantization_type::F16: {
            // F16 → F32 转换
            const uint16_t* src = static_cast<const uint16_t*>(data);
            for (size_t i = 0; i < nelements; ++i) {
                // 简单的 F16→F32（IEEE 754 半精度）
                uint16_t h = src[i];
                uint32_t sign = (h >> 15) & 1;
                uint32_t exp = (h >> 10) & 0x1F;
                uint32_t mant = h & 0x3FF;

                uint32_t f32;
                if (exp == 0) {
                    // 次正规数 → 零
                    f32 = sign << 31;
                } else if (exp == 31) {
                    // 无穷/NaN
                    f32 = (sign << 31) | 0x7F800000 | (mant << 13);
                } else {
                    f32 = (sign << 31) | ((exp + 112) << 23) | (mant << 13);
                }
                std::memcpy(&output[i], &f32, sizeof(float));
            }
            break;
        }
        case quantization_type::Q4_0: {
            const size_t block_count = (nelements + QK4_0 - 1) / QK4_0;
            const auto* blocks = static_cast<const block_q4_0*>(data);
            for (size_t b = 0; b < block_count; ++b) {
                const size_t offset = b * QK4_0;
                const int n = (std::min)(static_cast<size_t>(QK4_0),
                                        nelements - offset);
                blocks[b].dequantize(&output[offset], n);
            }
            break;
        }
        case quantization_type::Q4_1: {
            const size_t block_count = (nelements + QK4_1 - 1) / QK4_1;
            const auto* blocks = static_cast<const block_q4_1*>(data);
            for (size_t b = 0; b < block_count; ++b) {
                const size_t offset = b * QK4_1;
                const int n = (std::min)(static_cast<size_t>(QK4_1),
                                        nelements - offset);
                blocks[b].dequantize(&output[offset], n);
            }
            break;
        }
        case quantization_type::Q8_0: {
            const size_t block_count = (nelements + QK8_0 - 1) / QK8_0;
            const auto* blocks = static_cast<const block_q8_0*>(data);
            for (size_t b = 0; b < block_count; ++b) {
                const size_t offset = b * QK8_0;
                const int n = (std::min)(static_cast<size_t>(QK8_0),
                                        nelements - offset);
                blocks[b].dequantize(&output[offset], n);
            }
            break;
        }
        default:
            // 未知类型，输出零
            std::fill(output.begin(), output.end(), 0.0f);
            break;
    }
}

// ========== 批量量化工具 ==========

// 将 F32 数据量化为指定类型
// input: 输入的 F32 数组
// type: 目标量化类型
// output: 输出的量化数据
inline void quantize_from_f32(const std::vector<float>& input,
                             quantization_type type,
                             std::vector<uint8_t>& output) {
    const size_t nelements = input.size();

    switch (type) {
        case quantization_type::F32: {
            // F32 直接拷贝
            output.resize(nelements * sizeof(float));
            assert(output.size() == nelements * sizeof(float) &&
                   "quantize F32: output.size() != nelements * sizeof(float)");
            std::memcpy(output.data(), input.data(), nelements * sizeof(float));
            break;
        }
        case quantization_type::Q4_0: {
            const size_t block_count = (nelements + QK4_0 - 1) / QK4_0;
            output.resize(block_count * sizeof(block_q4_0));
            auto* blocks = reinterpret_cast<block_q4_0*>(output.data());
            block_q4_0::quantize(input.data(), blocks, nelements);
            break;
        }
        case quantization_type::Q8_0: {
            const size_t block_count = (nelements + QK8_0 - 1) / QK8_0;
            output.resize(block_count * sizeof(block_q8_0));
            auto* blocks = reinterpret_cast<block_q8_0*>(output.data());
            block_q8_0::quantize(input.data(), blocks, nelements);
            break;
        }
        default:
            // 不支持的类型
            output.clear();
            break;
    }
}

} // namespace core
} // namespace network
} // namespace AI
