// target_assigner.h - YOLOv8 目标分配器（TaskAlignedAssigner）
//
// 功能：
// - 实现TaskAlignedAssigner目标分配策略
// - 为每个预测框分配正样本/负样本标签
// - 计算样本权重（基于IoU和分类得分）
// - 支持多尺度检测头
//
// 算法原理（对齐官方 Ultralytics）：
//   对齐度 = score^α × IoU^β  （α=1.0, β=6.0）
//   仅 anchor 中心落在 GT 框内的候选参与 Top-K 选择
//   一 anchor 多 GT 冲突时保留 IoU 最高的分配
//   归一化：per-GT 软归一化

#pragma once

#include "loss_config.h"
#include "core/bbox_utils.h"
#include <vector>
#include <cmath>
#include <algorithm>
#include <numeric>

namespace AI {
namespace network {
namespace compatible {
namespace yolov8 {

// 目标分配结果
struct assign_result {
    std::vector<int> assigned_gt_inds;      // 每个预测框分配的GT索引（-1表示未分配）
    std::vector<float> assigned_gt_ious;    // 每个预测框与分配GT的IoU
    std::vector<float> assigned_gt_weights; // 每个预测框的样本权重（归一化后的对齐度）
    std::vector<float> target_scores;       // 每个anchor的目标分类得分 [num_pred * num_classes]，正样本=归一化对齐度，负样本=0
    int num_classes = 0;                    // 类别数
    int num_pos = 0;                        // 正样本数量
    int num_neg = 0;                        // 负样本数量
};

// TaskAlignedAssigner - 任务对齐目标分配器
// 完全对齐官方 Ultralytics TaskAlignedAssigner
class task_aligned_assigner {
public:
    explicit task_aligned_assigner(const target_assign_config& config = target_assign_config())
        : config_(config) {}

    // 执行目标分配（对齐官方 Ultralytics）
    // pred_boxes: [N, 4] 预测框集合 (x1, y1, x2, y2)
    // gt_boxes: [M, 4] 真实框集合 (x1, y1, x2, y2)
    // pred_scores: [N, num_classes] 每个anchor的各类别预测得分（sigmoid后）
    // gt_classes: [M] 每个GT的类别ID
    // 返回：分配结果
    assign_result assign(
        const std::vector<std::vector<float>>& pred_boxes,
        const std::vector<std::vector<float>>& gt_boxes,
        const std::vector<std::vector<float>>& pred_scores,
        const std::vector<int>& gt_classes
    ) {
        assign_result result;
        const int num_pred = static_cast<int>(pred_boxes.size());
        const int num_gt = static_cast<int>(gt_boxes.size());
        const int nc = num_gt > 0 && !pred_scores.empty() && pred_scores[0].size() > 0
                       ? static_cast<int>(pred_scores[0].size()) : 1;
        result.num_classes = nc;

        // 初始化结果
        result.assigned_gt_inds.assign(num_pred, -1);
        result.assigned_gt_ious.assign(num_pred, 0.0f);
        result.assigned_gt_weights.assign(num_pred, 0.0f);
        result.target_scores.assign(static_cast<size_t>(num_pred) * nc, 0.0f);

        if (gt_boxes.empty() || num_pred == 0) {
            result.num_pos = 0;
            result.num_neg = num_pred;
            return result;
        }

        // 1. 计算IoU矩阵 [num_pred, num_gt]（使用CIoU，与官方一致）
        std::vector<std::vector<float>> iou_matrix(num_pred, std::vector<float>(num_gt, 0.0f));
        for (int i = 0; i < num_pred; ++i) {
            for (int j = 0; j < num_gt; ++j) {
                iou_matrix[i][j] = compute_ciou(pred_boxes[i], gt_boxes[j]);
            }
        }

        // 2. 计算对齐度矩阵 [num_pred, num_gt]
        // 官方：align_metric = bbox_scores^alpha * overlaps^beta
        // 其中 bbox_scores 取 GT 类别对应的预测得分
        std::vector<std::vector<float>> alignment_matrix(num_pred, std::vector<float>(num_gt, 0.0f));
        for (int i = 0; i < num_pred; ++i) {
            for (int j = 0; j < num_gt; ++j) {
                int gt_cls = (j < static_cast<int>(gt_classes.size())) ? gt_classes[j] : 0;
                float score = 0.0f;
                if (gt_cls >= 0 && gt_cls < nc && i < static_cast<int>(pred_scores.size())) {
                    score = pred_scores[i][gt_cls];
                }
                float iou = std::max(0.0f, iou_matrix[i][j]);
                alignment_matrix[i][j] = std::pow(score + config_.eps, config_.alpha) *
                                          std::pow(iou + config_.eps, config_.beta);
            }
        }

        // 3. anchor-in-GT 过滤：仅选择 anchor 中心落在 GT 框内部的候选
        // 官方：select_candidates_in_gts
        std::vector<std::vector<bool>> in_gt_mask(num_pred, std::vector<bool>(num_gt, false));
        for (int i = 0; i < num_pred; ++i) {
            float pred_cx = (pred_boxes[i][0] + pred_boxes[i][2]) * 0.5f;
            float pred_cy = (pred_boxes[i][1] + pred_boxes[i][3]) * 0.5f;
            for (int j = 0; j < num_gt; ++j) {
                in_gt_mask[i][j] = (pred_cx > gt_boxes[j][0] + config_.eps) &&
                                   (pred_cx < gt_boxes[j][2] - config_.eps) &&
                                   (pred_cy > gt_boxes[j][1] + config_.eps) &&
                                   (pred_cy < gt_boxes[j][3] - config_.eps);
            }
        }

        // 4. 为每个GT选择Top-K个最对齐的预测框（仅限 anchor-in-GT）
        std::vector<int> assigned_gt_for_pred(num_pred, -1);
        std::vector<float> assigned_iou_for_pred(num_pred, 0.0f);

        for (int gt_idx = 0; gt_idx < num_gt; ++gt_idx) {
            // 收集在 GT 框内的候选及其对齐度
            std::vector<std::pair<float, int>> candidates;
            for (int pred_idx = 0; pred_idx < num_pred; ++pred_idx) {
                if (in_gt_mask[pred_idx][gt_idx]) {
                    candidates.push_back({alignment_matrix[pred_idx][gt_idx], pred_idx});
                }
            }

            // 按对齐度降序排序
            std::sort(candidates.begin(), candidates.end(),
                [](const auto& a, const auto& b) { return a.first > b.first; });

            // 选择Top-K
            int count = 0;
            for (const auto& [align_score, pred_idx] : candidates) {
                if (count >= config_.topk) break;
                // 记录该 anchor 被此 GT 选中（后续冲突解决）
                if (assigned_gt_for_pred[pred_idx] < 0 ||
                    iou_matrix[pred_idx][gt_idx] > assigned_iou_for_pred[pred_idx]) {
                    assigned_gt_for_pred[pred_idx] = gt_idx;
                    assigned_iou_for_pred[pred_idx] = iou_matrix[pred_idx][gt_idx];
                }
                count++;
            }
        }

        // 5. 冲突解决：一 anchor 多 GT 时保留 IoU 最高的分配
        // 官方：select_highest_overlaps
        for (int i = 0; i < num_pred; ++i) {
            if (assigned_gt_for_pred[i] >= 0) {
                result.assigned_gt_inds[i] = assigned_gt_for_pred[i];
                result.assigned_gt_ious[i] = assigned_iou_for_pred[i];
                result.assigned_gt_weights[i] = alignment_matrix[i][assigned_gt_for_pred[i]];
            }
        }

        // 6. 统计正负样本数量
        result.num_pos = 0;
        for (int i = 0; i < num_pred; ++i) {
            if (result.assigned_gt_inds[i] >= 0) {
                result.num_pos++;
            } else {
                result.num_neg++;
            }
        }

        // 7. per-GT 软归一化（对齐官方）
        // 官方：
        //   pos_align_metrics = align_metric.amax(dim=-1, keepdim=True)  // 每GT最大对齐度
        //   pos_overlaps = overlaps.amax(dim=-1, keepdim=True)          // 每GT最大IoU
        //   norm = (align_metric * pos_overlaps / pos_align_metrics).amax(-2)
        //   target_scores = one_hot * norm
        if (result.num_pos > 0) {
            // 计算每 GT 的最大对齐度和最大 IoU
            std::vector<float> gt_max_align(num_gt, 0.0f);
            std::vector<float> gt_max_iou(num_gt, 0.0f);
            for (int i = 0; i < num_pred; ++i) {
                int gi = result.assigned_gt_inds[i];
                if (gi >= 0 && gi < num_gt) {
                    gt_max_align[gi] = std::max(gt_max_align[gi], result.assigned_gt_weights[i]);
                    gt_max_iou[gi] = std::max(gt_max_iou[gi], result.assigned_gt_ious[i]);
                }
            }

            // 计归一化因子：对每个正样本 anchor，norm = align * pos_overlap / pos_align_metric
            // 然后在 anchor 维度取 max（per-GT）
            std::vector<float> gt_norm(num_gt, 0.0f);
            for (int i = 0; i < num_pred; ++i) {
                int gi = result.assigned_gt_inds[i];
                if (gi >= 0 && gi < num_gt) {
                    float norm_val = 0.0f;
                    if (gt_max_align[gi] > config_.eps) {
                        norm_val = result.assigned_gt_weights[i] * gt_max_iou[gi] / gt_max_align[gi];
                    }
                    gt_norm[gi] = std::max(gt_norm[gi], norm_val);
                }
            }

            // 填充 target_scores：正样本 = one_hot(cls) * gt_norm，负样本 = 0
            for (int i = 0; i < num_pred; ++i) {
                int gi = result.assigned_gt_inds[i];
                if (gi >= 0 && gi < num_gt) {
                    int gt_cls = (gi < static_cast<int>(gt_classes.size())) ? gt_classes[gi] : 0;
                    if (gt_cls >= 0 && gt_cls < nc) {
                        result.target_scores[static_cast<size_t>(i) * nc + gt_cls] = gt_norm[gi];
                    }
                    // 归一化权重也保存（供 box/dfl loss 加权）
                    result.assigned_gt_weights[i] = gt_norm[gi];
                }
            }
        }

        return result;
    }

    // 兼容旧接口：单维 pred_scores（取 max score 作为唯一类别得分）
    assign_result assign(
        const std::vector<std::vector<float>>& pred_boxes,
        const std::vector<std::vector<float>>& gt_boxes,
        const std::vector<float>& pred_scores
    ) {
        // 转换为二维 per-class 格式（假设单类别）
        std::vector<std::vector<float>> pred_scores_2d(pred_scores.size(), std::vector<float>(1));
        for (size_t i = 0; i < pred_scores.size(); ++i) {
            pred_scores_2d[i][0] = pred_scores[i];
        }
        std::vector<int> gt_classes(gt_boxes.size(), 0);
        return assign(pred_boxes, gt_boxes, pred_scores_2d, gt_classes);
    }

    // 多尺度目标分配
    std::vector<assign_result> assign_multi_scale(
        const std::vector<std::vector<std::vector<float>>>& pred_boxes_per_scale,
        const std::vector<std::vector<float>>& gt_boxes,
        const std::vector<std::vector<float>>& pred_scores_per_scale
    ) {
        std::vector<assign_result> results;
        results.reserve(pred_boxes_per_scale.size());

        for (size_t scale_idx = 0; scale_idx < pred_boxes_per_scale.size(); ++scale_idx) {
            const auto& scale_boxes = pred_boxes_per_scale[scale_idx];
            const auto& scale_scores = pred_scores_per_scale[scale_idx];

            auto result = assign(scale_boxes, gt_boxes, scale_scores);
            results.push_back(std::move(result));
        }

        return results;
    }

private:
    target_assign_config config_;

    // 计算CIoU（Complete IoU，含中心距离+宽高比惩罚，与官方一致）
    static float compute_ciou(const std::vector<float>& box1, const std::vector<float>& box2) {
        if (box1.size() != 4 || box2.size() != 4) return 0.0f;

        float x1 = std::max(box1[0], box2[0]);
        float y1 = std::max(box1[1], box2[1]);
        float x2 = std::min(box1[2], box2[2]);
        float y2 = std::min(box1[3], box2[3]);

        float inter_area = std::max(0.0f, x2 - x1) * std::max(0.0f, y2 - y1);
        float area1 = (box1[2] - box1[0]) * (box1[3] - box1[1]);
        float area2 = (box2[2] - box2[0]) * (box2[3] - box2[1]);
        float union_area = area1 + area2 - inter_area;

        if (union_area < 1e-7f) return 0.0f;

        float iou_val = inter_area / union_area;

        // 中心距离
        float c1x = (box1[0] + box1[2]) * 0.5f;
        float c1y = (box1[1] + box1[3]) * 0.5f;
        float c2x = (box2[0] + box2[2]) * 0.5f;
        float c2y = (box2[1] + box2[3]) * 0.5f;
        float center_dist_sq = (c1x - c2x) * (c1x - c2x) + (c1y - c2y) * (c1y - c2y);

        // 最小外接矩形对角线
        float cx1 = std::min(box1[0], box2[0]);
        float cy1 = std::min(box1[1], box2[1]);
        float cx2 = std::max(box1[2], box2[2]);
        float cy2 = std::max(box1[3], box2[3]);
        float c_diag_sq = (cx2 - cx1) * (cx2 - cx1) + (cy2 - cy1) * (cy2 - cy1);

        // 宽高比一致性
        float w1 = box1[2] - box1[0], h1 = box1[3] - box1[1];
        float w2 = box2[2] - box2[0], h2 = box2[3] - box2[1];
        constexpr float eps = 1e-7f;
        float arctan_diff = std::atan(w1 / (h1 + eps)) - std::atan(w2 / (h2 + eps));
        float v = 4.0f / (3.14159265358979323846f * 3.14159265358979323846f) * arctan_diff * arctan_diff;
        float alpha = v / (1.0f - iou_val + v + eps);

        if (c_diag_sq <= 0.0f) return iou_val - alpha * v;
        return iou_val - center_dist_sq / c_diag_sq - alpha * v;
    }

    // 兼容旧接口：标准IoU
    static float compute_iou(const std::vector<float>& box1, const std::vector<float>& box2) {
        if (box1.size() != 4 || box2.size() != 4) return 0.0f;

        float x1 = std::max(box1[0], box2[0]);
        float y1 = std::max(box1[1], box2[1]);
        float x2 = std::min(box1[2], box2[2]);
        float y2 = std::min(box1[3], box2[3]);

        float inter_area = std::max(0.0f, x2 - x1) * std::max(0.0f, y2 - y1);
        float area1 = (box1[2] - box1[0]) * (box1[3] - box1[1]);
        float area2 = (box2[2] - box2[0]) * (box2[3] - box2[1]);
        float union_area = area1 + area2 - inter_area;

        if (union_area < 1e-7f) return 0.0f;
        return inter_area / union_area;
    }
};

// 简化版目标分配器（P0阶段使用）
class simple_assigner {
public:
    explicit simple_assigner(const target_assign_config& config = target_assign_config())
        : config_(config) {}

    // 简化分配策略：基于IoU阈值
    assign_result assign(
        const std::vector<std::vector<float>>& pred_boxes,
        const std::vector<std::vector<float>>& gt_boxes,
        float iou_threshold = 0.5f
    ) {
        assign_result result;

        const int num_pred = static_cast<int>(pred_boxes.size());
        const int num_gt = static_cast<int>(gt_boxes.size());

        result.assigned_gt_inds.assign(num_pred, -1);
        result.assigned_gt_ious.assign(num_pred, 0.0f);
        result.assigned_gt_weights.assign(num_pred, 0.0f);

        if (num_gt == 0) {
            result.num_neg = num_pred;
            return result;
        }

        // 为每个GT找到最佳匹配的预测框
        for (int gt_idx = 0; gt_idx < num_gt; ++gt_idx) {
            float max_iou = 0.0f;
            int best_pred_idx = -1;

            for (int pred_idx = 0; pred_idx < num_pred; ++pred_idx) {
                float iou = compute_iou(pred_boxes[pred_idx], gt_boxes[gt_idx]);
                if (iou > max_iou && iou >= iou_threshold) {
                    max_iou = iou;
                    best_pred_idx = pred_idx;
                }
            }

            if (best_pred_idx >= 0) {
                result.assigned_gt_inds[best_pred_idx] = gt_idx;
                result.assigned_gt_ious[best_pred_idx] = max_iou;
                result.assigned_gt_weights[best_pred_idx] = max_iou;  // 权重=IoU
            }
        }

        // 统计正负样本
        result.num_pos = 0;
        for (int i = 0; i < num_pred; ++i) {
            if (result.assigned_gt_inds[i] >= 0) {
                result.num_pos++;
            } else {
                result.num_neg++;
            }
        }

        // 归一化权重
        if (result.num_pos > 0) {
            float weight_sum = 0.0f;
            for (int i = 0; i < num_pred; ++i) {
                if (result.assigned_gt_inds[i] >= 0) {
                    weight_sum += result.assigned_gt_weights[i];
                }
            }
            if (weight_sum > config_.eps) {
                for (int i = 0; i < num_pred; ++i) {
                    if (result.assigned_gt_inds[i] >= 0) {
                        result.assigned_gt_weights[i] /= weight_sum;
                    }
                }
            }
        }

        return result;
    }

private:
    target_assign_config config_;

    static float compute_iou(const std::vector<float>& box1, const std::vector<float>& box2) {
        if (box1.size() != 4 || box2.size() != 4) return 0.0f;

        float x1 = std::max(box1[0], box2[0]);
        float y1 = std::max(box1[1], box2[1]);
        float x2 = std::min(box1[2], box2[2]);
        float y2 = std::min(box1[3], box2[3]);

        float inter_area = std::max(0.0f, x2 - x1) * std::max(0.0f, y2 - y1);
        float area1 = (box1[2] - box1[0]) * (box1[3] - box1[1]);
        float area2 = (box2[2] - box2[0]) * (box2[3] - box2[1]);
        float union_area = area1 + area2 - inter_area;

        if (union_area < 1e-7f) return 0.0f;
        return inter_area / union_area;
    }
};

} // namespace yolov8
} // namespace compatible
} // namespace network
} // namespace AI
