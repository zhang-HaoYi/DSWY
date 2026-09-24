// yolov8_loss.h - YOLOv8 联合损失函数
// 组合 CIoU + BCE + DFL 三个子损失，通过权重系数加权求和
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

// YOLOv8 联合损失：box_weight * CIoU + cls_weight * BCE + dfl_weight * DFL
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

    // 权重
    float box_weight_ = 7.5f;
    float cls_weight_ = 0.5f;
    float dfl_weight_ = 1.5f;

    // 负样本是否参与分类 BCE（target=0）。
    // 对齐 ultralytics v8DetectionLoss：分类损失在全部 anchor 上计算（负样本 target=0），
    // 只有 box/DFL 才限定在正样本（fg_mask）上。关掉会让冗余 anchor 的分类分数永不被压低，
    // 推理时凭随机分数越过 conf 阈值，输出其未训练 DFL 解出的大框。
    // 参与时分母为全 anchor 数 na（单图可收敛到完美框）；÷tss 会把 cls 梯度放大约 8400×
    // 导致验证零框（2026-09-22 实测回退）。box/DFL 仍 ÷ num_pos。
    bool cls_loss_on_negatives_ = true;

    // 最佳锚点开顶（negMax 门控，默认开）：
    // soft×w 天花板使最佳正样本 target≈max_iou×w<1，负样本全抑制后 (p−t)/na 把
    // 完美框置信度持续拉低。本开关在「负样本最高分 negMax < top_boost_negmax」
    // （即废框已压下去）后，对每 GT 对齐度最高的 anchor 将正类 target 提为 1.0，
    // 给完美框 1.0 的收敛点。前期 negMax 高 → 门关 → 行为与官方 TAA 一致。
    bool top_boost_ = true;
    float top_boost_negmax_ = 0.5f;     // 门控阈值：negMax 惯性量低于此值才开顶
    float top_boost_ema_ = 0.9f;        // 惯性系数 α（EMA = α·prev + (1-α)·cur）
    float top_boost_gtmin_ = 0.5f;      // per-GT 匹配质量门槛：本 GT 最佳 soft ≥ 此值才抬（防多图烂匹配 GT 被抬成假 1.0）
    mutable bool warned_cid_mismatch_ = false;  // GT 类别 id 越界告警只发一次（防刷屏；lambda 常量捕获内需 mutable）
    // 惯性门控说明：单点 negMax 不可靠——多图下会从 0 反弹回高值（门来回开关 →
    // target 在 1.0 与 soft 间振荡），偶发"诈0"批次又会误开门锁。
    // 用 negMax 的 EMA 做软滞回：偶发低值拉不动 EMA，持续收敛才开门，
    // 真实回归（negMax 持续走高）也能自然回关。
    mutable float negmax_ema_ = 1.0f;   // 初值 1.0 = 门关，保护前期训练
    // 开顶诊断（日志）：门开后每次损失调用输出一条轨迹
    //（被顶 anchor 坐标 + 类分数 p + 解码框 IoU——p 不涨/换人/框偏移一目了然）
    mutable bool top_boost_logged_ = false;
    mutable int top_boost_calls_ = 0;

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

    // 诊断（只读，不参与反传）：区分「高置信负样本」vs「中心偏出却仍是正样本」
    mutable int last_num_pos_ = 0;
    mutable int last_num_neg_high_ = 0;   // 负样本中 sigmoid(p)≥0.5 的个数
    mutable float last_neg_max_p_ = 1.0f; // 负样本最高 sigmoid(p)（初值 1.0 = top_boost 门关，保护前期训练）

    // 内部辅助：计算联合损失（供 compute 和 gradient 共用）
    float compute_loss_impl(const float* pred_data, size_t pred_size,
                           const float* target_data, size_t target_size) const;

    // 内部辅助：计算损失 + 解析梯度（供 gradient 使用）
    float compute_loss_impl_with_grad(const float* pred_data, size_t pred_size,
                                     const float* target_data, size_t target_size,
                                     float* grad_out) const;
};

} // namespace AI::neural_network::loss
