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

#include <cstdint>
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

    // T-P1A Prologue：递归预热带参子算子（conv 子链内的 Conv2d）
    void warm_prologue_params(LayoutKind layout) override;

    // T-P1B Epilogue：递归 flush 子算子 pending 参数梯度（批尾统一读回）
    void flush_param_grads_to_parameters() override;

    // N3：递归收集/完结 pending 张量（全网一次 multi 下载）
    void collect_pending_param_grads(std::vector<gpu::GpuTensor*>& out) override;
    void finish_pending_param_grads(bool ok) override;

    // T-P1B：递归丢弃子算子 pending 参数梯度（GPU 反向失败回退 CPU 前调用）
    void clear_pending_param_grads() override;

    // T-P3-1：训练态 GPU 常驻反向 —— 逆序子链 silu→bn→conv 委托各自 backward_gpu_tensor
    //（参数梯度经子算子写 GPU pending，Epilogue 由 flush_param_grads_to_parameters 批尾读回）。
    // 仅训练态可用；推理态融合单 pass 无子链反向缓存 ⇒ 响亮失败交调用方回退。
    mylib::result<gpu::GpuTensor> backward_gpu_tensor(
        const gpu::GpuTensor& grad_output) override;

    // 回退 CPU backward 前递归同步子算子 CPU 反向缓存（GPU 训练前向 → CPU 反向回退）
    bool sync_cpu_backward_cache_from_gpu() override;

    // ── 推理态折权缓存（T6）──
    // 缓存「折后的 W'/b'」GPU 驻留张量：版本键 = conv weight/bias + bn gamma/beta 的
    // Parameter::version、BN running mean/var 内容哈希、eps、结构参数（IC/OC/K）、
    // dtype/layout/后端。键相同 ⇒ 连续 forward 不再重折/重传，分摊掉每帧折权与上传成本。
    // 数值口径：缓存只复用上一次「同一公式折叠 + 同一上传路径」的结果，与每次重折逐位一致。
    // 失效：上述任一键成员变化（含 optimizer.step 递增 Parameter::version）即重折；
    // 绕过 Parameter::dec_inplace/优化器直接改写权重（不 bump version）后必须显式调
    // invalidate_fold_cache()（与 conv2d/dense 的 invalidate_gpu_param_cache 同纪律）。
    // T7-fusion-evidence（阻塞2）：上下文世代（compute_context::generation()）已入键
    // （世代最先混入哈希）⇒ 同后端 shutdown→initialize 后上一世代驻留 buffer 必然
    // miss ⇒ 重折 + 新设备上传。本钩子仍保留：世代之外的显式失效入口（如绕过
    // version 的直接改权、测试构造）继续经此走。
    // 另可用环境变量 MYLIB_CBS_FOLD_CACHE=0 关闭缓存（仅供 A/B 取数，回到每次重折）。
    void invalidate_fold_cache() { fold_cache_valid_ = false; }
    bool fold_cache_valid() const { return fold_cache_valid_; }
    std::uint64_t fold_cache_hits() const { return fold_cache_hits_; }
    std::uint64_t fold_cache_misses() const { return fold_cache_misses_; }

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

    // 折权缓存条目：W'/b' 的 GPU 驻留张量（无 host 镜像，仅共享 buffer）
    struct FoldCacheEntry {
        gpu::GpuTensor w;
        gpu::GpuTensor b;
    };
    FoldCacheEntry fold_cache_;
    std::uint64_t fold_cache_key_ = 0;   // 上次折叠对应的版本键
    bool fold_cache_valid_ = false;      // 缓存是否有效（失效 ≡ 下一前向重折）
    std::uint64_t fold_cache_hits_ = 0;  // 命中计数（测试自证用：第二次 forward 必须命中）
    std::uint64_t fold_cache_misses_ = 0;// 重折计数
};

} // namespace AI::neural_network::operators