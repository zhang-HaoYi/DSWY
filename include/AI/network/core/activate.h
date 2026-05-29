#pragma once

#include <cmath>

namespace AI {
	namespace network {
		namespace core {

		enum activate_type {
			_RELU,    // ReLU激活函数，常用于卷积神经网络
			_SIGMOID, // Sigmoid激活函数，输出值在(0, 1)之间
			_TANH,    // Tanh激活函数，输出值在(-1, 1)之间
			_LEAKY_RELU, // Leaky ReLU激活函数
			_LINEAR,  // 线性激活函数（无激活）
		}; // 激活函数类型枚举

		// 激活函数
		inline float activate(float x, activate_type& act_type){
			switch (act_type) {
			case _RELU:    return x > 0 ? x : 0;
			case _SIGMOID: return 1.0f / (1.0f + std::exp(-x));
			case _TANH:    return std::tanh(x);
			case _LEAKY_RELU: return x > 0 ? x : 0.01f * x;
			case _LINEAR:  return x;
			default:      return x;
			}
		}
		
		// 求导
		inline float activate_der(float y, activate_type& act_type) {
			// y 为激活后的值，便于高效计算（如 sigmoid: y*(1-y)）
			switch (act_type) {
			case _RELU:	return y > 0 ? 1.0f : 0.0f;
			case _SIGMOID: return y * (1.0f - y);
			case _TANH:	return 1.0f - y * y;
			case _LEAKY_RELU: return y > 0 ? 1.0f : 0.01f;
			case _LINEAR:  return 1.0f;
			default:	return 1.0f;
			}
		}

		}
	}
}
