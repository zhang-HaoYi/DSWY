// c2f_operator.h - C2f 复合算子声明
// 提供 C2fOperator 类声明，继承 CompositeOperator 接口
//
// 设计说明（YOLOv8 C2f 模块）：
// - C2f = cv1 + n × Bottleneck（带可选 shortcut）+ cv2
// - cv1: Conv2d + BN + SiLU，将输入通道映射到 2*hidden
// - chunk(2) 沿通道维 split 为两半，各 hidden 通道
// - n 个 Bottleneck 串行处理，每个含两个 Conv2d + BN + SiLU，带 residual shortcut
// - cv2: Conv2d + BN + SiLU，将 (n+2)*hidden 聚合到 out_channels
// - Split 和 Concat 在 forward 中用 Tensor 数据操作实现（不依赖 ConcatOperator）
// - 全程 mylib::result，不抛异常

#pragma once

#include "AI/neural_network/operators/composite_operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/basic/parameter.h"

#include <vector>
#include <memory>
#include <string>
#include <random>

namespace AI::neural_network::operators {

// C2f 复合算子
class C2fOperator : public CompositeOperator {
public:
    C2fOperator() = default;
    ~C2fOperator() override = default;

    // 从算子配置读取 in_channels/out_channels/n/shortcut，构建内部子算子链
    mylib::result<void> setup(const OperatorConfig& config);

    // 前向传播：C2f 专用逻辑（chunk → bottleneck → cat）
    mylib::result<Tensor> forward(const Tensor& input) override;

    // 反向传播：分支拓扑梯度正确实现
    mylib::result<Tensor> backward(const Tensor& grad_output) override;

    // 获取算子类型
    std::string type() const override;

private:
    // ─── 辅助函数 ───

    // 从4D [N,C,H,W] 提取第 batch_idx 个样本为3D [C,H,W]
    static Tensor extract_sample(const Tensor& t, size_t batch_idx);

    // 沿通道维（dim 0）将3D [C,H,W] chunk 为 n_chunks 个等分
    static std::vector<Tensor> chunk_along_channels(const Tensor& t, size_t n_chunks);

    // 沿通道维（dim 0）将多个3D [C,H,W] cat 为一个
    static Tensor cat_along_channels(const std::vector<Tensor>& tensors);

    // 顺序执行算子链（如 conv → bn → silu）
    mylib::result<Tensor> run_chain(
        const std::vector<std::shared_ptr<OperatorBase>>& ops,
        const Tensor& input);

    // ─── 结构参数 ───
    size_t in_channels_  = 0;
    size_t out_channels_ = 0;
    size_t n_            = 0;   // Bottleneck 数量
    bool   shortcut_    = false;

    // ─── 子算子分组引用（add_sub_operator 后仍保留独立引用以自定义 forward） ───
    // cv1 = Conv2d + BN + SiLU
    std::vector<std::shared_ptr<OperatorBase>> cv1_ops_;
    // n 个 Bottleneck，每个 = Conv2d + BN + SiLU + Conv2d + BN + SiLU
    std::vector<std::vector<std::shared_ptr<OperatorBase>>> bottleneck_ops_;
    // cv2 = Conv2d + BN + SiLU
    std::vector<std::shared_ptr<OperatorBase>> cv2_ops_;

    // ─── backward 缓存 ───
    Tensor cached_input_3d_;           // 单样本输入 [C, H, W]
    Tensor cached_cv1_out_;            // cv1 输出 [out_channels, H, W]
    std::vector<Tensor> cached_flows_; // chunk + bottleneck 输出
    Tensor cached_cat_out_;            // cat 输出
};

} // namespace AI::neural_network::operators
