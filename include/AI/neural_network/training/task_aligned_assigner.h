// task_aligned_assigner.h - Task-Aligned 目标分配器
// 基于 Task-Aligned Assigner（TOOD / RTMDet / Ultralytics YOLOv8）的分配策略
// 语义对齐旧分支 AI::network::compatible::yolov8::task_aligned_assigner（生产验证）
//
// 分配策略：
// - 对齐度 align = sigmoid(score)^α × IoU^β（α=0.5, β=6.0，官方默认）
// - anchor 网格中心落在 GT 内的候选才参与分配（select_candidates_in_gts）
// - 每个 GT 按对齐度降序选取 topk 个正样本；正样本 soft 标签按该 GT 最大对齐度归一化
//
// 参数：
// - topk:   每个 GT 选取的 top-k 正样本数（默认 13，官方值）
// - alpha:  分类分数指数（默认 0.5）
// - beta:   IoU 指数（默认 6.0）
// - eps:    数值稳定常量（默认 1e-9）
// - min_iou: 正样本最低 IoU（默认 0=不启用；>0 时在 center-in-GT 之上再过滤）
//
// 设计约束：
// - 全程 mylib::result，不抛异常
// - 跨平台，仅依赖 C++17/20 标准库

#pragma once

#include <vector>
#include <array>
#include <utility>
#include <string>
#include <map>
#include <any>

#include "AI/neural_network/training/assigner.h"
#include "AI/neural_network/core/tensor.h"

namespace AI::neural_network::training {

class TaskAlignedAssigner : public AssignerBase {
public:
    // 构造函数（默认参数对齐官方：topk=13, alpha=0.5, beta=6.0）
    TaskAlignedAssigner(int topk = 13, float alpha = 0.5f, float beta = 6.0f);

    // ─── AssignerBase 接口 ───
    mylib::result<AssignerResult> assign(
        const std::vector<std::pair<float, float>>& anchor_centers,
        const std::vector<std::array<float, 4>>& pred_boxes,
        const std::vector<std::vector<float>>& pred_scores,
        const std::vector<Target>& gt_targets) const override;

    void configure(const std::map<std::string, std::any>& params) override;

    std::string type() const override;

    // ─── 参数访问 ───
    int topk() const { return topk_; }
    float alpha() const { return alpha_; }
    float beta() const { return beta_; }
    float min_iou() const { return min_iou_; }

    // 从 [N, 5] Tensor（每行 [class_id, l, t, r, b]）解析出 Target 列表
    static std::vector<Target> parse_tensor_targets(const Tensor& target_tensor);

private:
    int topk_ = 13;      // 每个 GT 选取的 top-k 正样本数
    float alpha_ = 0.5f; // 分类分数指数
    float beta_ = 6.0f;  // IoU 指数
    float eps_ = 1e-9f;  // 数值稳定常量
    float min_iou_ = 0.0f;  // 正样本最低 IoU（0=关闭）

    // 计算两个 ltrb 框的 IoU（al,at,ar,ab 与 bl,bt,br,bb 同名坐标）
    static float compute_iou(float al, float at, float ar, float ab,
                             float bl, float bt, float br, float bb);

    // 内部 sigmoid（数值稳定）
    static float sigmoid_(float x);
};

} // namespace AI::neural_network::training