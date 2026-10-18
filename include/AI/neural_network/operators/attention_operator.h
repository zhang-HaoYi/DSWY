// attention_operator.h - 多头注意力算子声明
// 提供 AttentionOperator 类声明，继承 OperatorBase + GpuOperator 接口
//
// 设计说明（有状态可训练，sequence 布局）：
// - 输入 [B, T, C]（C==embed_dim），输出 [B, T, C]
// - 可训练参数：qkv_weight [3E, E]、qkv_bias [3E]、out_weight [E, E]、out_bias [E]
// - 前向：QKV 投影 → 多头 reshape → 缩放点积注意力(softmax) → 合并头 → 输出投影
// - 反向：完整链式法则回填 4 个参数梯度并返回输入侧梯度
// - GPU：前向/反向均可驻留（fp32 + fp16 packed 路线 A；训练态 dropout 走
//   CPU 生成掩码 + GPU mask 乘 kernel，见 attention_shader.h）
// - 全程 mylib::result，不抛异常

#pragma once

#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/basic/parameter.h"
#include "AI/neural_network/gpu/gpu_operator.h"

#include <vector>
#include <random>

namespace AI::neural_network::operators {

// 多头自注意力算子（具备 GPU 快路径）
class AttentionOperator : public OperatorBase, public gpu::GpuOperator {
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

    // 回退 CPU backward 前按需取回 CPU 反向缓存（lazy，见 GpuOperator 基类注释）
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

private:
    // 分配 4 个参数张量
    void allocate_params(size_t embed_dim, size_t num_heads);

    // GPU 权重驻留：检查版本号/尺寸，未变则复用缓存（零重传），变化则重传
    mylib::result<void> ensure_params_on_gpu(
        LayoutKind layout, gpu::GpuDType dtype = gpu::GpuDType::fp32);

    // 从 GPU 中间缓存重建 CPU 反向缓存（q/k/v/attn/merged/x）
    bool rebuild_cpu_caches_from_gpu_();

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

    // ── GPU 权重驻留缓存（版本/尺寸/布局/dtype 未变则零重传） ──
    gpu::GpuTensor gpu_qkv_w_cache_;
    gpu::GpuTensor gpu_qkv_b_cache_;
    gpu::GpuTensor gpu_out_w_cache_;
    gpu::GpuTensor gpu_out_b_cache_;
    uint64_t gpu_params_version_ = 0;
    bool gpu_params_valid_ = false;

    // ── GPU 中间激活缓存（前向驻留，供反向零重算；dtype 随前向输入单轴） ──
    gpu::GpuTensor gpu_qkv_cache_;    // [B, T, 3E]
    gpu::GpuTensor gpu_attn_cache_;   // [B, H, T, T]（纯 A，未乘 dropout 掩码）
    gpu::GpuTensor gpu_merged_cache_; // [B, T, E]
    // dropout 掩码 GPU 驻留（训练态前向由 CPU 生成上传，恒 fp32 plain；
    // 掩码值 0 或 1/(1-p)，与 CPU 路径同 mt19937(0) 序列 ⇒ 位级可对拍）
    gpu::GpuTensor gpu_mask_cache_;   // [B, H, T, T]

    // ── T-P1B：参数梯度 GPU scratch（批内不 download） ──
    gpu::GpuTensor gpu_pending_dwqkv_;
    gpu::GpuTensor gpu_pending_dbqkv_;
    gpu::GpuTensor gpu_pending_dwo_;
    gpu::GpuTensor gpu_pending_dbo_;
    bool has_pending_param_grads_ = false;
};

} // namespace AI::neural_network::operators
