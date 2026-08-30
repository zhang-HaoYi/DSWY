// silu_operator.cpp - SiLU 激活函数算子实现
// 实现 SiluOperator 的前向传播、反向传播和注册
//
// SiLU(x) = x * sigmoid(x)，逐元素
// 反向：dx = dy * (sig + y * (1 - sig))，其中 sig = sigmoid(x), y = x * sig
//
// 实现说明：
// - 前向缓存 sigmoid(x) 和输出 y，供反向使用
// - 激活无参数，parameters() 返回空

#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/registry/operator_registry.h"
#include <cmath>

namespace AI::neural_network::operators {

const std::vector<Parameter*>& SiluOperator::parameters() {
    return parameters_;
}

mylib::result<Tensor> SiluOperator::forward(const Tensor& input) {
    // 缓存 sigmoid(x)
    cached_sigmoid_ = Tensor(input.shape());
    Tensor out(input.shape());

    for (size_t i = 0; i < input.size(); ++i) {
        float x = input.data()[i];
        float sig = 1.0f / (1.0f + std::exp(-x));
        cached_sigmoid_.data()[i] = sig;
        out.data()[i] = x * sig;
    }

    // 缓存输出
    cached_output_ = out;

    return mylib::result<Tensor>::success(std::move(out));
}

mylib::result<Tensor> SiluOperator::backward(const Tensor& grad_output) {
    Tensor dx(grad_output.shape());

    for (size_t i = 0; i < grad_output.size(); ++i) {
        float g = grad_output.data()[i];
        float sig = cached_sigmoid_.data()[i];
        float y = cached_output_.data()[i];
        // dx = dy * (sig + y * (1 - sig))
        dx.data()[i] = g * (sig + y * (1.0f - sig));
    }

    return mylib::result<Tensor>::success(std::move(dx));
}

std::string SiluOperator::type() const { return "silu"; }

mylib::result<std::string> SiluOperator::serialize() const {
    return mylib::result<std::string>::success("{}");
}

mylib::result<void> SiluOperator::deserialize(const std::string& /*data*/) {
    return mylib::result<void>::success();
}

// 静态注册 SiLU 算子
namespace {
struct SiluRelay {
    SiluRelay() {
        registry::OperatorRegistry::register_operator("silu",
            []() -> std::unique_ptr<OperatorBase> {
                return std::make_unique<SiluOperator>();
            });
    }
};
static SiluRelay silu_relay;
}

} // namespace AI::neural_network::operators
