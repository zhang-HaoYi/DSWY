// batch_norm_operator.h - 批归一化算子声明
// 提供 BatchNormOperator 类声明，继承 OperatorBase 接口
//
// 设计说明（有状态可训练）：
// - 内建 gamma/beta 两个 Parameter；running_mean/running_var 为推理统计存储
// - 输入按通道维（dim 1）做归一化：shape [N, C, ...] 单样本/批均可
// - 训练态用 batch 统计归一化并更新 running 统计；推理态用 running 统计
// - 反向梯度纯累积，不除以 batch 数（本项目 GPU 经验纪律）
// - 全程 mylib::result，不抛异常

#pragma once

#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/basic/parameter.h"
#include "AI/neural_network/gpu/gpu_operator.h"

#include <vector>
#include <random>
#include <cstdint>

namespace AI::neural_network::operators {

// 批归一化算子（具备 GPU 快路径）
class BatchNormOperator : public OperatorBase, public gpu::GpuOperator {
public:
    // 默认构造：参数为空，需经 setup 或带参构造设置结构
    BatchNormOperator();

    // 直接指定特征数（通道数）构造
    explicit BatchNormOperator(size_t num_features);

    ~BatchNormOperator() override = default;

    // 从算子配置读取特征数并分配参数张量
    mylib::result<void> setup(const OperatorConfig& config);

    // 设置训练/推理模式（训练态用 batch 统计并更新 running）
    void set_training(bool training) override { training_ = training; }
    bool training() const { return training_; }

    // 数值稳定项 / 动量访问（融合算子与外部需复现 BN 的归一化尺度时使用）
    float eps() const { return eps_; }
    float momentum() const { return momentum_; }

    // 运行统计访问：供推理复现（从训练链拷贝 running 均值/方差后切换推理态）
    const core::aligned_vector<float>& running_mean() const { return running_mean_; }
    const core::aligned_vector<float>& running_var() const { return running_var_; }

    // 训练态 running EMA 的实际执行次数（纯观测，不参与任何数值）。
    // 口径：每次 training 态前向做完一次 running 更新即 +1（CPU 路径与 GPU 宿主侧
    // 回读路径都记；eval 态前向不更新统计也就不计数）。取证用途是把「每批更新次数
    // == 批样本数」变成可读数的断言，而不是靠比较统计值推断。
    std::uint64_t running_update_count() const { return running_update_count_; }

    // 覆盖 running 统计（长度须与特征数一致）
    mylib::result<void> set_running(const core::aligned_vector<float>& mean,
                                    const core::aligned_vector<float>& var) {
        if (mean.size() != num_features_ || var.size() != num_features_) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "BatchNormOperator::set_running: 统计长度与特征数不一致");
        }
        running_mean_ = mean;
        running_var_ = var;
        return mylib::result<void>::success();
    }

    // 还原观测计数（纯观测字段，不参与任何数值）。
    // 唯一用途：批维栈化的通用回退在反向期会按样本重放前向以重建算子反向缓存，重放会
    // 再次执行 running EMA；调用方在重放窗口前后快照/还原统计与计数，使「每样本恰一次
    // EMA」的口径与逐样本前向完全一致。不改任何数值路径，v1 与推理从不调用。
    void restore_running_update_count(std::uint64_t count) { running_update_count_ = count; }

    // 前向传播：归一化 + 仿射变换
    mylib::result<Tensor> forward(const Tensor& input) override;

    // 反向传播：计算 dx/dgamma/dbeta（不除以 batch 数）
    mylib::result<Tensor> backward(const Tensor& grad_output) override;

    // 参数列表（gamma、beta）
    const std::vector<Parameter*>& parameters() override;

    // 获取算子类型
    std::string type() const override;

    // 参数初始化（gamma=1, beta=0）
    mylib::result<void> init_params(std::mt19937& rng) override;

    // 序列化/反序列化（结构参数，不含权重——权重走参数接口）
    mylib::result<std::string> serialize() const override;
    mylib::result<void> deserialize(const std::string& data) override;

    // ── GPU 快路径 ──
    bool supports_gpu() const override { return true; }
    mylib::result<gpu::ComputeOutput> forward_device(const gpu::ComputeInput& in) override;

    // T-P1A Prologue：批前预热 gamma/beta 驻留（version 未变零字节）
    void warm_prologue_params(LayoutKind layout) override;

    // T-P1B Epilogue：批尾下载 pending 的 dgamma/dbeta 并累加到 Parameter
    void flush_param_grads_to_parameters() override;

    // N3：收集/完结（配合全网一次 multi 下载）
    void collect_pending_param_grads(std::vector<gpu::GpuTensor*>& out) override;
    void finish_pending_param_grads(bool ok) override;

    // T-P1B：丢弃尚未 readback 的 GPU 参数梯度（GPU 失败回退 CPU 前调用）
    // ⚠️ 只清参数梯度 pending；running 统计 pending（pending_running_stats_）不受影响——
    // 本函数在 backward 起始的防御性清理中先于本步 epilogue 调用，若连带清统计会丢 EMA。
    void clear_pending_param_grads() override;

    // 回退 CPU backward 前按需取回 CPU 反向缓存（lazy，见 GpuOperator 基类注释）
    // ⚠️ 真实契约（P2 修正，实现提交 `64e79ad0`——旧注释「GPU 前向已让缓存就绪」是**错**的，
    //    照旧注释补回预填充会原样复活该缺陷，故勿改）：
    //    ① 训练态 GPU 前向**不填充**本 CPU 反向缓存（cached_xhat_/cached_inv_std_/
    //       cached_batch_mean_/cached_batch_var_ 一概不写），避免批量录制批次中途被迫 GPU→CPU 同步；
    //    ② 两次 dispatch 都成功时还会**显式失效**上一轮遗留的那一份 ⇒ 每轮缓存只对**本轮**输入
    //       成立（否则「cached_xhat_ 非空」的早退退化为一次性闩锁：第 2 个 batch 沿用上一 batch
    //       输入算出的 x̂/统计量、却对本轮 dy 求导 ⇒ 静默陈旧梯度）；
    //    ③ 故缓存必须由 CPU 反向的入口惰性取回**一次**：`backward()` 首次进入时即经
    //       ensure_cpu_backward_cache_from_gpu_stats() 从 GPU 驻留统计缓冲
    //       （gpu_stats_mean_/gpu_stats_var_/gpu_xhat_）精确重建；生产链（dag_trainer）在回退 CPU
    //       反向前调用本函数，它优先复用同一路径，该路径失败再回退从 gpu_input_cache_
    //       下载原始输入并重建反向缓存。
    bool sync_cpu_backward_cache_from_gpu() override;

    // GPU 张量反向（dX 不出 GPU）；gamma/beta 梯度写 GPU scratch（T-P1B 批尾 flush 读回）
    mylib::result<gpu::GpuTensor> backward_gpu_tensor(
        const gpu::GpuTensor& grad_output) override;

protected:
    bool gpu_kernel_supported() const override;
    mylib::result<gpu::GpuTensor> forward_gpu_impl(const gpu::GpuTensor& input) override;
    mylib::result<Tensor> backward_gpu_impl(const Tensor& grad_output) override;

private:
    // 分配 gamma/beta 参数并初始化 running 统计（带参构造或 setup 中调用）
    void allocate_params(size_t num_features);

    // ── GPU 训练前向的 running EMA 回写（修复：GPU 路径此前从不更新 running）──
    // 训练态 GPU 前向（Pass1 产出的 batch mean/var 驻留 gpu_stats_mean_/var_）后：
    // 批录制中挂起 pending_running_stats_，由既有 epilogue 钩子（collect/finish 一并
    // 入列 multi 下载 / flush_param_grads_to_parameters）批尾读回；非批录制立即读回。
    // 语义与 CPU forward 的 running 更新逐位同式：先完成本批前向，再 EMA；eval 绝不更新。
    //（两个状态 bool 放在类尾部——避免在类布局中部插入成员放大 ODR 混链面）
    bool flush_pending_running_stats();   // 下载驻留统计并 EMA，清 pending；批录制中拒绝（返回 false）
    void apply_running_ema(const float* batch_mean, const float* batch_var);  // EMA 公式本体（与 CPU 同式）

    size_t num_features_ = 0;               // 通道数（结构参数）
    Parameter gamma_;                       // 可学习缩放 [C]
    Parameter beta_;                        // 可学习偏移 [C]
    std::vector<Parameter*> parameters_;    // 参数指针列表

    // 推理统计（非可训练存储）
    core::aligned_vector<float> running_mean_;       // [C]
    core::aligned_vector<float> running_var_;        // [C]

    bool training_ = true;                  // 训练模式开关
    float momentum_ = 0.1f;                 // running 统计更新动量
    float eps_ = 1e-5f;                     // 数值稳定项

    // 训练态 running EMA 执行次数（纯观测；见 running_update_count()）
    std::uint64_t running_update_count_ = 0;

    // 反向缓存
    Tensor cached_xhat_;                    // 归一化后的输入（与输入同形状）
    core::aligned_vector<float> cached_inv_std_;     // 每通道 1/sqrt(var+eps)

    // GPU 批统计缓存：训练态 forward 的 batch mean/var（供 backward 用 batch 而非 running 统计）
    core::aligned_vector<float> cached_batch_mean_;  // [C] GPU 前向训练态批量均值（惰性填充）
    core::aligned_vector<float> cached_batch_var_;   // [C] GPU 前向训练态批量方差（惰性填充）

    // GPU 反向驻留缓冲：训练态 GPU 前向产出，GPU backward 直接绑定复用（零重传）。
    // CPU 反向缓存（cached_xhat_/cached_batch_*/cached_inv_std_）改为惰性取回：
    // 仅当真正回退 CPU backward 时才从这些缓冲下载一次（避免前向批内强制同步）。
    gpu::GpuTensor gpu_stats_mean_;         // [C] batch 均值（GPU 常驻）
    gpu::GpuTensor gpu_stats_var_;          // [C] batch 方差（GPU 常驻）
    gpu::GpuTensor gpu_xhat_;               // 归一化输入 x̂（GPU 常驻，与输入同形状）
    bool gpu_bwd_buffers_valid_ = false;    // 上述缓冲是否对应最近一次 GPU 训练前向

    // T-P1B：参数梯度 GPU scratch（批内不 download；Epilogue flush 时统一读回累加）
    gpu::GpuTensor gpu_pending_dgamma_;
    gpu::GpuTensor gpu_pending_dbeta_;
    bool has_pending_param_grads_ = false;

    // T-P2：gamma/beta GPU 驻留缓存（version/尺寸未变零重传；仿 conv2d ensure_params_on_gpu）
    mylib::result<void> ensure_params_on_gpu(LayoutKind layout);
    gpu::GpuTensor gpu_gamma_cache_;
    gpu::GpuTensor gpu_beta_cache_;
    uint64_t gpu_params_version_ = 0;  // gamma^version XOR beta^version 混合
    bool gpu_params_valid_ = false;

    // ── running EMA 挂起状态（类尾部：不插布局中部，见上方 EMA 段注释）──
    bool pending_running_stats_ = false;  // 本步 GPU 训练统计已产出、宿主 running 尚未 EMA
    // host 侧统计已由本轮读回覆盖的就绪门：finish 只对它置位（=collect 已入列且下载
    // 走本通道）的统计做 EMA，防止把上一轮遗留的陈旧 host 数据当本批统计用
    bool running_stats_host_ready_ = false;

    // 惰性取回 CPU 反向缓存：从 GPU 驻留统计缓冲下载 mean/var/x̂ 并补齐 inv_std。
    // 缓存已就绪或 GPU 缓冲无效时返回 false（不产生传输）。
    bool ensure_cpu_backward_cache_from_gpu_stats();
};

} // namespace AI::neural_network::operators