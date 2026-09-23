// upsample_operator.h - 上采样算子声明
// 提供 UpsampleOperator 类声明，继承 OperatorBase + GpuOperator 接口
//
// 设计说明（无参数算子）：
// - 上采样无训练参数，parameters() 返回空列表
// - 支持 [C,H,W] 和 [N,C,H,W] 两种输入格式
// - forward: nearest 模式下按 scale_factor 上采样
// - backward: nearest 模式下将 scale_factor x scale_factor 块的梯度求和还原
// - 缓存 cached_input_shape_ 供 backward 还原尺寸
// - 全程 mylib::result，不抛异常
//
// GPU 快路径（N1：消 neck 拆批）：
// - supports_gpu() → true（DAG 分流门）；仅 nearest 有 GPU 核，
//   非 nearest / 几何未知响亮回退 CPU（telemetry 记回退）
// - forward_device：GPU 驻留前向（输入 GPU→共享；缺则本侧自传，C2）
// - backward_gpu_tensor：gather 式最近邻梯度累加（dX 不出 GPU）
// - CPU 回退走纯 CPU forward/backward（C1）；sync 仅补 cached_input_shape_

#pragma once

#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/gpu/gpu_operator.h"

#include <string>
#include <vector>
#include <random>

namespace AI::neural_network::operators {

// 上采样算子（无训练参数，具备 GPU 前向 + 反向快路径）
class UpsampleOperator : public OperatorBase, public gpu::GpuOperator {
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

    // ── GPU 快路径（N1）──
    // DAG 分流门：单输入算子 supports_gpu==true 才进 GPU 路由
    bool supports_gpu() const override { return true; }

    // 设备感知前向：优先 GPU 最少传输；失败响亮回退 CPU（C1）
    mylib::result<gpu::ComputeOutput> forward_device(
        const gpu::ComputeInput& in) override;

    // 回退 CPU backward 前按需补 CPU 反向缓存（nearest 仅需 shape，无数据下载）
    bool sync_cpu_backward_cache_from_gpu() override;

    // GPU 张量反向（dX 不出 GPU）：gather 累加，与 CPU (sh,sw) 顺序一致
    mylib::result<gpu::GpuTensor> backward_gpu_tensor(
        const gpu::GpuTensor& grad_output) override;

protected:
    // GpuOperator 核接口
    bool gpu_kernel_supported() const override;
    mylib::result<gpu::GpuTensor> forward_gpu_impl(const gpu::GpuTensor& input) override;
    mylib::result<Tensor> backward_gpu_impl(const Tensor& grad_output) override;

private:
    int scale_factor_ = 2;           // 上采样倍数
    std::string mode_ = "nearest";   // 上采样模式（GPU 仅 nearest）

    std::vector<Parameter*> parameters_;     // 空参数列表
    std::vector<size_t> cached_input_shape_; // 缓存输入形状供 backward 还原尺寸

    // GPU 前向记录的输入单图 H/W（供反向核 push constants）
    size_t gpu_in_h_ = 0;
    size_t gpu_in_w_ = 0;
};

} // namespace AI::neural_network::operators
