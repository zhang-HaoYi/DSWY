// target_assigner.h - YOLOv8 目标分配器（TaskAlignedAssigner）
//
// 功能：
// - 实现TaskAlignedAssigner目标分配策略
// - 为每个预测框分配正样本/负样本标签
// - 计算样本权重（基于IoU和分类得分）
// - 支持多尺度检测头
//
// 算法原理：
//   对齐度 = sqrt(IoU × 分类得分)
//   选择Top-K个最对齐的预测框作为正样本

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
    std::vector<int> assigned_gt_inds;    // 每个预测框分配的GT索引（-1表示未分配）
    std::vector<float> assigned_gt_ious;  // 每个预测框与分配GT的IoU
    std::vector<float> assigned_gt_weights; // 每个预测框的样本权重
    int num_pos = 0;                      // 正样本数量
    int num_neg = 0;                      // 负样本数量
};

// TaskAlignedAssigner - 任务对齐目标分配器
class task_aligned_assigner {
public:
    explicit task_aligned_assigner(const target_assign_config& config = target_assign_config())
        : config_(config) {}

    // 执行目标分配
    // pred_boxes: [N, 4] 预测框集合 (x1, y1, x2, y2)
    // gt_boxes: [M, 4] 真实框集合 (x1, y1, x2, y2)
    // pred_scores: [N] 预测框的分类得分（用于对齐度计算）
    // 返回：分配结果
    assign_result assign(
        const std::vector<std::vector<float>>& pred_boxes,
        const std::vector<std::vector<float>>& gt_boxes,
        const std::vector<float>& pred_scores
    ) {
        assign_result result;

        if (gt_boxes.empty()) {
            // 无GT框：所有预测框均为负样本
            result.assigned_gt_inds.assign(pred_boxes.size(), -1);
            result.assigned_gt_ious.assign(pred_boxes.size(), 0.0f);
            result.assigned_gt_weights.assign(pred_boxes.size(), 0.0f);
            result.num_pos = 0;
            result.num_neg = static_cast<int>(pred_boxes.size());
            return result;
        }

        const int num_pred = static_cast<int>(pred_boxes.size());
        const int num_gt = static_cast<int>(gt_boxes.size());

        // 初始化结果
        result.assigned_gt_inds.assign(num_pred, -1);
        result.assigned_gt_ious.assign(num_pred, 0.0f);
        result.assigned_gt_weights.assign(num_pred, 0.0f);

        // 1. 计算IoU矩阵 [num_pred, num_gt]
        std::vector<std::vector<float>> iou_matrix(num_pred, std::vector<float>(num_gt, 0.0f));
        for (int i = 0; i < num_pred; ++i) {
            for (int j = 0; j < num_gt; ++j) {
                iou_matrix[i][j] = compute_iou(pred_boxes[i], gt_boxes[j]);
            }
        }

        // 2. 计算对齐度矩阵 [num_pred, num_gt]
        // 对齐度 = sqrt(IoU × 分类得分) × 中心距离先验
        // 中心距离先验：距离 GT 中心越近的 anchor 获得更高对齐度，防止被背景噪声劫持
        std::vector<std::vector<float>> alignment_matrix(num_pred, std::vector<float>(num_gt, 0.0f));
        for (int i = 0; i < num_pred; ++i) {
            float pred_cx = (pred_boxes[i][0] + pred_boxes[i][2]) * 0.5f;
            float pred_cy = (pred_boxes[i][1] + pred_boxes[i][3]) * 0.5f;
            for (int j = 0; j < num_gt; ++j) {
                float iou = iou_matrix[i][j];
                float score = pred_scores[i];
                float gt_cx = (gt_boxes[j][0] + gt_boxes[j][2]) * 0.5f;
                float gt_cy = (gt_boxes[j][1] + gt_boxes[j][3]) * 0.5f;
                float gt_w = gt_boxes[j][2] - gt_boxes[j][0];
                float gt_h = gt_boxes[j][3] - gt_boxes[j][1];
                float norm_dist = std::sqrt((pred_cx - gt_cx) * (pred_cx - gt_cx) +
                                            (pred_cy - gt_cy) * (pred_cy - gt_cy)) /
                                  std::max(gt_w + gt_h, 1.0f);  // 归一化距离
                float center_prior = std::exp(-2.0f * norm_dist);  // 距离越近，先验越强
                alignment_matrix[i][j] = std::sqrt(iou * score + config_.eps) * center_prior;
            }
        }

        // 3. 为每个GT选择Top-K个最对齐的预测框
        std::vector<bool> is_assigned(num_pred, false);

        for (int gt_idx = 0; gt_idx < num_gt; ++gt_idx) {
            // 获取当前GT的对齐度列表
            std::vector<std::pair<float, int>> alignment_list;
            for (int pred_idx = 0; pred_idx < num_pred; ++pred_idx) {
                alignment_list.push_back({alignment_matrix[pred_idx][gt_idx], pred_idx});
            }

            // 按对齐度降序排序
            std::sort(alignment_list.begin(), alignment_list.end(),
                [](const auto& a, const auto& b) { return a.first > b.first; });

            // 选择Top-K个预测框作为正样本
            int assigned_count = 0;
            for (const auto& [align_score, pred_idx] : alignment_list) {
                if (assigned_count >= config_.topk) break;

                // 检查IoU阈值（仅过滤完全无重叠的情况）
                float iou = iou_matrix[pred_idx][gt_idx];
                if (iou < 0.0f) continue;  // 仅过滤负IoU（不应出现）

                // 分配正样本
                if (!is_assigned[pred_idx]) {
                    result.assigned_gt_inds[pred_idx] = gt_idx;
                    result.assigned_gt_ious[pred_idx] = iou;
                    result.assigned_gt_weights[pred_idx] = align_score;  // 权重=对齐度
                    is_assigned[pred_idx] = true;
                    assigned_count++;
                }
            }
        }

        // 4. 统计正负样本数量
        result.num_pos = 0;
        for (int i = 0; i < num_pred; ++i) {
            if (result.assigned_gt_inds[i] >= 0) {
                result.num_pos++;
            } else {
                result.num_neg++;
            }
        }

        // 5. 归一化权重（使正样本权重之和为1）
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

    // 多尺度目标分配
    // pred_boxes_per_scale: 各尺度的预测框集合
    // gt_boxes: 真实框集合（共享）
    // pred_scores_per_scale: 各尺度的预测得分
    std::vector<assign_result> assign_multi_scale(
        const std::vector<std::vector<std::vector<float>>>& pred_boxes_per_scale,
        const std::vector<std::vector<float>>& gt_boxes,
        const std::vector<std::vector<float>>& pred_scores_per_scale
    ) {
        std::vector<assign_result> results;
        results.reserve(pred_boxes_per_scale.size());

        // 对每个尺度独立进行目标分配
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

    // 计算两个框的IoU（支持[x1,y1,x2,y2]和[cx,cy,w,h]格式）
    static float compute_iou(const std::vector<float>& box1, const std::vector<float>& box2) {
        if (box1.size() != 4 || box2.size() != 4) return 0.0f;

        // 假设输入为[x1, y1, x2, y2]格式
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