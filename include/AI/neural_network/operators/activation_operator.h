// activation_operator.h - 激活函数算子声明
// 提供 ActivationOperator 类声明，继承 OperatorBase 接口
// 支持 ReLU、Sigmoid 等激活函数类型

#pragma once

#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"

namespace AI::neural_network::operators {

// 激活函数类型枚举
enum class ActivationType {
    RELU,
    SIGMOID,
    TANH,
    LEAKY_RELU
};

// 激活函数算子（无参数）
class ActivationOperator : public OperatorBase {
public:
    explicit ActivationOperator(ActivationType type);
    ~ActivationOperator() override = default;

    // 前向传播
    mylib::result<Tensor> forward(const Tensor& input) override;

    // 反向传播
    mylib::result<Tensor> backward(const Tensor& grad_output) override;

    // 参数列表（激活无参数，返回空）
    const std::vector<Parameter*>& parameters() override;

    // 获取算子类型
    std::string type() const override;

    // 参数初始化（无参数，直接成功）
    mylib::result<void> init_params(std::mt19937& /*rng*/) override {
        return mylib::result<void>::success();
    }

    // 序列化/反序列化
    mylib::result<std::string> serialize() const override;
    mylib::result<void> deserialize(const std::string& data) override;

    // 获取激活函数类型
    ActivationType activation_type() const { return activation_type_; }

private:
    ActivationType activation_type_;
    std::vector<Parameter*> parameters_;  // 空参数列表
    Tensor cached_input_;                 // 缓存前向输入，供反向求导
};

} // namespace AI::neural_network::operators
