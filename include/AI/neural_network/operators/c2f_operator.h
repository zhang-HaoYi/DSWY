// c2f_operator.h - C2f 复合算子声明
// 提供 C2fOperator 类声明，继承 CompositeOperator 接口
//
// 设计说明（YOLOv8 C2f 模块）：
// - C2f = cv1 + n × Bottleneck（带可选 shortcut）+ cv2
// - cv1: Conv2d + BN + SiLU，将输入通道映射到 2*hidden
// - chunk(2) 沿通道维 split 为两半，各 hidden 通道
// - n 个 Bottleneck 串行处理，每个含两个 Conv2d + BN + SiLU，带 residual shortcut
// - cv2: Conv2d + BN + SiLU，将 (n+2)*hidden 聚合到 out_channels
// - 统一 4D [N,C,H,W] DAG 约束：forward 整批 4D 输入，backward 接收并回传 4D 梯度，
//   子算子（Conv2d/BN/SiLU）原生支持 4D batch，保证 batch>1 与逐张等价
// - Split 和 Concat 在 forward/backward 中用 Tensor 数据操作实现（不依赖 ConcatOperator）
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

    // 沿通道维（dim 1）将4D [N,C,H,W] 等分为 n_chunks 个 [N, C/n_chunks, H, W]
    static std::vector<Tensor> chunk_along_channels(const Tensor& t, size_t n_chunks);

    // 沿通道维（dim 1）将多个 4D [N,Ci,H,W] 拼接为一个 [N, ΣCi, H, W]
    static Tensor cat_along_channels(const std::vector<Tensor>& tensors);

    // 顺序执行算子链（如 conv → bn → silu）
    mylib::result<Tensor> run_chain(
        const std::vector<std::shared_ptr<OperatorBase>>& ops,
        const Tensor& input);

    // 梯度 NaN/inf 防护：将 NaN/inf 元素原地置 0，避免污染上游梯度
    static void sanitize_grad(Tensor& g);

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

    // ─── backward 判定缓存（保存前向各流输出，4D [N,·,H,W]） ───
    std::vector<Tensor> cached_flows_;
};

} // namespace AI::neural_network::operators
