// layout_adaptor_operator.h - 布局转换算子声明
// 提供 LayoutAdaptorOperator 类声明，继承 OperatorBase 接口
//
// 功能：
// - image→sequence：把 [B,C,H,W] 转置为 [B, T, C]（T=H*W，NCHW→[B,T,C]）
// - sequence→image：把 [B, T, C] 转置为 [B, C, H, W]（需知 H、W）
// - 反向按各自线性变换的转置实现（梯度 scatter-add；两变换互为置换，直接回填）
//
// 设计说明：
// - 内部算子，由 DAGBuilder 在布局不兼容的边上自动插入，不在用户 config 中出现
// - 无参数（parameters() 为空），支持 GPU（layout shader 前向 + 对向复用反向）
// - P2：fp16 存储走 packed 变体（pick_shader），混合精度轨不再打断 GPU 驻留
// - 全程 mylib::result，不抛异常

#pragma once

#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/core/layout.h"
#include "AI/neural_network/basic/parameter.h"
#include "AI/neural_network/gpu/compute_io.h"
#include "AI/neural_network/gpu/gpu_tensor.h"
#include "AI/neural_network/gpu/gpu_operator.h"

#include <vector>
#include <random>

namespace AI::neural_network::operators {

// 布局转换方向枚举
enum class LayoutAdaptorKind {
    IMAGE_TO_SEQ,   // [B,C,H,W] → [B,H*W,C]
    SEQ_TO_IMAGE    // [B,T,C] → [B,C,H,W]
};

// 布局转换算子（无参数，支持 GPU layout shader）
class LayoutAdaptorOperator : public OperatorBase, public gpu::GpuOperator {
public:
    // 默认构造：image→seq
    LayoutAdaptorOperator();
    // 按方向构造
    explicit LayoutAdaptorOperator(LayoutAdaptorKind kind);

    ~LayoutAdaptorOperator() override = default;

    // 从算子配置读取可选参数 "spatial"（vector<int>{H,W}，仅 seq→image 需要）
    mylib::result<void> setup(const OperatorConfig& config);

    // 前向传播：按当前方向做布局转置
    mylib::result<Tensor> forward(const Tensor& input) override;

    // 反向传播：按转置的线性变换回填输入侧梯度（置换 scatter-add）
    mylib::result<Tensor> backward(const Tensor& grad_output) override;

    // 参数列表（无参数，返回空）
    const std::vector<Parameter*>& parameters() override { return parameters_; }

    // 获取算子类型（_layout_adaptor_image_to_seq / _layout_adaptor_seq_to_image）
    std::string type() const override;

    // 参数初始化（无参数，直接成功）
    mylib::result<void> init_params(std::mt19937& /*rng*/) override {
        return mylib::result<void>::success();
    }

    // 序列化/反序列化（适配器无超参，返回空对象）
    mylib::result<std::string> serialize() const override {
        return mylib::result<std::string>::success("{}");
    }
    mylib::result<void> deserialize(const std::string& /*data*/) override {
        return mylib::result<void>::success();
    }

    // 输出布局：image→seq 输出 sequence；seq→image 输出 image
    LayoutKind layout() const override;

    // 接受的输入布局：image→seq 接受 image；seq→image 接受 sequence
    std::vector<LayoutKind> accepted_input_layouts() const override;

    // GPU 支持（layout adaptor shader 路径）
    bool supports_gpu() const override { return true; }

    // 设备感知入口：使用 layout adaptor shader 保持 GPU 零传输
    mylib::result<gpu::ComputeOutput>
    forward_device(const gpu::ComputeInput& in) override;

    // GPU 常驻反向：复用对向 layout shader（零新 shader），dX 不出 GPU
    mylib::result<gpu::GpuTensor> backward_gpu_tensor(const gpu::GpuTensor& grad_output) override;

    // 方向访问 / 设置（供 DAGBuilder 定制）
    LayoutAdaptorKind kind() const { return kind_; }
    void set_kind(LayoutAdaptorKind k) { kind_ = k; }

    // 设置目标空间尺寸（H,W），供 seq→image 使用
    void set_spatial(int h, int w) { spatial_ = {h, w}; }

private:
    LayoutAdaptorKind kind_;          // 转换方向
    std::vector<int> spatial_;        // 目标空间尺寸 [H, W]（仅 seq→image 需要）
    std::vector<Parameter*> parameters_;  // 空参数列表

    // 前向缓存（供反向使用）
    Tensor cached_input_;             // 缓存前向输入
    size_t cached_b_ = 1;             // batch
    size_t cached_c_ = 0;             // 通道
    int cached_h_ = 0;                // 空间高
    int cached_w_ = 0;                // 空间宽
    int cached_t_ = 0;                // 序列长（H*W）
};

} // namespace AI::neural_network::operators