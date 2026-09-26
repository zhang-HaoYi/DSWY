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

    // ─── 只读观测（测试/诊断用，不提供写入口）───
    // 累积后的请求分配器类型（配置驱动：只有显式传入 assigner_type 才改变）
    const std::string& assigner_type() const { return setup_assigner_type_; }
    // 当前生效的分配器实例（setup 每次按累积类型新建）
    const std::shared_ptr<training::AssignerBase>& assigner() const { return assigner_; }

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

    mutable bool warned_cid_mismatch_ = false;  // GT 类别 id 越界告警只发一次（防刷屏；lambda 常量捕获内需 mutable）

    // detect head 元数据（配置驱动，从网络配置提取）
    int num_classes_ = 80;
    int reg_max_ = 16;
    // 配置驱动：raw 输出块顺序（与 detect_head 的 block_order 同读，单一事实源）
    std::string block_order_ = "cls_first";     // "reg_first"|"cls_first"：raw 块顺序
    mutable std::vector<std::pair<int,int>> scale_sizes_;  // {(H,W)} per scale（mutable 允许 compute/gradient 自动推断）

    // 目标分配器（配置驱动：assigner_type 经 AssignerRegistry 创建，累积成员默认 cqglw_taa）
    std::shared_ptr<training::AssignerBase> assigner_;
    // 累积的分配器类型（跨 setup 调用保留）：params 里有 assigner_type 键才更新，
    // 缺键保留旧值——与白名单键 setup_assigner_params_ 的累积语义一致。
    // 配置驱动：JSON build 期设的类型不会被后续不带该键的 setup 打回内建默认。
    std::string setup_assigner_type_ = "cqglw_taa";
    // 分配器白名单参数的**累积**结果（跨 setup 调用保留，同名键新值覆盖旧值）。
    // setup 可被多次调用（DAGTrainer::build 注入 JSON loss.params → run() 再覆盖注入），
    // 而每次都新建分配器；不累积则二次调用不带的 JSON 键（alpha/topk/eps/greedy_fallback…）
    // 会被静默丢弃。每次创建分配器后用本成员（合并后）configure。
    std::map<std::string, std::any> setup_assigner_params_;

    // 最近一次损失值（mutable 允许 const 方法中更新）
    mutable float last_box_ = 0.0f;
    mutable float last_cls_ = 0.0f;
    mutable float last_dfl_ = 0.0f;

    // 诊断（只读，不参与反传）：区分「高置信负样本」vs「中心偏出却仍是正样本」
    mutable int last_num_pos_ = 0;
    mutable int last_num_neg_high_ = 0;   // 负样本中 sigmoid(p)≥0.5 的个数
    mutable float last_neg_max_p_ = 1.0f; // 负样本最高 sigmoid(p)

    // 内部辅助：计算联合损失（供 compute 和 gradient 共用）
    float compute_loss_impl(const float* pred_data, size_t pred_size,
                           const float* target_data, size_t target_size) const;

    // 内部辅助：计算损失 + 解析梯度（供 gradient 使用）
    float compute_loss_impl_with_grad(const float* pred_data, size_t pred_size,
                                     const float* target_data, size_t target_size,
                                     float* grad_out) const;
};

} // namespace AI::neural_network::loss
