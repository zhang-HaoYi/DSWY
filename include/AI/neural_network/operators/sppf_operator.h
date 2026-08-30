// sppf_operator.h - SPPF 复合算子声明
// 提供 SPPFOperator 类声明，继承 CompositeOperator
//
// SPPF（Spatial Pyramid Pooling - Fast）结构：
//   cv1: Conv2d(in→out, 1×1) + BN + SiLU
//   mp1/mp2/mp3: MaxPool2d(kernel_size, stride=1, padding=kernel_size/2)
//   cv2: Conv2d(out×4→out, 1×1) + BN + SiLU
//
// Forward 逻辑：
//   x0 = cv1(input)
//   x1 = mp1(x0), x2 = mp2(x1), x3 = mp3(x2)
//   output = cv2(cat([x0, x1, x2, x3]))
//
// 设计说明：
// - 由于 forward 涉及分支（x0 同时进入 mp1 和 concat），
//   需要 override forward() 而非使用 CompositeOperator 的默认按序执行
// - 统一 4D [N, C, H, W] 处理：forward 整批 4D，backward 接收并回传 4D 梯度，
//   子算子（Conv2d/BN/SiLU/MaxPool）原生支持 4D batch
// - MaxPool 使用 same padding（stride=1, padding=kernel_size/2）
// - 全程 mylib::result，不抛异常

#pragma once

#include "AI/neural_network/operators/composite_operator.h"

namespace AI::neural_network::operators {

class SPPFOperator : public CompositeOperator {
public:
    SPPFOperator() = default;
    ~SPPFOperator() override = default;

    // 从算子配置读取 in_channels, out_channels, kernel_size 并构建子算子链
    mylib::result<void> setup(const OperatorConfig& config);

    // 前向传播（override：处理分支逻辑和 batch 维度）
    mylib::result<Tensor> forward(const Tensor& input) override;

    // 反向传播：4路分支梯度正确实现
    mylib::result<Tensor> backward(const Tensor& grad_output) override;

    // 获取算子类型
    std::string type() const override;

private:
    int in_channels_ = 0;
    int out_channels_ = 0;
    int kernel_size_ = 5;

    // 子算子指针（供 forward 直接访问）
    std::shared_ptr<OperatorBase> cv1_conv_;
    std::shared_ptr<OperatorBase> cv1_bn_;
    std::shared_ptr<OperatorBase> cv1_silu_;
    std::shared_ptr<OperatorBase> mp1_;
    std::shared_ptr<OperatorBase> mp2_;
    std::shared_ptr<OperatorBase> mp3_;
    std::shared_ptr<OperatorBase> cv2_conv_;
    std::shared_ptr<OperatorBase> cv2_bn_;
    std::shared_ptr<OperatorBase> cv2_silu_;

    // backward 判定缓存（前向各层输出，4D [N,·,H,W]）
    Tensor cached_x0_;  // cv1 输出 [N, out_channels, H, W]
    Tensor cached_x1_;  // mp1 输出
    Tensor cached_x2_;  // mp2 输出
    Tensor cached_x3_;  // mp3 输出
};

} // namespace AI::neural_network::operators
