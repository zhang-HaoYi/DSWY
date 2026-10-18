// concat_operator.h - 通道拼接算子声明
// 提供 ConcatOperator 类声明，继承 OperatorBase 接口
// 支持沿指定维度拼接多个输入张量
//
// 设计说明（无参数算子）：
// - Concat 无训练参数，parameters() 返回空列表，init_params 直接成功
// - forward(const Tensor&) 仅接收第一个输入（兼容接口）
// - forward_multi(const vector<Tensor>&) 拼接多个输入张量
// - backward(const Tensor&) 按原尺寸沿 dim split 梯度（返回第一个输入的梯度）
// - backward_multi(const Tensor&) 返回所有输入的梯度向量
// - 全程 mylib::result，不抛异常

#pragma once

#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/gpu/compute_io.h"
#include "AI/neural_network/gpu/gpu_tensor.h"
#include "AI/neural_network/gpu/gpu_operator.h"

#include <vector>
#include <random>
#include <string>

namespace AI::neural_network::operators {

// 通道拼接算子（无训练参数，支持 GPU concat shader）
class ConcatOperator : public OperatorBase, public gpu::GpuOperator {
public:
    // 默认构造：dim=1（通道维）
    ConcatOperator();

    // 指定拼接维度构造
    explicit ConcatOperator(int dim);

    ~ConcatOperator() override = default;

    // 前向传播（兼容接口，仅处理第一个输入）
    mylib::result<Tensor> forward(const Tensor& input) override;

    // 多输入前向传播：沿 dim 拼接多个输入张量
    mylib::result<Tensor> forward_multi(const std::vector<Tensor>& inputs) override;

    // GPU 版多输入前向：保持输入在 GPU 上零传输拼接
    mylib::result<gpu::ComputeOutput>
    forward_multi_device(const std::vector<gpu::ComputeInput>& inputs) override;

    // 反向传播：按原尺寸沿 dim split 梯度（返回第一个输入的梯度）
    mylib::result<Tensor> backward(const Tensor& grad_output) override;

    // 多输出反向传播：按原尺寸沿 dim split 梯度，返回所有输入的梯度
    mylib::result<std::vector<Tensor>> backward_multi(const Tensor& grad_output) override;

    // GPU 多输出常驻反向：单输入梯度进、按输入数拆成多份 GPU 梯度出（不下载）
    // 覆写 GpuOperator::backward_gpu_multi_tensor；失败由调用方回退 CPU backward_multi
    mylib::result<std::vector<gpu::GpuTensor>>
    backward_gpu_multi_tensor(const gpu::GpuTensor& grad_output) override;

    // 参数列表（concat 无参数，返回空）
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
    int dim() const { return dim_; }

    // GPU 支持（concat shader 路径）
    bool supports_gpu() const override { return true; }

private:
    int dim_ = 1;                          // 拼接维度（默认 1 = 通道维）

    std::vector<Parameter*> parameters_;   // 空参数列表

    // 反向缓存
    std::vector<size_t> cached_split_sizes_;   // 各输入在 dim 维的大小
    std::vector<size_t> cached_input_shape_;   // 单个输入的形状（所有输入形状相同）
};

} // namespace AI::neural_network::operators
