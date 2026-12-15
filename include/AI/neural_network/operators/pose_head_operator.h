// pose_head_operator.h - YOLOv8-pose 关键点头复合算子（CPU 前向，阶段 1）
//
// 契约来源（T2 frontend_onnx matcher 的识图结果 + T3 lower.cpp 的 pose_head OperatorDesc）：
// - 输入：三尺度特征图（通道 = in_channels_list，逐尺度不同；执行器按通道数匹配，
//   不假定入参顺序）；
// - 结构：每尺度分支 = (branch_depth-1) 层 3×3 Conv-BN-SiLU + 1 个 1×1 Conv2d 尾；
//   通道取自 cbs_channels（**scale-major 展平**，每尺度 branch_depth 项，末项 = 3K 尾通道），
//   首层输入通道取自 in_channels_list；
// - 输出：图内已解码（decode_folded=true）⇒ 算子输出即 letterbox 像素：
//   逐尺度 conv [1,3K,H_s,W_s] → reshape [1,3K,A_s] → 跨尺度 concat(axis=2) → [1,3K,A]
//   → reshape [1,K,3,A] 的语义（K 个点 × {x,y,vis}）：
//     x = (2*x_raw + col) * stride、y = (2*y_raw + row) * stride、vis = sigmoid(vis_raw)
//   其中 (col,row) 是该尺度锚点网格索引（图上 Constant 的实测值口径：row0 = x 索引、
//   row1 = y 索引，见 build/t14_pose_evidence/s10_t2_kpt_consts.json 与
//   matcher.cpp 的 anchor 网格自证），stride 取自 params.strides；
//   通道序 = k0_x,k0_y,k0_vis,k1_x,...（与图输出 output0 的 kpt 段逐行对应）。
// - 解码语义逐字按 ONNX 图还原：**不得**再 dfl_decode、**不得**二次 sigmoid（C7）。
//
// 阶段 1（方案 §6 T5）：只做 CPU 前向。
// - 无 GPU 入口：supports_gpu() 恒 false ⇒ 执行器按「无 GPU 入口/编译期未选 dx12 ⇒
//   CPU + 计数」既有通道处理（gpu_device_plan.cpp:129-134、gpu_executor.cpp:749-756），
//   不引入 V3R1015 镜像失败；
// - 无反向入口：本算子只服务推理侧已解码输出，backward/backward_multi 给确定性 failure
//   （不伪装成可训练路径）；训练计划（PlanVariant::train）不由本算子承载。
//
// 全程 mylib::result，不抛异常；无模型名/类别数/关键点数特判（C11：结构只由 IR params 决定）。

#pragma once

#include "AI/neural_network/operators/composite_operator.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/core/tensor.h"

#include <memory>
#include <string>
#include <vector>

namespace AI::neural_network::operators {

// 关键点分支复合算子（YOLOv8-pose 头，CPU 前向阶段 1）
class PoseHeadOperator : public CompositeOperator {
public:
    PoseHeadOperator() = default;
    ~PoseHeadOperator() override = default;

    // 从 OperatorConfig 读取 IR params 并**真建**每尺度子算子链
    // （branch_depth-1 层 ConvBnSiLU + 1 层 Conv2d 尾；参数任一不自洽 ⇒ 确定性失败）
    mylib::result<void> setup(const OperatorConfig& config);

    // 单输入前向：pose_head 是多尺度复合头，单输入无意义（照 DetectHeadOperator 口径）
    mylib::result<Tensor> forward(const Tensor& input) override;

    // 多输入前向：三尺度特征图 → 已解码关键点 [N, 3K, A]（letterbox 像素 + vis 已 sigmoid）
    mylib::result<Tensor> forward_multi(const std::vector<Tensor>& inputs) override;

    // 阶段 1 无反向入口（已解码输出为推理专用；不伪装可训练路径）
    mylib::result<Tensor> backward(const Tensor& grad_output) override;
    mylib::result<std::vector<Tensor>> backward_multi(const Tensor& grad_output) override;

    // 算子类型
    std::string type() const override;

    // 阶段 1 无 GPU 入口（执行器据此计入「无 GPU 入口 ⇒ 显式回退 CPU + 计数」通道）
    bool supports_gpu() const override { return false; }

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
    bool ready_ = false;

    // 逐尺度分支层（scale-major；同时按同一序注册到 CompositeOperator 基类，
    // 使 parameters()/BN 递归序与前端权重包同序：每层 [conv.W, conv.b, gamma, beta]，
    // 尾层 [W, b]）
    std::vector<std::vector<std::shared_ptr<OperatorBase>>> branches_;
};

} // namespace AI::neural_network::operators
