// silu.h - SiLU激活函数（Swish）
// YOLOv8核心激活函数
//
// 功能：
// - SiLU激活函数计算
// - SiLU导数计算
// - 批量计算（CPU/GPU）

#pragma once

#include <cmath>
#include <vector>
#include <algorithm>

namespace AI {
namespace network {
namespace compatible {
namespace yolov8 {
namespace core {

// SiLU激活函数: f(x) = x * sigmoid(x) = x / (1 + e^(-x))
inline float silu(float x) {
    if (x >= 0.0f) {
        return x / (1.0f + std::exp(-x));
    } else {
        float exp_x = std::exp(x);
        return x * exp_x / (1.0f + exp_x);
    }
}

// SiLU导数: f'(x) = silu(x) + sigmoid(x) * (1 - sigmoid(x))
// 简化: f'(x) = sigmoid(x) * (1 + x * (1 - sigmoid(x)))
inline float silu_derivative(float x) {
    float sig = 1.0f / (1.0f + std::exp(-x));
    return sig * (1.0f + x * (1.0f - sig));
}

// 基于输出值的SiLU导数（更高效）
// 当已知 y = silu(x) 时使用
inline float silu_derivative_from_output(float y, float x) {
    float sig = y / x;  // sigmoid(x) = silu(x) / x
    return sig * (1.0f + x * (1.0f - sig));
}

// Hard-SiLU (H-SiLU): 分段线性近似，推理更快
inline float hard_silu(float x) {
    if (x <= -3.0f) {
        return 0.0f;
    } else if (x >= 3.0f) {
        return x;
    } else {
        return x * (x + 3.0f) / 6.0f;
    }
}

// Hard-SiLU导数
inline float hard_silu_derivative(float x) {
    if (x <= -3.0f || x >= 3.0f) {
        return (x >= 3.0f) ? 1.0f : 0.0f;
    } else {
        return (2.0f * x + 3.0f) / 6.0f;
    }
}

// 批量SiLU计算（CPU）
inline void silu_batch_cpu(const float* input, float* output, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        output[i] = silu(input[i]);
    }
}

// 批量SiLU导数计算（CPU）
inline void silu_derivative_batch_cpu(const float* input, float* output, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        output[i] = silu_derivative(input[i]);
    }
}

// 批量Hard-SiLU计算（CPU）
inline void hard_silu_batch_cpu(const float* input, float* output, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        output[i] = hard_silu(input[i]);
    }
}

// 原地SiLU计算
inline void silu_inplace(float* data, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        data[i] = silu(data[i]);
    }
}

// 向量版本
inline std::vector<float> silu_vector(const std::vector<float>& input) {
    std::vector<float> output(input.size());
    silu_batch_cpu(input.data(), output.data(), input.size());
    return output;
}

// Mish激活函数（YOLOv4/v7常用，也支持）
// Mish(x) = x * tanh(softplus(x)) = x * tanh(ln(1 + e^x))
inline float mish(float x) {
    if (x > 20.0f) {
        return x;  // 避免溢出
    }
    float sp = std::log(1.0f + std::exp(x));  // softplus
    return x * std::tanh(sp);
}

// Mish导数
inline float mish_derivative(float x) {
    if (x > 20.0f) {
        return 1.0f;
    }
    float exp_x = std::exp(x);
    float sp = std::log(1.0f + exp_x);
    float tanh_sp = std::tanh(sp);
    float sech_sp_sq = 1.0f - tanh_sp * tanh_sp;
    float sigmoid_x = exp_x / (1.0f + exp_x);
    
    return tanh_sp + x * sech_sp_sq * sigmoid_x;
}

// 激活函数类型枚举（扩展my-lib的activate_type）
enum class yolov8_activation {
    SILU,
    HARD_SILU,
    MISH,
    GELU
};

// GELU激活函数（Transformer常用）
inline float gelu(float x) {
    // GELU(x) = x * Φ(x) ≈ 0.5 * x * (1 + tanh(sqrt(2/π) * (x + 0.044715 * x^3)))
    constexpr float sqrt_2_over_pi = 0.7978845608028654f;
    constexpr float coeff = 0.044715f;
    return 0.5f * x * (1.0f + std::tanh(sqrt_2_over_pi * (x + coeff * x * x * x)));
}

// GELU导数
inline float gelu_derivative(float x) {
    constexpr float sqrt_2_over_pi = 0.7978845608028654f;
    constexpr float coeff = 0.044715f;
    
    float x3 = x * x * x;
    float inner = sqrt_2_over_pi * (x + coeff * x3);
    float tanh_inner = std::tanh(inner);
    float sech_sq = 1.0f - tanh_inner * tanh_inner;
    
    float cdf = 0.5f * (1.0f + tanh_inner);
    float pdf = 0.5f * sech_sq * sqrt_2_over_pi * (1.0f + 3.0f * coeff * x * x);
    
    return cdf + x * pdf;
}

// 统一激活函数接口
inline float activate_yolov8(float x, yolov8_activation type) {
    switch (type) {
        case yolov8_activation::SILU:     return silu(x);
        case yolov8_activation::HARD_SILU: return hard_silu(x);
        case yolov8_activation::MISH:     return mish(x);
        case yolov8_activation::GELU:     return gelu(x);
        default: return x;
    }
}

// 统一激活函数导数接口
inline float activate_yolov8_derivative(float x, yolov8_activation type) {
    switch (type) {
        case yolov8_activation::SILU:     return silu_derivative(x);
        case yolov8_activation::HARD_SILU: return hard_silu_derivative(x);
        case yolov8_activation::MISH:     return mish_derivative(x);
        case yolov8_activation::GELU:     return gelu_derivative(x);
        default: return 1.0f;
    }
}

} // namespace core
} // namespace yolov8
} // namespace compatible
} // namespace network
} // namespace AI
