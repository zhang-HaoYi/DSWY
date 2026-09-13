// silu_operator.h - SiLU 激活函数算子声明
// 提供 SiluOperator 类声明，继承 OperatorBase 接口
// SiLU(x) = x * sigmoid(x)，逐元素

#pragma once

#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/gpu/gpu_operator.h"

namespace AI::neural_network::operators {

// SiLU 激活函数算子（无参数，具备 GPU 快路径）
class SiluOperator : public OperatorBase, public gpu::GpuOperator {
public:
    SiluOperator() = default;
    ~SiluOperator() override = default;

    // 前向传播：y = x * sigmoid(x)
    mylib::result<Tensor> forward(const Tensor& input) override;

    // 反向传播：dx = dy * (sig + y * (1 - sig))
    mylib::result<Tensor> backward(const Tensor& grad_output) override;

    // 参数列表（SiLU 无参数，返回空）
    const std::vector<Parameter*>& parameters() override;

    // 获取算子类型
    std::string type() const override;

    // 参数初始化（无参数，直接成功）
    mylib::result<void> init_params(std::mt19937& /*rng*/) override {
        return mylib::result<void>::success();
    }

    // 序列化/反序列化
    mylib::result<std::string> serialize() const override;
    mylib::result<void> deserialize(const std::string& data) override;

    // ── GPU 快路径（仿激活算子样板，forward + backward）──
    bool supports_gpu() const override { return true; }
    mylib::result<gpu::ComputeOutput> forward_device(const gpu::ComputeInput& in) override;

    // 回退 CPU backward 前按需取回 CPU 反向缓存（lazy，见 GpuOperator 基类注释）
    bool sync_cpu_backward_cache_from_gpu() override;

    // GPU 张量反向（dX 不出 GPU）
    mylib::result<gpu::GpuTensor> backward_gpu_tensor(
        const gpu::GpuTensor& grad_output) override;

protected:
    // GpuOperator 核接口（在 .cpp 实现）
    bool gpu_kernel_supported() const override;
    mylib::result<gpu::GpuTensor> forward_gpu_impl(const gpu::GpuTensor& input) override;
    mylib::result<Tensor> backward_gpu_impl(const Tensor& grad_output) override;

private:
    // 基于 cached_input_（非空）重建 CPU 反向缓存 cached_sigmoid_/cached_output_
    void build_cpu_backward_cache_();

private:
    std::vector<Parameter*> parameters_;     // 空参数列表
    Tensor cached_input_;                    // 缓存前向输入，供反向 / GPU backward 求导
    Tensor cached_sigmoid_;                  // 缓存前向 sigmoid(x)，供反向求导
    Tensor cached_output_;                   // 缓存前向输出 y = x * sig，供反向求导
};

} // namespace AI::neural_network::operators
