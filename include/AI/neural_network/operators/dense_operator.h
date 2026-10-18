// dense_operator.h - 全连接算子声明
// 提供 DenseOperator 类声明，继承 OperatorBase 接口
//
// 设计说明（有状态可训练）：
// - 内建 weight/bias 两个 Parameter（不再由 config 传入权重）
// - 结构参数（in_features/out_features）经构造或 setup(OperatorConfig) 提供
// - 前向按 [batch, in_features] 处理；若输入为 1D 则视作单样本 [1, in_features]
// - 全程 mylib::result，不抛异常

#pragma once

#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/basic/parameter.h"
#include "AI/neural_network/gpu/gpu_operator.h"

#include <vector>
#include <random>

namespace AI::neural_network::operators {

// 全连接算子（具备 GPU 快路径）
class DenseOperator : public OperatorBase, public gpu::GpuOperator {
public:
    // 默认构造：参数为空，需经 setup 或带参构造设置结构
    DenseOperator();

    // 直接指定输入/输出维度构造（分配权重/偏置参数）
    DenseOperator(size_t in_features, size_t out_features);

    ~DenseOperator() override = default;

    // 从算子配置读取结构参数（in_features/out_features）并分配参数张量
    mylib::result<void> setup(const OperatorConfig& config);

    // 前向传播：y = input * W^T + b
    mylib::result<Tensor> forward(const Tensor& input) override;

    // 反向传播：计算 dw/db 并累积到参数梯度，返回输入侧 dx
    mylib::result<Tensor> backward(const Tensor& grad_output) override;

    // 参数列表（weight、bias）
    const std::vector<Parameter*>& parameters() override;

    // 获取算子类型
    std::string type() const override;

    // 参数初始化（He/Xavier 随机，bias 归零）
    mylib::result<void> init_params(std::mt19937& rng) override;

    // 序列化/反序列化（结构参数，不含权重——权重走参数接口）
    mylib::result<std::string> serialize() const override;
    mylib::result<void> deserialize(const std::string& data) override;

    // ── GPU 快路径 ──
    bool supports_gpu() const override { return true; }
    mylib::result<gpu::ComputeOutput> forward_device(const gpu::ComputeInput& in) override;

    // T-P1A Prologue：批前预热权重驻留（委托 ensure_params_on_gpu；version 未变零字节）
    void warm_prologue_params(LayoutKind layout) override;

    // T-P1B Epilogue：批尾下载 pending 的 dW/db 并累加到 Parameter（无 pending 则 no-op）
    void flush_param_grads_to_parameters() override;

    // N3：收集/完结（配合全网一次 multi 下载）
    void collect_pending_param_grads(std::vector<gpu::GpuTensor*>& out) override;
    void finish_pending_param_grads(bool ok) override;

    // T-P1B：丢弃尚未 readback 的 GPU 参数梯度（GPU 失败回退 CPU 前调用）
    void clear_pending_param_grads() override;

    // 回退 CPU backward 前按需取回 CPU 反向缓存 cached_input_（lazy，见 GpuOperator 基类注释）
    bool sync_cpu_backward_cache_from_gpu() override;

    // GPU 张量反向（dX 不出 GPU）；参数梯度写 GPU scratch（T-P1B，批尾 flush 读回）
    mylib::result<gpu::GpuTensor> backward_gpu_tensor(
        const gpu::GpuTensor& grad_output) override;

    // 置脏 GPU 权重驻留缓存（权重被绕过 Parameter::dec_inplace 直接改写后调用）
    void invalidate_gpu_param_cache() { gpu_params_valid_ = false; }

protected:
    bool gpu_kernel_supported() const override;
    mylib::result<gpu::GpuTensor> forward_gpu_impl(const gpu::GpuTensor& input) override;
    mylib::result<Tensor> backward_gpu_impl(const Tensor& grad_output) override;

    // 已配置结构参数访问
    size_t in_features() const { return in_features_; }
    size_t out_features() const { return out_features_; }

private:
    // 分配权重/偏置参数（带参构造或 setup 中调用）
    void allocate_params(size_t in_features, size_t out_features);

    // GPU 权重驻留：检查版本号/尺寸，未变则复用缓存（零重传），变化则重传
    mylib::result<void> ensure_params_on_gpu(
        LayoutKind layout, gpu::GpuDType dtype = gpu::GpuDType::fp32);

    size_t in_features_ = 0;        // 输入特征数
    size_t out_features_ = 0;       // 输出特征数
    Parameter weight_;              // 权重 [out, in]
    Parameter bias_;                // 偏置 [out]
    std::vector<Parameter*> parameters_;   // 参数指针列表

    Tensor cached_input_;           // 缓存前向输入（扩展为 [batch, in]）

    // GPU 权重驻留缓存（权重/偏置常驻 GPU，仅版本号或尺寸变化时重传）
    gpu::GpuTensor gpu_weight_cache_;
    gpu::GpuTensor gpu_bias_cache_;
    uint64_t gpu_params_version_ = 0;   // 缓存对应的权重版本号
    bool gpu_params_valid_ = false;     // 缓存是否有效

    // T-P1B：参数梯度 GPU scratch（批内不 download；Epilogue flush 时统一读回累加）
    gpu::GpuTensor gpu_pending_dw_;
    gpu::GpuTensor gpu_pending_db_;
    bool has_pending_param_grads_ = false;
};

} // namespace AI::neural_network::operators