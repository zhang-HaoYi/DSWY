// silu_operator.h - SiLU 激活函数算子声明
// 提供 SiluOperator 类声明，继承 OperatorBase 接口
// SiLU(x) = x * sigmoid(x)，逐元素

#pragma once

#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"

namespace AI::neural_network::operators {

// SiLU 激活函数算子（无参数）
class SiluOperator : public OperatorBase {
public:
    SiluOperator() = default;
    ~SiluOperator() override = default;

    // 前向传播：y = x * sigmoid(x)
    mylib::result<Tensor> forward(const Tensor& input) override;

    // 反向传播：dx = dy * (sig + y * (1 - sig))
    mylib::result<Tensor> backward(const Tensor& grad_output) override;

    // 参数列表（SiLU 无参数，返回空）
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

private:
    std::vector<Parameter*> parameters_;     // 空参数列表
    Tensor cached_sigmoid_;                  // 缓存前向 sigmoid(x)，供反向求导
    Tensor cached_output_;                   // 缓存前向输出 y = x * sig，供反向求导
};

} // namespace AI::neural_network::operators
