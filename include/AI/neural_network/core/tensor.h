// tensor.h - 神经网络模块 Tensor 基础类型
// 提供神经网络训练/推理所需的通用张量表示
//
// 功能：
// - Tensor 类（维度管理、数据存储、梯度字段）
// - 形状操作：reshape / flatten
// - 基础数学运算：逐元素 / 点积 / 归约 / 剪裁 / 倒数 / 开方（供优化器与损失使用）
// - 全程 mylib::result，不抛异常
//
// 设计约束：
// - 极简、覆盖优化器（clip/sqrt/reciprocal）与损失（sum/dot/逐元素）所需即可
// - 不引入惰性求值/自动微分；梯度由 Trainer/算子显式写入 grad_

#pragma once

#include <vector>
#include <cstddef>
#include <cstdint>
#include <string>
#include <numeric>
#include <algorithm>
#include <cmath>
#include "mylib/result.hpp"
#include "AI/neural_network/core/aligned_allocator.h"
#include "AI/neural_network/core/layout.h"

namespace AI::neural_network {

// 神经网络张量类型
class Tensor {
public:
    Tensor() = default;

    // 从维度创建空张量
    explicit Tensor(const std::vector<size_t>& shape)
        : shape_(shape), data_(compute_size(shape), 0.0f) {}

    // 从维度和数据创建张量（兼容 std::vector 和 aligned_vector）
    template <typename Alloc>
    Tensor(const std::vector<size_t>& shape, const std::vector<float, Alloc>& data)
        : shape_(shape), data_(data.begin(), data.end()) {
        size_t expected = compute_size(shape);
        if (data_.size() != expected) {
            data_.resize(expected, 0.0f);
        }
    }

    // 从维度和 initializer_list 创建张量（模板构造函数无法从 initializer_list 推导类型）
    Tensor(const std::vector<size_t>& shape, std::initializer_list<float> data)
        : shape_(shape), data_(data.begin(), data.end()) {
        size_t expected = compute_size(shape);
        if (data_.size() != expected) {
            data_.resize(expected, 0.0f);
        }
    }

    // ─── 维度访问 ───
    const std::vector<size_t>& shape() const { return shape_; }
    size_t ndim() const { return shape_.size(); }
    size_t size() const { return data_.size(); }
    size_t dim(size_t index) const {
        return index < shape_.size() ? shape_[index] : 0;
    }

    // ─── 数据访问 ───
    const float* data() const { return data_.data(); }
    float* data() { return data_.data(); }
    const core::aligned_vector<float>& values() const { return data_; }
    core::aligned_vector<float>& values() { return data_; }

    // ─── 梯度字段 ───
    bool has_grad() const { return !grad_.empty(); }
    // 清空梯度
    void zero_grad() { grad_.clear(); }
    // 设置梯度（要求 grad 元数与本张量一致，不一致则截断/补零）
    mylib::result<void> set_grad(const Tensor& g) {
        if (g.shape() != shape_) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "set_grad: 梯度形状与张量不一致");
        }
        grad_ = g.values();
        return mylib::result<void>::success();
    }
    // 设置梯度（从扁平数组，兼容 std::vector 和 aligned_vector）
    template <typename Alloc>
    void set_grad(const std::vector<float, Alloc>& g) {
        grad_ = core::aligned_vector<float>(g.begin(), g.end());
        if (grad_.size() != data_.size()) {
            grad_.resize(data_.size(), 0.0f);
        }
    }
    const core::aligned_vector<float>& grad() const { return grad_; }
    core::aligned_vector<float>& grad() { return grad_; }
    // 原地累加梯度（bias 到累加，供多训练批/分块反向使用）
    template <typename Alloc>
    void add_grad_inplace(const std::vector<float, Alloc>& dw) {
        if (grad_.size() != data_.size()) {
            grad_.resize(data_.size(), 0.0f);
        }
        size_t n = std::min(grad_.size(), dw.size());
        for (size_t i = 0; i < n; ++i) {
            grad_[i] += dw[i];
        }
    }

    // ─── 形状操作 ───
    // 改变形状（元数必须不变）
    mylib::result<void> reshape(const std::vector<size_t>& shape) {
        size_t new_n = compute_size(shape);
        if (new_n != data_.size()) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "reshape: 元数不一致");
        }
        shape_ = shape;
        return mylib::result<void>::success();
    }

    // 展平成一维张量
    Tensor flatten() const {
        return Tensor({data_.size()}, data_);
    }

    // ─── 基础数学运算 ───
    // 逐元素加法（形状必须广播一致，本轮要求完全相同）
    mylib::result<Tensor> add(const Tensor& rhs) const {
        if (shape_ != rhs.shape_) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "add: 形状不一致");
        }
        Tensor out(shape_);
        for (size_t i = 0; i < data_.size(); ++i) {
            out.data_[i] = data_[i] + rhs.data_[i];
        }
        return mylib::result<Tensor>::success(std::move(out));
    }

    // 逐元素乘法（形状必须一致）
    mylib::result<Tensor> mul(const Tensor& rhs) const {
        if (shape_ != rhs.shape_) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "mul: 形状不一致");
        }
        Tensor out(shape_);
        for (size_t i = 0; i < data_.size(); ++i) {
            out.data_[i] = data_[i] * rhs.data_[i];
        }
        return mylib::result<Tensor>::success(std::move(out));
    }

    // 标量缩放
    Tensor scale(float s) const {
        Tensor out(shape_);
        for (size_t i = 0; i < data_.size(); ++i) {
            out.data_[i] = data_[i] * s;
        }
        return out;
    }

    // 逐元素加法（原地）
    // P1-B（2026-10-20）：守卫收紧为与 add 完全同条件（仅 shape_ 不同即拒绝）——
    // 旧条件「形状不同 且 元数不同」会放行同元数异形状（如 {2,3}+{3,2}），与 add
    // 的拒绝行为分叉；merge 点以「add_inplace 失败 ≡ add 失败」为位级正确前提。
    // 累加式 data_[i] += rhs.data_[i] 与 add 的 data_[i] + rhs.data_[i] 逐元素同序。
    mylib::result<void> add_inplace(const Tensor& rhs) {
        if (shape_ != rhs.shape_) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "add_inplace: 形状不一致");
        }
        for (size_t i = 0; i < data_.size(); ++i) {
            data_[i] += rhs.data_[i];
        }
        return mylib::result<void>::success();
    }

    // 逐元素乘法（原地）
    mylib::result<void> mul_inplace(const Tensor& rhs) {
        if (shape_ != rhs.shape_ && data_.size() != rhs.data_.size()) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "mul_inplace: 形状不一致");
        }
        for (size_t i = 0; i < data_.size(); ++i) {
            data_[i] *= rhs.data_[i];
        }
        return mylib::result<void>::success();
    }

    // 一维点积（形状必须是长度相等的向量）
    mylib::result<float> dot(const Tensor& rhs) const {
        if (data_.size() != rhs.data_.size()) {
            return mylib::result<float>::failure(
                mylib::error_code::invalid_argument,
                "dot: 长度不一致");
        }
        float acc = 0.0f;
        for (size_t i = 0; i < data_.size(); ++i) {
            acc += data_[i] * rhs.data_[i];
        }
        return mylib::result<float>::success(acc);
    }

    // 求和
    float sum() const {
        return std::accumulate(data_.begin(), data_.end(), 0.0f);
    }

    // 逐元素绝对值
    Tensor abs() const {
        Tensor out(shape_);
        for (size_t i = 0; i < data_.size(); ++i) {
            out.data_[i] = std::fabs(data_[i]);
        }
        return out;
    }

    // 逐元素剪裁到 [lo, hi]
    Tensor clip(float lo, float hi) const {
        Tensor out(shape_);
        for (size_t i = 0; i < data_.size(); ++i) {
            out.data_[i] = std::fmax(lo, std::fmin(hi, data_[i]));
        }
        return out;
    }

    // 安全倒数：1/(x+eps)，避免除以 0
    Tensor reciprocal_safe(float eps = 1e-8f) const {
        Tensor out(shape_);
        for (size_t i = 0; i < data_.size(); ++i) {
            out.data_[i] = 1.0f / (data_[i] + eps);
        }
        return out;
    }

    // 逐元素 sqrt(x+eps)，避免负值/0 导致 NaN
    Tensor sqrt_add_eps(float eps = 1e-8f) const {
        Tensor out(shape_);
        for (size_t i = 0; i < data_.size(); ++i) {
            out.data_[i] = std::sqrt(std::fmax(0.0f, data_[i]) + eps);
        }
        return out;
    }

    // ─── 形状变换：unsqueeze / squeeze ───
    // 在指定维度插入大小为 1 的维度（不移动数据，仅改变形状）
    Tensor unsqueeze(size_t dim) const {
        std::vector<size_t> new_shape;
        for (size_t i = 0; i <= shape_.size(); ++i) {
            if (i == dim) {
                new_shape.push_back(1);
            }
            if (i < shape_.size()) {
                new_shape.push_back(shape_[i]);
            }
        }
        Tensor out(new_shape);
        if (!data_.empty()) {
            std::copy(data_.begin(), data_.end(), out.data());
        }
        return out;
    }

    // 移除指定维度（该维度大小必须为 1，否则返回自身）
    Tensor squeeze(size_t dim) const {
        if (dim < shape_.size() && shape_[dim] == 1) {
            std::vector<size_t> new_shape;
            for (size_t i = 0; i < shape_.size(); ++i) {
                if (i != dim) {
                    new_shape.push_back(shape_[i]);
                }
            }
            Tensor out(new_shape);
            if (!data_.empty()) {
                std::copy(data_.begin(), data_.end(), out.data());
            }
            return out;
        }
        return *this;
    }

    // 计算元素总数
    static size_t compute_size(const std::vector<size_t>& shape) {
        if (shape.empty()) return 0;
        size_t n = 1;
        for (auto d : shape) n *= d;
        return n;
    }

private:
    std::vector<size_t> shape_;                    // 维度
    core::aligned_vector<float> data_;             // 数据（动态对齐）
    core::aligned_vector<float> grad_;             // 梯度（动态对齐）
    LayoutKind layout_ = LayoutKind::image;        // 布局类型（默认 image，供 CPU 链路传播布局信息）

public:
    // ─── 布局访问 ───
    // 布局：image（[B,C,H,W]，默认）或 sequence（[B,T,C]）
    LayoutKind layout() const { return layout_; }
    void set_layout(LayoutKind lk) { layout_ = lk; }
};

} // namespace AI::neural_network