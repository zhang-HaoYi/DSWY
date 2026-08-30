// upsample_operator.h - 上采样算子声明
// 提供 UpsampleOperator 类声明，继承 OperatorBase 接口
//
// 设计说明（无参数算子）：
// - 上采样无训练参数，parameters() 返回空列表
// - 支持 [C,H,W] 和 [N,C,H,W] 两种输入格式
// - forward: nearest 模式下按 scale_factor 上采样
// - backward: nearest 模式下将 scale_factor x scale_factor 块的梯度求和还原
// - 缓存 cached_input_shape_ 供 backward 还原尺寸
// - 全程 mylib::result，不抛异常

#pragma once

#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"

#include <string>
#include <vector>
#include <random>

namespace AI::neural_network::operators {

// 上采样算子（无训练参数）
class UpsampleOperator : public OperatorBase {
public:
    // 默认构造：scale_factor=2, mode="nearest"
    UpsampleOperator();

    // 指定结构参数构造
    UpsampleOperator(int scale_factor, const std::string& mode = "nearest");

    ~UpsampleOperator() override = default;

    // 前向传播：nearest 模式下按 scale_factor 上采样
    mylib::result<Tensor> forward(const Tensor& input) override;

    // 反向传播：nearest 模式下将 scale_factor x scale_factor 块的梯度求和还原
    mylib::result<Tensor> backward(const Tensor& grad_output) override;

    // 参数列表（上采样无参数，返回空）
    const std::vector<Parameter*>& parameters() override;

    // 获取算子类型
    std::string type() const override;

    // 参数初始化（无参数，直接成功）
    mylib::result<void> init_params(std::mt19937& /*rng*/) override {
        return mylib::result<void>::success();
    }

    // 序列化/反序列化（仅结构参数）
    mylib::result<std::string> serialize() const override;
    mylib::result<void> deserialize(const std::string& data) override;

    // 结构参数访问
    int scale_factor() const { return scale_factor_; }
    const std::string& mode() const { return mode_; }

private:
    int scale_factor_ = 2;           // 上采样倍数
    std::string mode_ = "nearest";   // 上采样模式："nearest" 或 "bilinear"

    std::vector<Parameter*> parameters_;    // 空参数列表
    std::vector<size_t> cached_input_shape_; // 缓存输入形状供 backward 还原尺寸
};

} // namespace AI::neural_network::operators
