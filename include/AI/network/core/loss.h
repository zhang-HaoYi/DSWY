// loss.h - 损失函数声明
// 提供各种损失函数及其梯度计算
// 
// 支持的损失函数：
// - MSE（均方误差）
// - Cross Entropy（交叉熵）
// - Binary Cross Entropy（二元交叉熵）
// - MAE（平均绝对误差）
// - Huber Loss（Huber 损失）

#pragma once

#include <vector>
#include <cmath>

#include "../../../message/print.hpp"
#include "aligned_allocator.h"

namespace AI {
namespace network {
namespace core {
namespace loss {

// ========== MSE（均方误差）==========

// 计算 MSE 损失
float mse(const core::aligned_vector<float>& pred, const core::aligned_vector<float>& target);

// 计算 MSE 梯度
core::aligned_vector<float> mse_grad(const core::aligned_vector<float>& pred, const core::aligned_vector<float>& target);

// ========== Cross Entropy（交叉熵）==========

// 计算交叉熵损失
float cross_entropy(const core::aligned_vector<float>& pred, const core::aligned_vector<float>& target);

// 计算交叉熵梯度
core::aligned_vector<float> cross_entropy_grad(const core::aligned_vector<float>& pred, const core::aligned_vector<float>& target);

// 计算 Softmax + 交叉熵损失（用于分类）
float cross_entropy_softmax(const core::aligned_vector<float>& logits, int target_class);

// 计算 Softmax + 交叉熵梯度
core::aligned_vector<float> cross_entropy_softmax_grad(const core::aligned_vector<float>& logits, int target_class);

// ========== Binary Cross Entropy（二元交叉熵）==========

// 计算二元交叉熵损失
float binary_cross_entropy(const core::aligned_vector<float>& pred, const core::aligned_vector<float>& target);

// 计算二元交叉熵梯度
core::aligned_vector<float> binary_cross_entropy_grad(const core::aligned_vector<float>& pred, const core::aligned_vector<float>& target);

// ========== MAE（平均绝对误差）==========

// 计算 MAE 损失
float mae(const core::aligned_vector<float>& pred, const core::aligned_vector<float>& target);

// 计算 MAE 梯度
core::aligned_vector<float> mae_grad(const core::aligned_vector<float>& pred, const core::aligned_vector<float>& target);

// ========== Huber Loss（Huber 损失）==========

// 计算 Huber 损失
float huber_loss(const core::aligned_vector<float>& pred, const core::aligned_vector<float>& target, float delta = 1.0f);

// 计算 Huber 梯度
core::aligned_vector<float> huber_loss_grad(const core::aligned_vector<float>& pred, const core::aligned_vector<float>& target, float delta = 1.0f);

}
}
}
}
