// activation_operator.cpp - 激活函数算子实现
// 实现 ActivationOperator 的前向传播、反向传播和注册
//
// 支持 ReLU、Sigmoid 等激活函数类型
//
// 实现说明：
// - ReLU 使用官方普通 ReLU（无上界），前反向导数一致
// - 前向缓存输入（输入侧梯度需要），回收于下一次前向
// - 激活无参数，parameters() 返回空

#include "AI/neural_network/operators/activation_operator.h"
#include "AI/neural_network/registry/operator_registry.h"
#include <cmath>

namespace AI::neural_network::operators {

ActivationOperator::ActivationOperator(ActivationType type)
    : activation_type_(type) {}

const std::vector<Parameter*>& ActivationOperator::parameters() {
    return parameters_;
}

mylib::result<Tensor> ActivationOperator::forward(const Tensor& input) {
    cached_input_ = input;
    Tensor out(input.shape());
    for (size_t i = 0; i < input.size(); ++i) {
        float x = input.data()[i];
        switch (activation_type_) {
            case ActivationType::RELU:
                out.data()[i] = x > 0.0f ? x : 0.0f;
                break;
            case ActivationType::SIGMOID:
                out.data()[i] = 1.0f / (1.0f + std::exp(-x));
                break;
            case ActivationType::TANH:
                out.data()[i] = std::tanh(x);
                break;
            case ActivationType::LEAKY_RELU:
                out.data()[i] = x > 0.0f ? x : 0.01f * x;
                break;
        }
    }
    return mylib::result<Tensor>::success(std::move(out));
}

mylib::result<Tensor> ActivationOperator::backward(const Tensor& grad_output) {
    Tensor dx(grad_output.shape());
    const float* x = cached_input_.data();
    for (size_t i = 0; i < grad_output.size(); ++i) {
        float g = grad_output.data()[i];
        float xi = x ? x[i] : 0.0f;
        switch (activation_type_) {
            case ActivationType::RELU:
                dx.data()[i] = (xi > 0.0f) ? g : 0.0f;
                break;
            case ActivationType::SIGMOID: {
                float s = 1.0f / (1.0f + std::exp(-xi));
                dx.data()[i] = g * s * (1.0f - s);
                break;
            }
            case ActivationType::TANH: {
                float t = std::tanh(xi);
                dx.data()[i] = g * (1.0f - t * t);
                break;
            }
            case ActivationType::LEAKY_RELU:
                dx.data()[i] = (xi > 0.0f) ? g : 0.01f * g;
                break;
        }
    }
    return mylib::result<Tensor>::success(std::move(dx));
}

std::string ActivationOperator::type() const { return "activation"; }

mylib::result<std::string> ActivationOperator::serialize() const {
    return mylib::result<std::string>::success("{}");
}

mylib::result<void> ActivationOperator::deserialize(const std::string& /*data*/) {
    return mylib::result<void>::success();
}

// 静态注册ReLU算子
struct ReLURelay {
    ReLURelay() {
        registry::OperatorRegistry::register_operator("relu",
            []() { return std::make_unique<ActivationOperator>(ActivationType::RELU); });
    }
};

static ReLURelay relu_relay;

// 静态注册Sigmoid算子
struct SigmoidRelay {
    SigmoidRelay() {
        registry::OperatorRegistry::register_operator("sigmoid",
            []() { return std::make_unique<ActivationOperator>(ActivationType::SIGMOID); });
    }
};

static SigmoidRelay sigmoid_relay;

} // namespace AI::neural_network::operators