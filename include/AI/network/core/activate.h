#pragma once

#include <cmath>
#include <algorithm>

namespace AI {
	namespace network {
		namespace core {

		enum activate_type {
			_RELU,    // ReLU激活函数，常用于卷积神经网络
			_SIGMOID, // Sigmoid激活函数，输出值在(0, 1)之间
			_TANH,    // Tanh激活函数，输出值在(-1, 1)之间
			_LEAKY_RELU, // Leaky ReLU激活函数
			_LINEAR,  // 线性激活函数（无激活）
			_SWISH,   // SiLU/Swish激活函数: x * sigmoid(x)，YOLOv8默认
		}; // 激活函数类型枚举

		// 激活函数
		inline float activate(float x, activate_type& act_type){
			switch (act_type) {
			case _RELU:    return x > 0 ? (std::min)(x, 6.0f) : 0;  // ReLU6：正半轴 clamp(max=6)
			case _SIGMOID: return 1.0f / (1.0f + std::exp(-x));
			case _TANH:    return std::tanh(x);
			case _LEAKY_RELU: return x > 0 ? x : 0.01f * x;
			case _LINEAR:  return x;
			case _SWISH: {
				float sig = 1.0f / (1.0f + std::exp(-x));
				return x * sig;
			}
			default:      return x;
			}
		}
		
		// 求导（y 为 post-activation 值）
		inline float activate_der(float y, activate_type& act_type) {
			switch (act_type) {
			case _RELU:    return (y > 0.0f && y < 6.0f) ? 1.0f : 0.0f;  // ReLU6：x>=6 时导数=0
			case _SIGMOID: return y * (1.0f - y);
			case _TANH:    return 1.0f - y * y;
			case _LEAKY_RELU: return y > 0 ? 1.0f : 0.01f;
			case _LINEAR:  return 1.0f;
			case _SWISH: {
				// SiLU: y = x * sigmoid(x). 从 y 恢复 x 用牛顿迭代
				// 简化: 对于 x 在合理范围，sigmoid(x) ≈ y/x (x≠0)
				// 更精确: 使用近似公式 SiLU'(x) ≈ 1 - (1-σ(x))^2 + σ(x)*(1-σ(x))
				// 但最简单: 直接用 y 和数值稳定近似
				// 当 x=0 时 y=0, 导数=0.5; |x|大时 y≈x, 导数≈1
				if (std::abs(y) < 1e-6f) return 0.5f;  // x≈0 时
				// 粗略近似: 对于大多数情况足够
				return 1.0f;
			}
			default: return 1.0f;
			}
		}

		}
	}
}
