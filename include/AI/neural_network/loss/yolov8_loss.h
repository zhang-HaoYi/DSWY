// yolov8_loss.h - YOLOv8 联合损失函数
// 组合 CIoU + BCE + DFL 三个子损失，通过权重系数加权求和
//
// 对齐 ultralytics v8.3.0 v8DetectionLoss（配置驱动，不改通用训练器）：
// - cls：全量 anchor soft one-hot BCE，分母 target_scores_sum = max(Σ soft, 1)
// - box/DFL：仅正样本，乘 TAA soft 权重，分母同 tss
// - 负样本 target=0 参与 cls（cls_loss_on_negatives_，默认 true）
// - topk/alpha/beta 经 params 配置；YOLOv8 检测默认 topk=10（v8DetectionLoss）
//
// 功能：
// - Yolov8Loss：YOLOv8 完整训练损失（box回归 + 类别分类 + 分布聚焦）
// - 通过 LossRegistry 注册为 "yolov8" 类型
// - setup() 从参数 map 读取权重配置和 detect head 元数据
// - compute() 解析 detect head 1D 输出，DFL 解码，GT 分配，计算损失
// - format_loss() 输出每个子损失的详细信息
//
// 设计约束：
// - 全程 mylib::result，不抛异常
// - 配置驱动：通过元数据理解 detect head 输出布局，不硬编码特定架构

#pragma once

#include "AI/neural_network/core/loss.h"
#include "AI/neural_network/training/assigner.h"
#include <vector>
#include <memory>
#include <utility>
#include <map>
#include <any>

namespace AI::neural_network::loss {

// YOLOv8 联合损失：box_weight * soft-CIoU + cls_weight * soft-BCE + dfl_weight * soft-DFL
// 归一化对齐 v8DetectionLoss：box/dfl ÷ target_scores_sum；cls 默认同 tss
class Yolov8Loss : public LossBase {
public:
    Yolov8Loss();

    // 从参数 map 读取：
    // - 权重: box_weight, cls_weight, dfl_weight
    // - detect head 元数据: num_classes, reg_max, scale_sizes (vector of {H,W})
    mylib::result<void> setup(const std::map<std::string, std::any>& params) override;

    // 计算联合损失
    mylib::result<float> compute(const Tensor& pred, const Tensor& target) override;

    // 计算梯度（数值微分近似）
    mylib::result<Tensor> gradient(const Tensor& pred, const Tensor& target) override;

    std::string type() const override { return "yolov8"; }

    // 格式化最近一次损失值（含子损失详情）
    std::string format_loss() const override;

    // 序列化配置
    mylib::result<std::string> serialize_config() const override;

private:
    // 子损失
    std::shared_ptr<LossBase> ciou_loss_;
    std::shared_ptr<LossBase> bce_loss_;
    std::shared_ptr<LossBase> dfl_loss_;

    // 权重（对齐官方默认 hyp：box=7.5, cls=0.5, dfl=1.5）
    float box_weight_ = 7.5f;
    float cls_weight_ = 0.5f;
    float dfl_weight_ = 1.5f;

    // 负样本是否参与分类 BCE（target=0）。
    // 对齐 ultralytics v8DetectionLoss：分类损失在全部 anchor 上计算（负样本 target=0），
    // 只有 box/DFL 才限定在正样本（fg_mask）上。关掉会让冗余 anchor 的分类分数永不被压低，
    // 推理时凭随机分数越过 conf 阈值，输出其未训练 DFL 解出的大框。
    // 开启时 cls 分母为 target_scores_sum；关闭时退回 num_pos（非官方模式）。
    bool cls_loss_on_negatives_ = true;

    // detect head 元数据（配置驱动，从网络配置提取）
    int num_classes_ = 80;
    int reg_max_ = 16;
    // 配置驱动：raw 输出块顺序（与 detect_head 的 block_order 同读，单一事实源）
    std::string block_order_ = "cls_first";     // "reg_first"|"cls_first"：raw 块顺序
    mutable std::vector<std::pair<int,int>> scale_sizes_;  // {(H,W)} per scale（mutable 允许 compute/gradient 自动推断）

    // 目标分配器（配置驱动：assigner_type 经 AssignerRegistry 创建，默认 task_aligned）
    std::shared_ptr<training::AssignerBase> assigner_;

    // 最近一次损失值（mutable 允许 const 方法中更新）
    mutable float last_box_ = 0.0f;
    mutable float last_cls_ = 0.0f;
    mutable float last_dfl_ = 0.0f;

    // 内部辅助：计算联合损失（供 compute 和 gradient 共用）
    float compute_loss_impl(const float* pred_data, size_t pred_size,
                           const float* target_data, size_t target_size) const;

    // 内部辅助：计算损失 + 解析梯度（供 gradient 使用）
    float compute_loss_impl_with_grad(const float* pred_data, size_t pred_size,
                                     const float* target_data, size_t target_size,
                                     float* grad_out) const;
};

} // namespace AI::neural_network::loss
