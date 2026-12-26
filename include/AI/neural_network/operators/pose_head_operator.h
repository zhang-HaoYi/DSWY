// pose_head_operator.h - YOLOv8-pose 关键点头复合算子（CPU 前向 + 训练态反向 + GPU 常驻）
//
// 契约来源（T2 frontend_onnx matcher 的识图结果 + T3 lower.cpp 的 pose_head OperatorDesc）：
// - 输入：三尺度特征图（通道 = in_channels_list，逐尺度不同；执行器按通道数匹配，
//   不假定入参顺序）；
// - 结构：每尺度分支 = (branch_depth-1) 层 3×3 Conv-BN-SiLU + 1 个 1×1 Conv2d 尾；
//   通道取自 cbs_channels（scale-major 展平，每尺度 branch_depth 项，末项 = 3K 尾通道），
//   首层输入通道取自 in_channels_list；
// - 输出：图内已解码（decode_folded=true）⇒ 算子输出即 letterbox 像素：
//   逐尺度 conv [1,3K,H_s,W_s] → reshape [1,3K,A_s] → 跨尺度 concat(axis=2) → [1,3K,A]
//   → reshape [1,K,3,A] 的语义（K 个点 × {x,y,vis}）：
//     x = (2*x_raw + col) * stride、y = (2*y_raw + row) * stride、vis = sigmoid(vis_raw)
//   其中 (col,row) 是该尺度锚点网格索引（图上 Constant 的实测值口径：row0 = x 索引、
//   row1 = y 索引，见 build/t14_pose_evidence/s10_t2_kpt_consts.json 与
//   matcher.cpp 的 anchor 网格自证），stride 取自 params.strides；
//   通道序 = k0_x,k0_y,k0_vis,k1_x,...（与图输出 output0 的 kpt 段逐行对应）。
// - 解码语义逐字按 ONNX 图还原：不得再 dfl_decode、不得二次 sigmoid（C7）。
//
// 训练态能力（T2）：
// - CPU 反向：backward_multi 先反解码（x/y 乘 2*stride、vis 按 sigmoid 导数；当
//   kpt_vis_grad_logit_space=true（训练 plan 由 apply_task_head_specs 注入）时 vis
//   通道直通上游梯度——该梯度已是 logit 空间 p-v，不再乘 v(1-v)）到各尺度卷积输出，
//   再逐尺度逆序子链反向（1x1 尾 conv → CBS...），返回各尺度输入梯度；
//   参数梯度由子算子 backward 原地累加进 Parameter::grad。
// - GPU 常驻：forward_multi_device 逐尺度子链 forward_device + pose_decode 着色器
//   （跨尺度拼接与解码折叠进一个核）；backward_gpu_multi_tensor 走 pose_decode_bwd
//   拆回各尺度梯度后逐尺度逆序 backward_gpu_tensor，全程不出 GPU（参数梯度写 GPU
//   pending，由会话批尾统一读回）。着色器继承库内 fp16 packed / 累加 fp32 / 半字原子写
//   约定（C4）。GPU 失败由会话按既有通道回退 CPU 并计数，不静默。
// - 反向几何只认前向缓存（三尺度形状/尺度映射/原始卷积输出），不重算形状。
//
// 全程 mylib::result，不抛异常；无模型名/类别数/关键点数特判（C11：结构只由 IR params 决定）。

#pragma once

#include "AI/neural_network/operators/composite_operator.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/gpu/gpu_operator.h"
#include "AI/neural_network/gpu/compute_io.h"

#include <memory>
#include <string>
#include <vector>

namespace AI::neural_network::operators {

// 关键点分支复合算子（YOLOv8-pose 头，CPU 前向 + 训练态反向 + GPU 常驻）
class PoseHeadOperator : public CompositeOperator, public gpu::GpuOperator {
public:
    PoseHeadOperator() = default;
    ~PoseHeadOperator() override = default;

    // 从 OperatorConfig 读取 IR params 并真建每尺度子算子链
    // （branch_depth-1 层 ConvBnSiLU + 1 层 Conv2d 尾；参数任一不自洽 ⇒ 确定性失败）
    mylib::result<void> setup(const OperatorConfig& config);

    // 单输入前向：pose_head 是多尺度复合头，单输入无意义（照 DetectHeadOperator 口径）
    mylib::result<Tensor> forward(const Tensor& input) override;

    // 多输入前向：三尺度特征图 → 已解码关键点 [N, 3K, A]（letterbox 像素 + vis 已 sigmoid）
    mylib::result<Tensor> forward_multi(const std::vector<Tensor>& inputs) override;

    // 反向：已解码输出梯度 → 反解码 → 逆序子链 → 各尺度输入梯度（CPU）
    mylib::result<Tensor> backward(const Tensor& grad_output) override;
    mylib::result<std::vector<Tensor>> backward_multi(const Tensor& grad_output) override;

    // 算子类型
    std::string type() const override;

    // ── GPU 常驻（T2）──
    bool supports_gpu() const override { return true; }
    mylib::result<gpu::ComputeOutput> forward_multi_device(
        const std::vector<gpu::ComputeInput>& inputs) override;
    mylib::result<std::vector<gpu::GpuTensor>> backward_gpu_multi_tensor(
        const gpu::GpuTensor& grad_output) override;

    // Prologue/Epilogue/sync 钩子：递归下沉到各尺度带参层
    void warm_prologue_params(LayoutKind layout) override;
    void flush_param_grads_to_parameters() override;
    void collect_pending_param_grads(std::vector<gpu::GpuTensor*>& out) override;
    void finish_pending_param_grads(bool ok) override;
    void clear_pending_param_grads() override;
    bool sync_cpu_backward_cache_from_gpu() override;

    // ─── 只读访问器（诊断/取证）───
    int kpt_channels() const { return kpt_channels_; }
    int kpt_points() const { return kpt_points_; }
    int branch_depth() const { return branch_depth_; }
    bool decode_folded() const { return decode_folded_; }
    const std::vector<int>& strides() const { return strides_; }
    const std::vector<int>& in_channels_list() const { return in_channels_list_; }
    const std::vector<int>& cbs_channels() const { return cbs_channels_; }

private:
    // 参数快照（setup 时来自 IR params；forward 只读）
    int kpt_channels_ = 0;   // 3K
    int kpt_points_ = 0;     // K = kpt_shape[0]
    int branch_depth_ = 0;   // 每尺度层数（CBS×n + 1×1 尾）
    std::vector<int> strides_;          // 三尺度 stride（锚点解码用）
    std::vector<int> in_channels_list_; // 三尺度输入通道
    std::vector<int> cbs_channels_;     // scale-major 展平，每尺度 branch_depth 项
    bool decode_folded_ = false;
    // vis 通道反向是否直通（上游是 logit 空间梯度）：训练 plan 由 apply_task_head_specs
    // 注入 kpt_vis_grad_logit_space=1；缺省 false = 对本算子输出求真实导数（乘 v(1-v)）。
    bool vis_grad_logit_space_ = false;
    bool ready_ = false;

    // 逐尺度分支层（scale-major；同时按同一序注册到 CompositeOperator 基类，
    // 使 parameters()/BN 递归序与前端权重包同序：每层 [conv.W, conv.b, gamma, beta]，
    // 尾层 [W, b]）
    std::vector<std::vector<std::shared_ptr<OperatorBase>>> branches_;

    // ── 前向缓存（反向几何与反解码的唯一定义域，CPU/GPU 共用；按节点输入序记录）──
    std::size_t cached_batch_ = 0;
    std::vector<int> cached_scale_of_;                     // 节点输入下标 → 尺度下标
    std::vector<std::vector<std::size_t>> cached_input_shapes_;  // 节点输入序 [N,C,H,W]
    std::vector<std::vector<std::size_t>> cached_scale_shapes_;  // 尺度序 [N,kc,H,W]
    std::vector<std::size_t> cached_ws_;                   // 尺度序 W_s
    std::vector<Tensor> cached_raw_;                       // 尺度序：分支原始输出（解码前）
    std::vector<gpu::GpuTensor> cached_raw_gpu_;           // 尺度序：GPU 分支原始输出
    bool gpu_forward_valid_ = false;                       // 本轮前向是否为 GPU 路径
};

} // namespace AI::neural_network::operators
