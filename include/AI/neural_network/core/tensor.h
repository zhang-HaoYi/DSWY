// tensor.h - 神经网络模块 Tensor 基础类型
// 提供最小化的张量表示，供算子接口和注册表使用
//
// 功能：
// - Tensor 类（维度管理、基本数据存储）
// - 供 OperatorBase 接口和算子实现使用的通用张量类型
//
// 注：完整的张量操作（reshape、transpose 等）在后续任务中实现
// 当前仅提供算子接口编译所需的最小类型定义

#pragma once

#include <vector>
#include <cstddef>
#include <cstdint>
#include <string>
#include <numeric>
#include <algorithm>

namespace AI::neural_network {

// 神经网络张量类型
class Tensor {
public:
    Tensor() = default;

    // 从维度创建空张量
    explicit Tensor(const std::vector<size_t>& shape)
        : shape_(shape), data_(compute_size(shape), 0.0f) {}

    // 从维度和数据创建张量
    Tensor(const std::vector<size_t>& shape, const std::vector<float>& data)
        : shape_(shape), data_(data) {
        // 确保数据大小与维度匹配
        size_t expected = compute_size(shape);
        if (data_.size() != expected) {
            data_.resize(expected, 0.0f);
        }
    }

    // 获取维度
    const std::vector<size_t>& shape() const { return shape_; }

    // 获取维度数
    size_t ndim() const { return shape_.size(); }

    // 获取元素总数
    size_t size() const { return data_.size(); }

    // 获取指定维度的大小
    size_t dim(size_t index) const {
        return index < shape_.size() ? shape_[index] : 0;
    }

    // 数据访问（const）
    const float* data() const { return data_.data(); }

    // 数据访问（非 const）
    float* data() { return data_.data(); }

    // 获取底层数据向量（const）
    const std::vector<float>& values() const { return data_; }

    // 获取底层数据向量（非 const）
    std::vector<float>& values() { return data_; }

    // 计算元素总数
    static size_t compute_size(const std::vector<size_t>& shape) {
        if (shape.empty()) return 0;
        size_t n = 1;
        for (auto d : shape) n *= d;
        return n;
    }

private:
    std::vector<size_t> shape_;   // 维度
    std::vector<float> data_;     // 数据
};

} // namespace AI::neural_network
