// attention_operator.h - 多头注意力算子声明
// 提供 AttentionOperator 类声明，继承 OperatorBase 接口
//
// 设计说明（有状态可训练，sequence 布局）：
// - 输入 [B, T, C]（C==embed_dim），输出 [B, T, C]
// - 可训练参数：qkv_weight [3E, E]、qkv_bias [3E]、out_weight [E, E]、out_bias [E]
// - 前向：QKV 投影 → 多头 reshape → 缩放点积注意力(softmax) → 合并头 → 输出投影
// - 反向：完整链式法则回填 4 个参数梯度并返回输入侧梯度
// - 全程 mylib::result，不抛异常；不支持 GPU

#pragma once

#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/basic/parameter.h"

#include <vector>
#include <random>

namespace AI::neural_network::operators {

// 多头自注意力算子
class AttentionOperator : public OperatorBase {
public:
    // 默认构造：参数为空，需经 setup 设置结构
    AttentionOperator();

    ~AttentionOperator() override = default;

    // 从算子配置读取结构参数（embed_dim / num_heads / dropout）并分配参数张量
    mylib::result<void> setup(const OperatorConfig& config);

    // 前向传播：QKV 投影 → 多头注意力 → 输出投影
    mylib::result<Tensor> forward(const Tensor& input) override;

    // 反向传播：回填参数梯度并返回输入侧梯度 [B,T,E]
    mylib::result<Tensor> backward(const Tensor& grad_output) override;

    // 参数列表（qkv_weight / qkv_bias / out_weight / out_bias）
    const std::vector<Parameter*>& parameters() override;

    // 获取算子类型
    std::string type() const override;

    // 声明 sequence 布局
    LayoutKind layout() const override { return LayoutKind::sequence; }
    // 接受 sequence 输入（此时该算子既可直连 sequence，也可由框架在其上游插入 image→seq 适配器）
    std::vector<LayoutKind> accepted_input_layouts() const override { return { LayoutKind::sequence }; }

    // 参数初始化（Xavier 初始化：std = sqrt(2/(fan_in+fan_out))，偏置归零）
    mylib::result<void> init_params(std::mt19937& rng) override;

    // 序列化/反序列化（结构超参，不含权重——权重走参数接口）
    mylib::result<std::string> serialize() const override;
    mylib::result<void> deserialize(const std::string& data) override;

    // 训练/推理模式（控制 dropout 是否生效）
    void set_training(bool training) override { training_ = training; }

    // 已配置结构参数访问（供测试读取）
    size_t embed_dim() const { return embed_dim_; }
    size_t num_heads() const { return num_heads_; }
    size_t head_dim() const { return head_dim_; }

private:
    // 分配 4 个参数张量
    void allocate_params(size_t embed_dim, size_t num_heads);

    size_t embed_dim_ = 0;          // 嵌入维度
    size_t num_heads_ = 0;          // 注意力头数
    size_t head_dim_ = 0;           // 每个头维度 = embed_dim / num_heads
    float dropout_ = 0.0f;          // dropout 概率（默认 0）

    Parameter qkv_weight_;          // [3E, E]
    Parameter qkv_bias_;            // [3E]
    Parameter out_weight_;          // [E, E]
    Parameter out_bias_;            // [E]
    std::vector<Parameter*> parameters_;  // 参数指针列表

    bool training_ = true;          // 训练标志（控制 dropout）

    // ── 前向缓存（供反向） ──
    Tensor cached_x_;               // 输入 [B, T, E]
    Tensor cached_q_;               // q 头视图 [B, H, T, hd]
    Tensor cached_k_;               // k 头视图 [B, H, T, hd]
    Tensor cached_v_;               // v 头视图 [B, H, T, hd]
    Tensor cached_attn_;            // softmax 输出 A [B, H, T, T]
    Tensor cached_merged_;          // 合并头上下文 [B, T, E]
    std::vector<float> cached_mask_; // dropout 掩码（dropout_==0 时为空）
};

} // namespace AI::neural_network::operators