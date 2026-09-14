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
//
// GPU 快路径（spec S4）：
// - 多继承 gpu::GpuOperator，forward_device 逐子算子委托（cv1 → chunk → bottleneck → cat → cv2），
//   分支缓冲 f0..f_{n+1} 与 cv1_out 全程 GPU 驻留、零冗余传输；chunk 与 cat 经配置驱动的
//   `_channel_slice` 原语（set_slice + copy_into_gpu），shortcut 经 `_elementwise_add`
// - 输入契约（设备一致性）：GPU 数据优先、缺则本层自行上传一次，不因输入仍在 CPU 而整体回退
// - 子链任一环节失败 → 整体 failure，由 DAG 回退 CPU forward
// - 回退 CPU backward 前经 sync_cpu_backward_cache_from_gpu 取回驻留缓冲并重建子算子 CPU 缓存
//
// GPU 快路径（spec S5/S7）：backward_gpu_tensor 全 GPU 张量编排（CPU 版 backward 的镜像）：
// cv2 逆序 → `_channel_slice` 拆分 grad_cat → 各 bottleneck 逆序 + `_elementwise_add` 累加
// shortcut 恒等分支 → grad_f[0]/grad_f[1] 回填 grad_cv1 → cv1 逆序 → grad_input，全程不出 GPU；
// 唯一必需的 CPU 边界是参数梯度（Optimizer 持 Parameter* 的契约）；返回前对 grad_input 做
// 最终 sanitize（非有限值置 0）；任一环节失败 → failure，调用方回退 CPU backward

#pragma once

#include "AI/neural_network/operators/composite_operator.h"
#include "AI/neural_network/operators/channel_slice_operator.h"
#include "AI/neural_network/operators/elementwise_add_operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/basic/parameter.h"
#include "AI/neural_network/gpu/gpu_operator.h"

#include <vector>
#include <memory>
#include <string>
#include <random>

namespace AI::neural_network::operators {

// C2f 复合算子
class C2fOperator : public CompositeOperator, public gpu::GpuOperator {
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

    // ── GPU 快路径（设备感知入口）──
    bool supports_gpu() const override { return true; }
    // 委托子链 forward_device（conv/bn/silu 各自 GPU 核 + 两个编排原语），
    // 分支驻留：f0..f_{n+1} 与 cv1_out 全程 GPU（零下载），供反向复用与回退重建。
    // 子链任一环节失败 → 返回 failure，由 DAG 回退整体 CPU 前向。
    // ⚠️ 每轮入口先重置 cached_flows_ / gpu_forward_valid_（C1）：叶子算子的 GPU 前向会清空
    // 自身 CPU 反向缓存，回退 sync 必须每轮真正重建（契约见 .cpp 内 sync 的注释）。
    // ⚠️ 接力处逐级校验子算子返回的确是 GPU 结果（I2）：子算子内部降级（返回 CPU 结果）时
    // 立即 failure(invalid_argument)，不再把空 .gpu 静默往下传。
    mylib::result<gpu::ComputeOutput> forward_device(const gpu::ComputeInput& in) override;

    // 回退 CPU backward 前按需取回：下载驻留的 f0..f_{n+1} 重建本层 cached_flows_，
    // 并遍历真实子算子调 sync（各子算子从自身 GPU 输入缓存重建 CPU 反向缓存）
    bool sync_cpu_backward_cache_from_gpu() override;

    // ── GPU 张量反向（Task 5；对应 CPU 版 backward 的镜像）──
    // grad_output 已在 GPU 上（[B, out_channels, H, W]）：cv2 逆序 → grad_cat 拆分 → 各 bottleneck
    // 逆序 + shortcut 恒等分支累加 → grad_f[0]/grad_f[1] 回填 grad_cv1 → cv1 逆序 → grad_input。
    // 全程不出 GPU（零下载/零上传；唯一的 CPU 边界是参数梯度，由各子算子核内下载并累积到
    // Parameter —— Optimizer 持 Parameter* 的契约决定，不可省）。
    // ⚠️ 本入口**不经过** gpu_enabled()/compute_device() 门（与 GpuOperator 的约定一致）：
    // 只自检 ctx.available()、编排原语就绪与 gpu_forward_valid_（前向驻留是本层反向的唯一输入源）。
    // ⚠️ 返回前对 grad_input 做**最终 sanitize**（非有限值置 0，对应 CPU 版 sanitize_grad）：
    // Task 2 的 `_elementwise_add` 只覆盖 add 累加点，grad_f[0]（只经 _channel_slice）与 cv1
    // 反向链的输出都不经 add，故必须在此补齐（见 plan Task 5 的 I3 硬要求）。
    // 任一环节失败 → failure，由调用方回退 CPU backward（回退前经 sync_cpu_backward_cache_from_gpu）。
    mylib::result<gpu::GpuTensor> backward_gpu_tensor(const gpu::GpuTensor& grad_output) override;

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

    // GPU 侧最终 sanitize（I3 硬要求）：语义等价于 sanitize_grad，但全程不出 GPU。
    // 实现复用现成的 `_elementwise_add` 原语：其 GPU 加法 shader 自带非有限值防护
    // （写出前 isnan/isinf 检查 → 置 0），故 `g + 全零张量` 的逐元素结果恰为 sanitize(g)
    // —— 代价只有一次加法 kernel、零下载、零新 shader。
    // 全零加数按（元素数, 布局）缓存于 gpu_sanitize_zero_（只被 bind 为**输入**，永不被写）。
    mylib::result<gpu::GpuTensor> sanitize_grad_gpu(const gpu::GpuTensor& g);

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

    // ─── GPU 编排子算子（经 create_sub 由 registry 构造，配置驱动） ───
    // 刻意**不加入 subs_**：避免污染 parameters() / init_params / sync 的遍历语义
    // （它们不是计算链的一部分，只是 forward_device 内的组装工具）；
    // 设备下发由 forward_device 显式处理。
    std::shared_ptr<ChannelSliceOperator> slice_op_;      // chunk 拆分 + cat 逐段组装
    std::shared_ptr<ElementwiseAddOperator> add_op_;      // bottleneck shortcut（f_{i+2} = t + f_{i+1}）

    // ─── GPU 前向驻留缓冲（供反向复用与 CPU 回退时重建） ───
    gpu::ComputeOutput gpu_cv1_out_;                  // cv1 输出 [B, out_channels, H, W]
    std::vector<gpu::ComputeOutput> gpu_flows_;       // f0..f_{n+1}，各 [B, hidden, H, W]
    gpu::ComputeOutput gpu_cat_;                      // cat 输出 [B, (n+2)*hidden, H, W]
    bool gpu_forward_valid_ = false;                  // GPU 前向是否成功（sync 的前置判据）
    gpu::GpuTensor gpu_sanitize_zero_;                // 最终 sanitize 的全零加数（只读缓存，见 sanitize_grad_gpu）
};

} // namespace AI::neural_network::operators
