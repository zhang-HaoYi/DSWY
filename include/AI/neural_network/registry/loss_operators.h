// loss_operators.h - 内置损失函数声明
// 提供 MSE / CrossEntropy / Ciou / Dfl / BinaryCrossEntropy / Focal / Huber 等损失实现类
//
// 功能：
// - MseLoss：均方误差
// - CrossEntropyLoss：多分类交叉熵（配合 softmax 使用）
// - CiouLoss：YOLOv8 边界框回归的 CIoU 损失（1-CIoU）
// - DflLoss：YOLOv8 分布聚焦损失（softmax 分布的加权交叉熵）
// - BinaryCrossEntropyLoss：二元交叉熵（用于二分类）
// - FocalLoss：Focal 损失（用于目标检测类别不平衡）
// - HuberLoss：Huber 平滑 L1 损失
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
    std::string format_loss() const override;
};

// 多分类交叉熵损失（配合 softmax 使用，pred 为各类 logits）
class CrossEntropyLoss : public LossBase {
public:
    mylib::result<float> compute(const Tensor& pred, const Tensor& target) override;
    mylib::result<Tensor> gradient(const Tensor& pred, const Tensor& target) override;
    std::string type() const override { return "cross_entropy"; }
    mylib::result<std::string> serialize_config() const override;
    std::string format_loss() const override;
};

// CIoU 边界框回归损失（YOLOv8），pred/target 为 [N,4] 或 [4]（cx,cy,w,h）
class CiouLoss : public LossBase {
public:
    mylib::result<float> compute(const Tensor& pred, const Tensor& target) override;
    mylib::result<Tensor> gradient(const Tensor& pred, const Tensor& target) override;
    std::string type() const override { return "ciou"; }
    mylib::result<std::string> serialize_config() const override;
    std::string format_loss() const override;
};

// 分布聚焦损失（YOLOv8 DFL），pred [N, reg_max]，target [N,1]（连续位置 0..reg_max-1）
class DflLoss : public LossBase {
public:
    mylib::result<float> compute(const Tensor& pred, const Tensor& target) override;
    mylib::result<Tensor> gradient(const Tensor& pred, const Tensor& target) override;
    std::string type() const override { return "dfl"; }
    mylib::result<std::string> serialize_config() const override;
    std::string format_loss() const override;
};

// 二元交叉熵损失
class BinaryCrossEntropyLoss : public LossBase {
public:
    explicit BinaryCrossEntropyLoss(float eps = 1e-7f) : eps_(eps) {}
    mylib::result<float> compute(const Tensor& pred, const Tensor& target) override;
    mylib::result<Tensor> gradient(const Tensor& pred, const Tensor& target) override;
    std::string type() const override { return "binary_cross_entropy"; }
    mylib::result<std::string> serialize_config() const override;
    std::string format_loss() const override;
private:
    float eps_;
};

// Focal Loss（目标检测类别不平衡）
class FocalLoss : public LossBase {
public:
    FocalLoss(float alpha = 0.25f, float gamma = 2.0f) : alpha_(alpha), gamma_(gamma) {}
    mylib::result<float> compute(const Tensor& pred, const Tensor& target) override;
    mylib::result<Tensor> gradient(const Tensor& pred, const Tensor& target) override;
    std::string type() const override { return "focal"; }
    mylib::result<std::string> serialize_config() const override;
    std::string format_loss() const override;
private:
    float alpha_;
    float gamma_;
};

// Huber 平滑 L1 损失
class HuberLoss : public LossBase {
public:
    explicit HuberLoss(float delta = 1.0f) : delta_(delta) {}
    mylib::result<float> compute(const Tensor& pred, const Tensor& target) override;
    mylib::result<Tensor> gradient(const Tensor& pred, const Tensor& target) override;
    std::string type() const override { return "huber"; }
    mylib::result<std::string> serialize_config() const override;
    std::string format_loss() const override;
private:
    float delta_;
};

} // namespace AI::neural_network::operators