// activation_operator.cpp - 激活函数算子实现
// 实现 ActivationOperator 的前向传播、反向传播和注册
//
// 支持 ReLU、Sigmoid 等激活函数类型
// 当前为桩实现，实际激活函数计算在后续任务中完善

#include "AI/neural_network/operators/activation_operator.h"
#include "AI/neural_network/registry/operator_registry.h"

namespace AI::neural_network::operators {

ActivationOperator::ActivationOperator(ActivationType type) : activation_type_(type) {}

mylib::result<Tensor> ActivationOperator::forward(const Tensor& input, const OperatorConfig& config) {
    // 实现激活函数前向传播
    // TODO: 实际实现
    return mylib::result<Tensor>::success(input);
}

mylib::result<Tensor> ActivationOperator::backward(const Tensor& grad, const OperatorConfig& config) {
    // 实现激活函数反向传播
    // TODO: 实际实现
    return mylib::result<Tensor>::success(grad);
}

std::string ActivationOperator::type() const { return "activation"; }

size_t ActivationOperator::param_count() const { return 0; }

mylib::result<std::string> ActivationOperator::serialize() const {
    return mylib::result<std::string>::success("{}");
}

mylib::result<void> ActivationOperator::deserialize(const std::string& data) {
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
