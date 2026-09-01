// conv_bn_silu_operator.h - Conv+BN+SiLU 融合算子声明
// 提供 ConvBnSiLUOperator 类声明，继承 CompositeOperator 接口
//
// 设计说明（YOLOv8 骨干 Conv-BN-SiLU 融合，先 CPU 正确性 / GPU 后置）：
// 继承 CompositeOperator，以复用其子链管理、参数收集、级联 set_training/init 与反向委托：
// - setup()：以注册表 create_sub 构建 conv/bn/silu 三个子算子并 add_sub_operator，
//   可训练参数（conv weight/bias + bn gamma/beta）经由 CompositeOperator::parameters() 统一暴露
// - forward()：按训练态分支——
//     ├─ 训练态：BN 需动态 batch 统计，走子链 conv→bn→silu（标准路径，保证缓存与反向一致）
//     └─ 推理态：BN+SiLU 熔入 conv 输出通道，单 pass 融合（不产生独立 BN/SiLU 全量算子）
// - backward()：继承 CompositeOperator 默认逆序子链反向
//   （训练态 forward 走子链，子算子缓存齐备，梯度一致）
// - 全程 mylib::result，不抛异常

#pragma once

#include "AI/neural_network/operators/composite_operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/gpu/gpu_operator.h"

#include <memory>
#include <string>

namespace AI::neural_network::operators {

// Conv+BN+SiLU 融合算子（推理融合前向 / 训练分步，GPU 快路径）
class ConvBnSiLUOperator : public CompositeOperator, public gpu::GpuOperator {
public:
    ConvBnSiLUOperator() = default;
    ~ConvBnSiLUOperator() override = default;

    // 从算子配置读取卷积结构参数，构建 conv/bn/silu 子算子链
    mylib::result<void> setup(const OperatorConfig& config);

    // 前向：训练态走子链；推理态走 BN+SiLU 融合单 pass
    mylib::result<Tensor> forward(const Tensor& input) override;

    // 获取算子类型
    std::string type() const override;

    // ── GPU 快路径 ──
    // 训练态：委托子链 forward_device（conv2d→bn→silu 各自 GPU 核）；
    // 推理态：forward_gpu_impl 做 BN 权重预合成 + 单一 CBS shader。GPU 不可用/失败回退 CPU。
    bool supports_gpu() const override { return true; }
    bool gpu_kernel_supported() const override { return true; }
    mylib::result<gpu::ComputeOutput> forward_device(const gpu::ComputeInput& in) override;
    mylib::result<gpu::GpuTensor> forward_gpu_impl(const gpu::GpuTensor& input) override;

private:
    // 推理态融合：对卷积输出做 BN+SiLU 单 pass（不产生独立 BN/SiLU 中间张量）
    mylib::result<Tensor> fuse_forward(const Tensor& conv_out);

    // 训练态：逐子算子 forward_device 委托（复用各自 GPU 核 / CPU 回退）
    mylib::result<gpu::ComputeOutput> training_gpu_forward(const gpu::ComputeInput& in);

    // GPU 路径失败时的 CPU 回退：调用 CPU forward 并标记 CPU 结果
    mylib::result<gpu::ComputeOutput> fallback_forward(
        const gpu::ComputeInput& in, const std::string& tag);

    std::shared_ptr<OperatorBase> conv_sub_;   // conv2d 子算子
    std::shared_ptr<OperatorBase> bn_sub_;     // batch_norm 子算子
    std::shared_ptr<OperatorBase> silu_sub_;   // silu 子算子
};

} // namespace AI::neural_network::operators