// composite_operator.cpp - 复合算子基类实现
// 实现 CompositeOperator 的默认前向/反向传播、参数收集和子算子管理
//
// 实现要点：
// - forward：依次执行 subs_[0] → subs_[1] → ... → subs_[n-1]，将前一个输出作为下一个输入
// - backward：逆序执行 subs_[n-1] → ... → subs_[0]，将后一个梯度传回前一个
// - parameters：首次调用时递归收集所有子算子的参数，缓存到 all_params_
// - create_sub：通过 OperatorRegistry::create 创建算子，dynamic_cast 到具体类型调用 setup
// - init_params：递归调用所有子算子的 init_params
// - serialize/deserialize：返回 failure（复合算子不直接序列化）

#include "AI/neural_network/operators/composite_operator.h"
#include "AI/neural_network/registry/operator_registry.h"

// 具体算子头文件（供 dynamic_cast + setup 调用）
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/dense_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"

#include <string>
#include <random>

namespace AI::neural_network::operators {

// ==============================================================================
// 子算子链访问
// ==============================================================================

const std::vector<std::shared_ptr<OperatorBase>>& CompositeOperator::sub_operators() const {
    return subs_;
}

// ==============================================================================
// 默认 forward：按序执行子算子链
// ==============================================================================

mylib::result<Tensor> CompositeOperator::forward(const Tensor& input) {
    if (subs_.empty()) {
        // 空链：直接返回输入副本
        return mylib::result<Tensor>::success(input);
    }

    auto result = subs_[0]->forward(input);
    if (!result.ok()) {
        return mylib::result<Tensor>::failure(
            result.error(),
            "CompositeOperator::forward: 子算子[" + subs_[0]->type() + "] forward 失败: "
            + result.error_string());
    }

    for (size_t i = 1; i < subs_.size(); ++i) {
        result = subs_[i]->forward(result.value());
        if (!result.ok()) {
            return mylib::result<Tensor>::failure(
                result.error(),
                "CompositeOperator::forward: 子算子[" + subs_[i]->type() + "] forward 失败: "
                + result.error_string());
        }
    }

    return result;
}

// ==============================================================================
// 默认 backward：逆序执行子算子链
// ==============================================================================

mylib::result<Tensor> CompositeOperator::backward(const Tensor& grad_output) {
    if (subs_.empty()) {
        return mylib::result<Tensor>::success(grad_output);
    }

    auto result = subs_.back()->backward(grad_output);
    if (!result.ok()) {
        return mylib::result<Tensor>::failure(
            result.error(),
            "CompositeOperator::backward: 子算子[" + subs_.back()->type() + "] backward 失败: "
            + result.error_string());
    }

    for (int i = static_cast<int>(subs_.size()) - 2; i >= 0; --i) {
        result = subs_[static_cast<size_t>(i)]->backward(result.value());
        if (!result.ok()) {
            return mylib::result<Tensor>::failure(
                result.error(),
                "CompositeOperator::backward: 子算子[" + subs_[static_cast<size_t>(i)]->type()
                + "] backward 失败: " + result.error_string());
        }
    }

    return result;
}

// ==============================================================================
// 参数递归收集（首次调用时缓存）
// ==============================================================================

const std::vector<Parameter*>& CompositeOperator::parameters() {
    if (!params_collected_) {
        all_params_.clear();
        for (auto& op : subs_) {
            const auto& op_params = op->parameters();
            all_params_.insert(all_params_.end(), op_params.begin(), op_params.end());
        }
        params_collected_ = true;
    }
    return all_params_;
}

// ==============================================================================
// 算子类型
// ==============================================================================

std::string CompositeOperator::type() const { return "composite"; }

// ==============================================================================
// 级联设置训练/推理模式到所有子算子
// ==============================================================================

void CompositeOperator::set_training(bool training) {
    for (auto& sub : subs_) {
        sub->set_training(training);
    }
}

// ==============================================================================
// 参数初始化：递归调用所有子算子
// ==============================================================================

mylib::result<void> CompositeOperator::init_params(std::mt19937& rng) {
    for (auto& op : subs_) {
        auto result = op->init_params(rng);
        if (!result.ok()) {
            return mylib::result<void>::failure(
                result.error(),
                "CompositeOperator::init_params: 子算子[" + op->type() + "] 初始化失败: "
                + result.error_string());
        }
    }
    return mylib::result<void>::success();
}

// ==============================================================================
// 序列化/反序列化（复合算子不直接序列化）
// ==============================================================================

mylib::result<std::string> CompositeOperator::serialize() const {
    return mylib::result<std::string>::failure(
        mylib::error_code::unsupported,
        "CompositeOperator::serialize: 复合算子不支持直接序列化");
}

mylib::result<void> CompositeOperator::deserialize(const std::string& /*data*/) {
    return mylib::result<void>::failure(
        mylib::error_code::unsupported,
        "CompositeOperator::deserialize: 复合算子不支持直接反序列化");
}

// ==============================================================================
// 子算子管理
// ==============================================================================

void CompositeOperator::add_sub_operator(std::shared_ptr<OperatorBase> op) {
    subs_.push_back(std::move(op));
    params_collected_ = false;  // 参数列表需要重新收集
}

mylib::result<std::shared_ptr<OperatorBase>> CompositeOperator::create_sub(
    const std::string& type, const OperatorConfig& config)
{
    // 通过注册表创建算子
    auto create_result = registry::OperatorRegistry::create(type);
    if (!create_result.ok()) {
        return mylib::result<std::shared_ptr<OperatorBase>>::failure(
            create_result.error(),
            "CompositeOperator::create_sub: 创建算子 [" + type + "] 失败: "
            + create_result.error_string());
    }

    auto op = create_result.value();

    // 对有 setup() 的算子类型，dynamic_cast 后调用 setup(config)
    if (type == "conv2d") {
        auto* conv = dynamic_cast<Conv2dOperator*>(op.get());
        if (conv) {
            auto setup_result = conv->setup(config);
            if (!setup_result.ok()) {
                return mylib::result<std::shared_ptr<OperatorBase>>::failure(
                    setup_result.error(),
                    "CompositeOperator::create_sub: conv2d setup 失败: "
                    + setup_result.error_string());
            }
        }
    } else if (type == "batch_norm") {
        auto* bn = dynamic_cast<BatchNormOperator*>(op.get());
        if (bn) {
            auto setup_result = bn->setup(config);
            if (!setup_result.ok()) {
                return mylib::result<std::shared_ptr<OperatorBase>>::failure(
                    setup_result.error(),
                    "CompositeOperator::create_sub: batch_norm setup 失败: "
                    + setup_result.error_string());
            }
        }
    } else if (type == "dense") {
        auto* dense = dynamic_cast<DenseOperator*>(op.get());
        if (dense) {
            auto setup_result = dense->setup(config);
            if (!setup_result.ok()) {
                return mylib::result<std::shared_ptr<OperatorBase>>::failure(
                    setup_result.error(),
                    "CompositeOperator::create_sub: dense setup 失败: "
                    + setup_result.error_string());
            }
        }
    }
    // relu, sigmoid, silu, max_pool2d, avg_pool2d, upsample, concat
    // 无需 setup，使用默认构造参数即可

    return mylib::result<std::shared_ptr<OperatorBase>>::success(std::move(op));
}

} // namespace AI::neural_network::operators
