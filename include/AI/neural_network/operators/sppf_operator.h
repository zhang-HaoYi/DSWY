// sppf_operator.h - SPPF 复合算子声明
// 提供 SPPFOperator 类声明，继承 CompositeOperator
//
// SPPF（Spatial Pyramid Pooling - Fast）结构：
//   cv1: Conv2d(in→mid, 1×1) + BN [+ SiLU]   ← cv1_act 参数决定是否建/调 SiLU
//   mp1/mp2/mp3: MaxPool2d(kernel_size, stride=1, padding=kernel_size/2)
//   cv2: Conv2d(mid×4→out, 1×1) + BN + SiLU
//   （mid = 中间通道数，缺省 = out_channels，保持旧行为位级兼容）
//
// T3（C11-④ 配置构造自身）：cv1 的激活由 IR params 的 `cv1_act`（boolean，缺省 true）
// 决定——true ⇒ 与既有结构完全一致（conv+bn+silu）；false ⇒ 建 conv+bn、**真不建**
// cv1 的 SiLU（cv1_act_=false，不进入子算子链也不调用），对应 ultralytics 新版
// SPPF(cv1 act=False) 导出的裸 Conv（BN 已折进权重，前端补恒等 BN 四元组）。
// 结构只看参数，不看模型名/opset/节点名；缺省值复现既有全部模型的现状结构。
//
// Forward 逻辑：
//   x0 = cv1(input)
//   x1 = mp1(x0), x2 = mp2(x1), x3 = mp3(x2)
//   output = cv2(cat([x0, x1, x2, x3]))
//
// 设计说明：
// - 由于 forward 涉及分支（x0 同时进入 mp1 和 concat），
//   需要 override forward() 而非使用 CompositeOperator 的默认按序执行
// - 统一 4D [N, C, H, W] 处理：forward 整批 4D，backward 接收并回传 4D 梯度，
//   子算子（Conv2d/BN/SiLU/MaxPool）原生支持 4D batch
// - MaxPool 使用 same padding（stride=1, padding=kernel_size/2）
// - 全程 mylib::result，不抛异常

#pragma once

#include "AI/neural_network/operators/composite_operator.h"
#include "AI/neural_network/operators/channel_slice_operator.h"
#include "AI/neural_network/operators/elementwise_add_operator.h"
#include "AI/neural_network/gpu/gpu_operator.h"

namespace AI::neural_network::operators {

class SPPFOperator : public CompositeOperator, public gpu::GpuOperator {
public:
    SPPFOperator() = default;
    ~SPPFOperator() override = default;

    // 从算子配置读取 in_channels, out_channels, mid_channels, kernel_size 并构建子算子链
    mylib::result<void> setup(const OperatorConfig& config);

    // 前向传播（override：处理分支逻辑和 batch 维度）
    mylib::result<Tensor> forward(const Tensor& input) override;

    // 反向传播：4路分支梯度正确实现
    mylib::result<Tensor> backward(const Tensor& grad_output) override;

    // 获取算子类型
    std::string type() const override;

    // ── GPU 快路径（设备感知入口，自定义路由）──
    // 委托子链 forward_device（conv/bn/silu/maxpool/concat 各自 GPU 核），
    // 分支驻留：x0 GPU 缓冲同时供 mp1 与 concat 复用（零传输）。
    // 子链任一环节失败 → 返回 failure，由 DAG 回退整体 CPU 前向。
    bool supports_gpu() const override { return true; }
    mylib::result<gpu::ComputeOutput> forward_device(const gpu::ComputeInput& in) override;

    // T-P1A Prologue：递归预热带参子算子（cv1/cv2 内的 Conv2d 等）
    void warm_prologue_params(LayoutKind layout) override;

    // T-P1B Epilogue：递归 flush 子算子 pending 参数梯度（批尾统一读回）
    void flush_param_grads_to_parameters() override;

    // N3：递归收集/完结 pending 张量（全网一次 multi 下载）
    void collect_pending_param_grads(std::vector<gpu::GpuTensor*>& out) override;
    void finish_pending_param_grads(bool ok) override;

    // T-P1B：递归丢弃子算子 pending 参数梯度（GPU 反向失败回退 CPU 前调用）
    void clear_pending_param_grads() override;

    // ── GPU 张量反向（Task 2；对应 CPU 版 backward 的镜像）──
    // grad_output 已在 GPU 上（[B, out_channels, H, W]）：cv2 逆序 → grad_cat 拆分为 4 路 →
    // 逆序 MaxPool backward + `_elementwise_add` 累加 → cv1 逆序 → grad_input。
    // 全程不出 GPU（零下载/零上传；参数梯度由各子算子写 GPU scratch，T-P1B 批尾 flush 读回
    // Parameter —— Optimizer 持 Parameter* 的契约决定，不可省）。
    // 任一环节失败 → failure，由调用方回退 CPU backward（回退前经 sync_cpu_backward_cache_from_gpu
    // 与 clear_pending_param_grads 丢弃部分子算子已写入的 pending，防双重累加）。
    mylib::result<gpu::GpuTensor> backward_gpu_tensor(const gpu::GpuTensor& grad_output) override;

    // 回退 CPU backward 前按需取回：下载驻留的 x0..x3 重建本层缓存，
    // 并遍历子算子调 sync（各子算子从自身 GPU 输入缓存重建 CPU 反向缓存）
    bool sync_cpu_backward_cache_from_gpu() override;

private:
    int in_channels_ = 0;
    int out_channels_ = 0;
    // 中间通道数：cv1 输出通道 = cv2 输入通道（×4）的基数；缺省 = out_channels 保旧（位级兼容）
    int mid_channels_ = 0;
    int kernel_size_ = 5;
    // T3：cv1 是否建/调 SiLU（IR params 的 `cv1_act`，缺省 true）。
    // false ⇒ cv1 = Conv+BN（裸 Conv 形态：BN 已折进权重，前端补恒等 BN），不建 silu。
    bool cv1_act_ = true;

    // 子算子指针（供 forward 直接访问）
    std::shared_ptr<OperatorBase> cv1_conv_;
    std::shared_ptr<OperatorBase> cv1_bn_;
    std::shared_ptr<OperatorBase> cv1_silu_;
    std::shared_ptr<OperatorBase> mp1_;
    std::shared_ptr<OperatorBase> mp2_;
    std::shared_ptr<OperatorBase> mp3_;
    std::shared_ptr<OperatorBase> cv2_conv_;
    std::shared_ptr<OperatorBase> cv2_bn_;
    std::shared_ptr<OperatorBase> cv2_silu_;

    // backward 判定缓存（前向各层输出，4D [N,·,H,W]）
    Tensor cached_x0_;  // cv1 输出 [N, mid_channels, H, W]
    Tensor cached_x1_;  // mp1 输出
    Tensor cached_x2_;  // mp2 输出
    Tensor cached_x3_;  // mp3 输出

    // GPU 前向驻留：分支缓冲 x0..x3（供 CPU backward 回退时惰性下载重建）
    gpu::ComputeOutput gpu_x0_;
    gpu::ComputeOutput gpu_x1_;
    gpu::ComputeOutput gpu_x2_;
    gpu::ComputeOutput gpu_x3_;
    bool gpu_forward_valid_ = false;

    // ─── GPU 编排子算子（经 create_sub 由 registry 构造，配置驱动） ───
    // 刻意**不加入 subs_**：避免污染 parameters() / init_params / sync 的遍历语义
    // （它们不是计算链的一部分，只是 backward_gpu_tensor 内的组装工具）。
    std::shared_ptr<ChannelSliceOperator> slice_op_;   // 通道拆分原语
    std::shared_ptr<ElementwiseAddOperator> add_op_;   // 梯度累加原语
};

} // namespace AI::neural_network::operators
