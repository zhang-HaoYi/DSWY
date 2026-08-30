// task_aligned_assigner.cpp - Task-Aligned 目标分配器实现
// 基于 Task-Aligned Assigner（TOOD / RTMDet）的分配策略
//
// 分配流程：
// 1. 展平所有 batch 预测框/分数
// 2. 对每个 GT，计算与所有 anchor 的 IoU 和分类分数
// 3. 匹配分数 = score^alpha * IoU^beta
// 4. 降序排序，选取 topk 个正样本
// 5. 未被选中的 anchor 标记为负样本（class_id = -1）

#include "AI/neural_network/training/task_aligned_assigner.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace AI::neural_network::training {

// ─── 构造函数 ───

TaskAlignedAssigner::TaskAlignedAssigner(int topk, float alpha, float beta)
    : topk_(topk), alpha_(alpha), beta_(beta) {}

// ─── xcycwh → xyxy ───

void TaskAlignedAssigner::xcycwh_to_xyxy(float xc, float yc, float w, float h,
                                           float& x1, float& y1, float& x2, float& y2) {
    x1 = xc - w * 0.5f;
    y1 = yc - h * 0.5f;
    x2 = xc + w * 0.5f;
    y2 = yc + h * 0.5f;
}

// ─── IoU 计算 ───

float TaskAlignedAssigner::compute_iou(const Target& a, const Target& b) {
    float ax1, ay1, ax2, ay2;
    xcycwh_to_xyxy(a.xc, a.yc, a.w, a.h, ax1, ay1, ax2, ay2);

    float bx1, by1, bx2, by2;
    xcycwh_to_xyxy(b.xc, b.yc, b.w, b.h, bx1, by1, bx2, by2);

    float ix1 = std::max(ax1, bx1);
    float iy1 = std::max(ay1, by1);
    float ix2 = std::min(ax2, bx2);
    float iy2 = std::min(ay2, by2);

    float inter_area = std::max(0.0f, ix2 - ix1) * std::max(0.0f, iy2 - iy1);
    float area_a = a.w * a.h;
    float area_b = b.w * b.h;
    float union_area = area_a + area_b - inter_area;

    if (union_area <= 0.0f) {
        return 0.0f;
    }
    return inter_area / union_area;
}

// ─── 分配主流程 ───

AssignerResult TaskAlignedAssigner::assign(
    const std::vector<Tensor>& pred_boxes,
    const std::vector<Tensor>& pred_scores,
    const std::vector<Target>& gt_targets) const {

    // 计算总 anchor 数
    size_t total_anchors = 0;
    for (const auto& boxes : pred_boxes) {
        // boxes 形状 [num_anchors, 4]
        if (boxes.size() >= 4) {
            total_anchors += boxes.size() / 4;
        }
    }

    // 初始化结果：所有 anchor 默认为负样本
    AssignerResult result;
    result.target_classes.assign(total_anchors, -1);
    result.target_boxes.resize(total_anchors, Target{-1, 0, 0, 0, 0});
    result.target_scores.assign(total_anchors, 0.0f);

    // 如果没有 GT，直接返回全负样本
    if (gt_targets.empty()) {
        return result;
    }

    // 获取预测分数的类别数（假设 pred_scores[0] 形状 [num_anchors, num_classes]）
    size_t num_classes = 0;
    if (!pred_scores.empty() && pred_scores[0].size() > 0) {
        // 假设 shape 是 [N, C]，data.size() = N * C
        // 我们需要推断 C，这里从第一个 pred_scores 获取
        // 由于 Tensor 不直接暴露 shape 的第二维，我们用 total_anchors 推断
        num_classes = pred_scores[0].size() / (pred_scores[0].size() / (pred_scores[0].dim(0) > 0 ? pred_scores[0].dim(0) : 1));
        // 简化：取每个 pred_scores tensor 的第二个维度
        // Tensor shape 是 [N, C]，所以 data.size() = N * C
        // N = boxes.size() / 4 (来自对应的 pred_boxes)
        if (!pred_boxes.empty() && pred_boxes[0].size() >= 4) {
            size_t n = pred_boxes[0].size() / 4;
            if (n > 0) {
                num_classes = pred_scores[0].size() / n;
            }
        }
    }

    if (num_classes == 0) {
        return result;
    }

    // 展平所有预测框和分数到连续数组
    // flat_boxes: [total_anchors * 4]
    // flat_scores: [total_anchors * num_classes]
    core::aligned_vector<float> flat_boxes(total_anchors * 4, 0.0f);
    core::aligned_vector<float> flat_scores(total_anchors * num_classes, 0.0f);

    size_t offset = 0;
    for (size_t b = 0; b < pred_boxes.size(); ++b) {
        size_t n = pred_boxes[b].size() / 4;
        std::copy(pred_boxes[b].data(), pred_boxes[b].data() + n * 4,
                  flat_boxes.data() + offset * 4);

        if (b < pred_scores.size()) {
            size_t sc = pred_scores[b].size();
            size_t copy_len = std::min(sc, n * num_classes);
            std::copy(pred_scores[b].data(), pred_scores[b].data() + copy_len,
                      flat_scores.data() + offset * num_classes);
        }
        offset += n;
    }

    // 对每个 GT，计算匹配分数并选取 topk
    for (const auto& gt : gt_targets) {
        if (gt.class_id < 0) {
            continue;
        }

        // 计算每个 anchor 与该 GT 的匹配分数
        std::vector<std::pair<size_t, float>> anchor_scores;
        anchor_scores.reserve(total_anchors);

        for (size_t i = 0; i < total_anchors; ++i) {
            // 从 flat_boxes 提取预测框
            Target pred_box;
            pred_box.xc = flat_boxes[i * 4 + 0];
            pred_box.yc = flat_boxes[i * 4 + 1];
            pred_box.w  = flat_boxes[i * 4 + 2];
            pred_box.h  = flat_boxes[i * 4 + 3];

            // IoU
            float iou = compute_iou(pred_box, gt);

            // 分类分数（取 GT 类别的分数）
            float cls_score = flat_scores[i * num_classes + gt.class_id];

            // 匹配分数 = score^alpha * IoU^beta
            float match_score = std::pow(cls_score + 1e-8f, alpha_) *
                                std::pow(iou + 1e-8f, beta_);

            anchor_scores.emplace_back(i, match_score);
        }

        // 降序排序（分数高的优先）
        std::sort(anchor_scores.begin(), anchor_scores.end(),
                  [](const auto& a, const auto& b) {
                      return a.second > b.second;
                  });

        // 选取 topk 个正样本
        int k = std::min(topk_, static_cast<int>(anchor_scores.size()));
        for (int j = 0; j < k; ++j) {
            size_t anchor_idx = anchor_scores[j].first;

            // 如果该 anchor 已被分配给另一个 GT，检查当前 GT 是否更好
            if (result.target_classes[anchor_idx] >= 0) {
                // 已分配，跳过（先到先得，简化实现）
                continue;
            }

            result.target_classes[anchor_idx] = gt.class_id;
            result.target_boxes[anchor_idx] = gt;
            result.target_scores[anchor_idx] = 1.0f;
        }
    }

    return result;
}

// ─── 从 [N, 5] Tensor 解析 Target 列表 ───

std::vector<Target> TaskAlignedAssigner::parse_tensor_targets(const Tensor& target_tensor) {
    std::vector<Target> targets;
    // 期望形状 [N, 5]，每行 [class_id, xc, yc, w, h]
    if (target_tensor.ndim() != 2 || target_tensor.dim(1) != 5) {
        return targets;  // 形状不匹配，返回空
    }
    size_t n = target_tensor.dim(0);
    if (n == 0 || target_tensor.size() == 0) {
        return targets;
    }
    const float* data = target_tensor.data();
    targets.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        Target t;
        t.class_id = static_cast<int>(data[i * 5 + 0]);
        t.xc = data[i * 5 + 1];
        t.yc = data[i * 5 + 2];
        t.w  = data[i * 5 + 3];
        t.h  = data[i * 5 + 4];
        targets.push_back(t);
    }
    return targets;
}

// ─── 类型标识 ───

std::string TaskAlignedAssigner::type() const {
    return "task_aligned";
}

} // namespace AI::neural_network::training
