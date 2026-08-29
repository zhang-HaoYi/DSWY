// conv2d_operator.h - 卷积算子声明
// 提供 Conv2dOperator 类声明，继承 OperatorBase 接口

#pragma once

#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"

namespace AI::neural_network::operators {

// 卷积算子
class Conv2dOperator : public OperatorBase {
public:
    Conv2dOperator();
    ~Conv2dOperator() override = default;

    // 前向传播
    mylib::result<Tensor> forward(const Tensor& input, const OperatorConfig& config) override;

    // 反向传播
    mylib::result<Tensor> backward(const Tensor& grad, const OperatorConfig& config) override;

    // 获取算子类型
    std::string type() const override;

    // 获取参数数量
    size_t param_count() const override;

    // 序列化/反序列化
    mylib::result<std::string> serialize() const override;
    mylib::result<void> deserialize(const std::string& data) override;
};

} // namespace AI::neural_network::operators
