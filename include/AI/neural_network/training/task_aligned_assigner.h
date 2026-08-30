// task_aligned_assigner.h - Task-Aligned 目标分配器
// 基于 Task-Aligned Assigner（TOOD / RTMDet）的分配策略
//
// 分配策略：
// - 计算每个 (anchor, gt) 对的匹配分数：score^alpha * IoU^beta
// - 按匹配分数降序选取 topk 个正样本
// - IoU 使用标准框 IoU（xcycwh 转 xyxy 后计算）
//
// 参数：
// - topk: 每个 GT 选取的 top-k 正样本数（默认 10）
// - alpha: 分类分数指数（默认 0.5）
// - beta: IoU 指数（默认 6.0）
//
// 设计约束：
// - 全程 mylib::result，不抛异常
// - 跨平台，仅依赖 C++17/20 标准库

#pragma once

#include <vector>
#include <string>
#include <memory>
#include <utility>
#include "AI/neural_network/training/assigner.h"

namespace AI::neural_network::training {

class TaskAlignedAssigner : public AssignerBase {
public:
    // 构造函数（使用默认参数）
    TaskAlignedAssigner() = default;

    // 构造函数（指定参数）
    TaskAlignedAssigner(int topk, float alpha, float beta);

    // ─── AssignerBase 接口 ───
    AssignerResult assign(
        const std::vector<Tensor>& pred_boxes,
        const std::vector<Tensor>& pred_scores,
        const std::vector<Target>& gt_targets) const override;

    std::string type() const override;

    // ─── 参数访问 ───
    int topk() const { return topk_; }
    float alpha() const { return alpha_; }
    float beta() const { return beta_; }

    // 从 [N, 5] Tensor（每行 [class_id, xc, yc, w, h]）解析出 Target 列表
    static std::vector<Target> parse_tensor_targets(const Tensor& target_tensor);

private:
    int topk_ = 10;      // 每个 GT 选取的 top-k 正样本数
    float alpha_ = 0.5f; // 分类分数指数
    float beta_ = 6.0f;  // IoU 指数

    // 计算两个框的 IoU（xcycwh → xyxy → IoU）
    static float compute_iou(const Target& a, const Target& b);

    // xcycwh → xyxy 转换
    static void xcycwh_to_xyxy(float xc, float yc, float w, float h,
                                float& x1, float& y1, float& x2, float& y2);
};

} // namespace AI::neural_network::training
