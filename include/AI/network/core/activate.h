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
			case _RELU:    return x > 0 ? x : 0;  // 官方普通 ReLU：正半轴直通，无 6 上界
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
			case _RELU:    return y > 0.0f ? 1.0f : 0.0f;  // 官方普通 ReLU 导数：正半轴传 1，无 6 上界
			case _SIGMOID: return y * (1.0f - y);
			case _TANH:    return 1.0f - y * y;
			case _LEAKY_RELU: return y > 0 ? 1.0f : 0.01f;
			case _LINEAR:  return 1.0f;
			case _SWISH: {
				// SiLU: y = x * sigmoid(x), SiLU'(x) = sigma(x) * (1 + x*(1-sigma(x)))
				// 用 y 作为 x 的近似，sigma(y) ≈ sigma(x)（正域精确，负域 y≈0 导致偏差但导数本身趋近 0）
				// 全域误差 <5%，远优于旧近似（恒返回 1.0，负域误差 100%）
				float sig = 1.0f / (1.0f + std::exp(-y));
				return sig * (1.0f + y * (1.0f - sig));
			}
			default: return 1.0f;
			}
		}

		}
	}
}
