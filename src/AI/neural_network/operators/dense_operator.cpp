// dense_operator.cpp - 全连接算子实现
// 实现 DenseOperator 的前向传播、反向传播和注册
//
// 当前为桩实现，实际全连接计算在后续任务中完善

#include "AI/neural_network/operators/dense_operator.h"
#include "AI/neural_network/registry/operator_registry.h"

namespace AI::neural_network::operators {

DenseOperator::DenseOperator() = default;

mylib::result<Tensor> DenseOperator::forward(const Tensor& input, const OperatorConfig& config) {
    // 实现全连接前向传播
    // TODO: 实际实现
    return mylib::result<Tensor>::success(input);
}

mylib::result<Tensor> DenseOperator::backward(const Tensor& grad, const OperatorConfig& config) {
    // 实现全连接反向传播
    // TODO: 实际实现
    return mylib::result<Tensor>::success(grad);
}

std::string DenseOperator::type() const { return "dense"; }

size_t DenseOperator::param_count() const { return 0; }

mylib::result<std::string> DenseOperator::serialize() const {
    return mylib::result<std::string>::success("{}");
}

mylib::result<void> DenseOperator::deserialize(const std::string& data) {
    return mylib::result<void>::success();
}

// 静态注册算子
struct DenseRegistrar {
    DenseRegistrar() {
        registry::OperatorRegistry::register_operator("dense",
            []() { return std::make_unique<DenseOperator>(); });
    }
};

static DenseRegistrar dense_registrar;

} // namespace AI::neural_network::operators
