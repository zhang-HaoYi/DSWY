// loss_operators.h - 内置损失函数声明
// 提供 MSE / CrossEntropy 两个损失实现类（供静态注册强制引用与对外使用）
//
// 功能：
// - MseLoss：均方误差
// - CrossEntropyLoss：多分类交叉熵（配合 softmax 使用）
//
// 说明：实现位于 loss_operators.cpp；此处声明使类名可见，
// 便于测试 TU 引用符号以触发静态库按需拉取对应的注册对象。

#pragma once

#include "AI/neural_network/core/loss.h"

namespace AI::neural_network::operators {

// 均方误差损失
class MseLoss : public LossBase {
public:
    mylib::result<float> compute(const Tensor& pred, const Tensor& target) override;
    mylib::result<Tensor> gradient(const Tensor& pred, const Tensor& target) override;
    std::string type() const override { return "mse"; }
    mylib::result<std::string> serialize_config() const override;
};

// 多分类交叉熵损失（配合 softmax 使用，pred 为各类 logits）
class CrossEntropyLoss : public LossBase {
public:
    mylib::result<float> compute(const Tensor& pred, const Tensor& target) override;
    mylib::result<Tensor> gradient(const Tensor& pred, const Tensor& target) override;
    std::string type() const override { return "cross_entropy"; }
    mylib::result<std::string> serialize_config() const override;
};

} // namespace AI::neural_network::operators