// activation_operator.h - 激活函数算子声明
// 提供 ActivationOperator 类声明，继承 OperatorBase 接口
// 支持 ReLU、Sigmoid 等激活函数类型

#pragma once

#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/gpu/gpu_operator.h"

namespace AI::neural_network::operators {

// 激活函数类型枚举
enum class ActivationType {
    RELU,
    SIGMOID,
    TANH,
    LEAKY_RELU
};

// 激活函数算子（无参数，具备 GPU 快路径）
class ActivationOperator : public OperatorBase, public gpu::GpuOperator {
public:
    explicit ActivationOperator(ActivationType type);
    ~ActivationOperator() override = default;

    // 前向传播
    mylib::result<Tensor> forward(const Tensor& input) override;

    // 反向传播
    mylib::result<Tensor> backward(const Tensor& grad_output) override;

    // ── GPU 快路径（样板：首批热点算子）──
    bool supports_gpu() const override { return true; }
    mylib::result<gpu::ComputeOutput> forward_device(const gpu::ComputeInput& in) override;

    // 回退 CPU backward 前按需取回 CPU 反向缓存（lazy，见 GpuOperator 基类注释）
    bool sync_cpu_backward_cache_from_gpu() override;

    // GPU 张量反向（dX 不出 GPU；声明区与 Silu 头文件对齐，公有入口）
    mylib::result<gpu::GpuTensor> backward_gpu_tensor(
        const gpu::GpuTensor& grad_output) override;

    // 参数列表（激活无参数，返回空）
    const std::vector<Parameter*>& parameters() override;

    // 获取算子类型
    std::string type() const override;

    // P2-6：从 config 读取参数（如 negative_slope）
    mylib::result<void> setup(const OperatorConfig& config);

    // 参数初始化（无参数，直接成功）
    mylib::result<void> init_params(std::mt19937& /*rng*/) override {
        return mylib::result<void>::success();
    }

    // 序列化/反序列化
    mylib::result<std::string> serialize() const override;
    mylib::result<void> deserialize(const std::string& data) override;

    // 获取激活函数类型
    ActivationType activation_type() const { return activation_type_; }

protected:
    // GpuOperator 核接口（在 .cpp 实现）
    bool gpu_kernel_supported() const override;
    mylib::result<gpu::GpuTensor> forward_gpu_impl(const gpu::GpuTensor& input) override;
    mylib::result<Tensor> backward_gpu_impl(const Tensor& grad_output) override;

private:
    ActivationType activation_type_;
    // P2-6：LeakyReLU 负斜率（可选配置，默认 0.01）
    float negative_slope_ = 0.01f;
    std::vector<Parameter*> parameters_;  // 空参数列表
    Tensor cached_input_;                 // 缓存前向输入，供反向求导
};

} // namespace AI::neural_network::operators
