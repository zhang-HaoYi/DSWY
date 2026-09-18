// pooling_operator.h - 池化算子声明
// 提供 MaxPoolOperator / AvgPoolOperator 类声明，继承 OperatorBase 接口
//
// 设计说明（无参数算子）：
// - 池化无训练参数，parameters() 返回空列表，init_params 直接成功
// - 输入为单样本 [C, H, W]（NCHW 格式），输出 [C, H_out, W_out]
// - H_out = (H + 2*padding - kernel_size) / stride + 1
// - MaxPool 记录最大值位置供 backward 使用
// - AvgPool 在 backward 中均匀分回梯度
// - 全程 mylib::result，不抛异常
//
// GPU 支持：
// - 前向：2x2 快路径（k_pooling_2x2_glsl）+ 通用 kernel（k_pooling_general_glsl）
// - 反向：MaxPool（k_maxpool_backward_glsl）/ AvgPool（k_avgpool_backward_glsl）

#pragma once

#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/gpu/gpu_operator.h"

#include <vector>
#include <random>

namespace AI::neural_network::operators {

// 最大池化算子（无训练参数，具备 GPU 前向 + 反向快路径）
class MaxPoolOperator : public OperatorBase, public gpu::GpuOperator {
public:
    // 默认构造：kernel_size=2, stride=2, padding=0
    MaxPoolOperator();

    // 指定结构参数构造
    MaxPoolOperator(size_t kernel_size, size_t stride = 0, size_t padding = 0);

    ~MaxPoolOperator() override = default;

    // 前向传播：逐通道最大池化，记录最大值位置
    mylib::result<Tensor> forward(const Tensor& input) override;

    // 反向传播：通过缓存的最大值位置回传梯度
    mylib::result<Tensor> backward(const Tensor& grad_output) override;

    //──── GPU 快路径（forward + backward）────
    bool supports_gpu() const override { return true; }
    mylib::result<gpu::ComputeOutput> forward_device(const gpu::ComputeInput& in) override;

    // 回退 CPU backward 前按需取回 CPU 反向缓存（lazy，见 GpuOperator 基类注释）
    bool sync_cpu_backward_cache_from_gpu() override;

    // GPU 张量反向（dX 不出 GPU）
    // ⚠️ MaxPool 的 CPU 反向需要 argmax 索引，而索引无法从 GPU 缓冲反推 ⇒ 一旦前向走了
    // GPU（cached_max_indices_ 被清空），`backward()` 会**响亮失败**而不是静默返回全零。
    mylib::result<gpu::GpuTensor> backward_gpu_tensor(
        const gpu::GpuTensor& grad_output) override;

    // 参数列表（池化无参数，返回空）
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
    size_t kernel_size() const { return kernel_size_; }
    size_t stride() const { return stride_; }
    size_t padding() const { return padding_; }

protected:
    // GpuOperator 核接口（在 .cpp 实现）
    bool gpu_kernel_supported() const override;
    mylib::result<gpu::GpuTensor> forward_gpu_impl(const gpu::GpuTensor& input) override;
    mylib::result<Tensor> backward_gpu_impl(const Tensor& grad_output) override;

private:
    size_t kernel_size_ = 2;    // 池化核边长（正方形 k×k）
    size_t stride_ = 2;         // 池化步长（默认 = kernel_size）
    size_t padding_ = 0;        // 零填充（单边）

    std::vector<Parameter*> parameters_;  // 空参数列表

    // 反向缓存
    Tensor cached_input_;                           // 缓存前向输入 [C, H, W]
    std::vector<size_t> cached_max_indices_;         // 每个输出位置对应输入的最大值扁平索引
    int out_h_ = 0;                                  // 输出高
    int out_w_ = 0;                                  // 输出宽

    // GPU 前向形状缓存：由 forward_device 记录输入单图 H/W（GPU 核需据此推算 out_h/out_w）
    size_t gpu_in_h_ = 0;
    size_t gpu_in_w_ = 0;
};

// 平均池化算子（无训练参数，具备 GPU 前向 + 反向快路径）
class AvgPoolOperator : public OperatorBase, public gpu::GpuOperator {
public:
    // 默认构造：kernel_size=2, stride=2, padding=0
    AvgPoolOperator();

    // 指定结构参数构造
    AvgPoolOperator(size_t kernel_size, size_t stride = 0, size_t padding = 0);

    ~AvgPoolOperator() override = default;

    // 前向传播：逐通道平均池化
    mylib::result<Tensor> forward(const Tensor& input) override;

    // 反向传播：梯度均匀分回池化窗口的每个位置
    mylib::result<Tensor> backward(const Tensor& grad_output) override;

    //──── GPU 快路径（forward + backward）────
    bool supports_gpu() const override { return true; }
    mylib::result<gpu::ComputeOutput> forward_device(const gpu::ComputeInput& in) override;

    // 回退 CPU backward 前按需取回 CPU 反向缓存（lazy，见 GpuOperator 基类注释）
    bool sync_cpu_backward_cache_from_gpu() override;

    // GPU 张量反向（dX 不出 GPU）
    // ⚠️ 与 MaxPool 的**语义不对称**（已核实）：AvgPool 的 CPU 反向不需要 argmax，只依赖
    // `cached_input_` 的 ndim/dims 与 `out_h_/out_w_` ⇒ 「GPU 前向 → 取回 CPU 缓存 → CPU 反向」
    // 这条链对 AvgPool 是**可用且结果正确**的（不是响亮失败）。
    mylib::result<gpu::GpuTensor> backward_gpu_tensor(
        const gpu::GpuTensor& grad_output) override;

    // 参数列表（池化无参数，返回空）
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
    size_t kernel_size() const { return kernel_size_; }
    size_t stride() const { return stride_; }
    size_t padding() const { return padding_; }

protected:
    // GpuOperator 核接口（在 .cpp 实现）
    bool gpu_kernel_supported() const override;
    mylib::result<gpu::GpuTensor> forward_gpu_impl(const gpu::GpuTensor& input) override;
    mylib::result<Tensor> backward_gpu_impl(const Tensor& grad_output) override;

private:
    size_t kernel_size_ = 2;    // 池化核边长（正方形 k×k）
    size_t stride_ = 2;         // 池化步长（默认 = kernel_size）
    size_t padding_ = 0;        // 零填充（单边）

    std::vector<Parameter*> parameters_;  // 空参数列表

    // 反向缓存
    Tensor cached_input_;                           // 缓存前向输入 [C, H, W]
    int out_h_ = 0;                                  // 输出高
    int out_w_ = 0;                                  // 输出宽

    // GPU 前向形状缓存：由 forward_device 记录输入单图 H/W（GPU 核需据此推算 out_h/out_w）
    size_t gpu_in_h_ = 0;
    size_t gpu_in_w_ = 0;
};

} // namespace AI::neural_network::operators
