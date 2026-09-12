// parameter.h - 可训练参数容器
// 供有状态算子和优化器共享的参数表示
//
// 功能：
// - Parameter 持有可训练权重/偏置数据（Tensor）与累计梯度
// - 提供 add_grad_inplace 供反向传播累积梯度
// - 供 Optimizer 读取权重与梯度进行更新

#pragma once

#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/core/aligned_allocator.h"

namespace AI::neural_network {

// 可训练参数容器
class Parameter {
public:
    Parameter() = default;

    // 用数值初始化权重
    explicit Parameter(Tensor value)
        : value_(std::move(value)) {}

    // 访问权重
    const Tensor& value() const { return value_; }
    Tensor& value() { return value_; }

    // 访问梯度（与 value 同长）
    const core::aligned_vector<float>& grad() const { return value_.grad(); }
    core::aligned_vector<float>& grad() { return value_.grad(); }

    // 判断是否有梯度（已累积）
    bool has_grad() const { return value_.has_grad(); }

    // 累积梯度（反向传播调用）
    template <typename Alloc>
    void add_grad_inplace(const std::vector<float, Alloc>& dw) {
        value_.add_grad_inplace(dw);
    }

    // 零梯度
    void zero_grad() {
        value_.grad().assign(value_.values().size(), 0.0f);
    }

    // 更新权重（优化器回调）：param -= delta
    // 每次更新递增版本号，供 GPU 权重驻留缓存判断是否需要重传
    template <typename Alloc>
    void dec_inplace(const std::vector<float, Alloc>& delta) {
        auto& v = value_.values();
        size_t n = std::min(v.size(), delta.size());
        for (size_t i = 0; i < n; ++i) {
            v[i] -= delta[i];
        }
        ++version_;
    }

    // 权重版本号（优化器更新/显式置脏时递增）
    uint64_t version() const { return version_; }

    // 显式置脏：绕过 dec_inplace 直接改写权重后调用（如外部加载权重）
    void touch() { ++version_; }

private:
    Tensor value_;  // 权重数据
    uint64_t version_ = 0;  // 权重版本号（每次优化器更新递增）
};

} // namespace AI::neural_network