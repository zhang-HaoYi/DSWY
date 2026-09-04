// target_assigner.h - YOLOv8 目标分配器（TaskAlignedAssigner）
//
// 功能：
// - 实现TaskAlignedAssigner目标分配策略
// - 为每个预测框分配正样本/负样本标签
// - 计算样本权重（基于IoU和分类得分）
// - 支持多尺度检测头
//
// 算法原理：
//   对齐度 = sqrt(IoU × 分类得分) × 中心距离先验
//   选择Top-K个最对齐的预测框作为正样本

#pragma once

#include "loss_config.h"
#include "debug_config.h"
#include "core/bbox_utils.h"
#include "message/print.hpp"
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
    std::vector<float> assigned_gt_weights; // 每个预测框的样本权重（归一化后）
    std::vector<float> target_scores;       // 每个anchor的目标分类得分 [num_pred * num_classes]
    float raw_target_scores_sum = 0.0f;     // 原始对齐度总和（归一化前），对齐 Ultralytics target_scores.sum()
    int num_classes = 0;                    // 类别数
    int num_pos = 0;                        // 正样本数量
    int num_neg = 0;                        // 负样本数量
};

// TaskAlignedAssigner - 任务对齐目标分配器
class task_aligned_assigner {
public:
    explicit task_aligned_assigner(const target_assign_config& config = target_assign_config())
        : config_(config) {}

    // 执行目标分配
    // pred_boxes: [N, 4] 预测框集合 (x1, y1, x2, y2)（解码后，用于IoU计算）
    // gt_boxes: [M, 4] 真实框集合 (x1, y1, x2, y2)
    // pred_scores: [N, num_classes] 每个anchor的各类别预测得分（sigmoid后）
    // gt_classes: [M] 每个GT的类别ID
    // strides: 多尺度步长（用于小GT框扩展，对齐官方 select_candidates_in_gts）
    // anchor_positions: [N, 2] anchor网格中心位置 (cx, cy)（用于center过滤，对齐官方）
    //                    为空时回退到 pred_box 中心（旧行为）
    // 返回：分配结果
    assign_result assign(
        const std::vector<std::vector<float>>& pred_boxes,
        const std::vector<std::vector<float>>& gt_boxes,
        const std::vector<std::vector<float>>& pred_scores,
        const std::vector<int>& gt_classes,
        const std::vector<int>& strides = {},
        const std::vector<std::pair<float, float>>& anchor_positions = {}
    ) {
        assign_result result;
        const int num_pred = static_cast<int>(pred_boxes.size());
        const int num_gt = static_cast<int>(gt_boxes.size());
        const int nc = !pred_scores.empty() && !pred_scores[0].empty()
                       ? static_cast<int>(pred_scores[0].size()) : 1;
        result.num_classes = nc;

        result.assigned_gt_inds.assign(num_pred, -1);
        result.assigned_gt_ious.assign(num_pred, 0.0f);
        result.assigned_gt_weights.assign(num_pred, 0.0f);
        result.target_scores.assign(static_cast<size_t>(num_pred) * nc, 0.0f);

        if (gt_boxes.empty()) {
            result.num_pos = 0;
            result.num_neg = num_pred;
            return result;
        }

        // 0. 预处理 GT 框：小 GT 框扩展到最小步长（对齐官方 select_candidates_in_gts）
        // 官方：gt_wh < stride[0] 时扩展到 stride_val（stride[1]），防止极小目标无正样本
        std::vector<std::vector<float>> gt_processed = gt_boxes;
        const float stride_min = strides.empty() ? 8.0f : static_cast<float>(strides[0]);
        const float stride_val = (strides.size() > 1) ? static_cast<float>(strides[1]) : stride_min;
        for (int j = 0; j < num_gt; ++j) {
            float gt_w = gt_processed[j][2] - gt_processed[j][0];
            float gt_h = gt_processed[j][3] - gt_processed[j][1];
            float gt_cx = (gt_processed[j][0] + gt_processed[j][2]) * 0.5f;
            float gt_cy = (gt_processed[j][1] + gt_processed[j][3]) * 0.5f;
            if (gt_w < stride_min) {
                gt_processed[j][0] = gt_cx - stride_val * 0.5f;
                gt_processed[j][2] = gt_cx + stride_val * 0.5f;
            }
            if (gt_h < stride_min) {
                gt_processed[j][1] = gt_cy - stride_val * 0.5f;
                gt_processed[j][3] = gt_cy + stride_val * 0.5f;
            }
        }

        // 1. anchor-in-GT 过滤（对齐官方 select_candidates_in_gts）
        // 官方：使用 anchor 网格位置（固定几何位置）做 center 过滤
        // 而非解码后的 pred_box 中心（训练时会漂移）
        std::vector<std::vector<bool>> in_gt_mask(num_pred, std::vector<bool>(num_gt, false));
        for (int i = 0; i < num_pred; ++i) {
            // 优先使用 anchor 网格位置（对齐官方），回退到 pred_box 中心
            float filter_cx, filter_cy;
            if (!anchor_positions.empty() && i < static_cast<int>(anchor_positions.size())) {
                filter_cx = anchor_positions[i].first;
                filter_cy = anchor_positions[i].second;
            } else {
                filter_cx = (pred_boxes[i][0] + pred_boxes[i][2]) * 0.5f;
                filter_cy = (pred_boxes[i][1] + pred_boxes[i][3]) * 0.5f;
            }
            for (int j = 0; j < num_gt; ++j) {
                in_gt_mask[i][j] = (filter_cx >= gt_processed[j][0]) &&
                                   (filter_cx <= gt_processed[j][2]) &&
                                   (filter_cy >= gt_processed[j][1]) &&
                                   (filter_cy <= gt_processed[j][3]);
            }
        }

        // 诊断：检查 anchor 5156 的 in_gt_mask 和过滤位置
        if (debug::show_all_debug() && num_pred > 5156 && num_gt > 0 && !anchor_positions.empty()) {
            float fcx = anchor_positions[5156].first;
            float fcy = anchor_positions[5156].second;
            print(MES::_inf, "[MASK-DIAG] anchor[5156] filter_pos=({:.1f},{:.1f}) in_gt={} gt_box=({:.1f},{:.1f},{:.1f},{:.1f})",
                   fcx, fcy, in_gt_mask[5156][0] ? 1 : 0,
                   gt_processed[0][0], gt_processed[0][1], gt_processed[0][2], gt_processed[0][3]);
        }

        // 2. 计算IoU矩阵 [num_pred, num_gt]
        std::vector<std::vector<float>> iou_matrix(num_pred, std::vector<float>(num_gt, 0.0f));
        // 诊断：打印首个GT的IoU计算详情（前5个通过center过滤的anchor）
        static bool iou_diag_printed = false;
        int iou_diag_count = 0;
        for (int i = 0; i < num_pred; ++i) {
            for (int j = 0; j < num_gt; ++j) {
                iou_matrix[i][j] = compute_iou(pred_boxes[i], gt_boxes[j]);
                if (debug::show_all_debug() && !iou_diag_printed && j == 0 && in_gt_mask[i][j] && iou_diag_count < 5) {
                    print(MES::_inf, "[TAA-IOU-DIAG] pred[{}]=({:.1f},{:.1f},{:.1f},{:.1f}) gt[{}]=({:.1f},{:.1f},{:.1f},{:.1f}) iou={:.6f}",
                           i, pred_boxes[i][0], pred_boxes[i][1], pred_boxes[i][2], pred_boxes[i][3],
                           j, gt_boxes[j][0], gt_boxes[j][1], gt_boxes[j][2], gt_boxes[j][3],
                           iou_matrix[i][j]);
                    iou_diag_count++;
                }
            }
        }
        if (!iou_diag_printed && iou_diag_count > 0) iou_diag_printed = true;

        // 3. 计算对齐度矩阵 [num_pred, num_gt]
        // 对齐官方 Ultralytics TAA: align_metric = score^α * iou^β (α=1.0, β=0.5)
        std::vector<std::vector<float>> alignment_matrix(num_pred, std::vector<float>(num_gt, 0.0f));
        for (int i = 0; i < num_pred; ++i) {
            // 使用 anchor 网格位置（固定几何位置），回退到 pred_box 中心
            float filter_cx, filter_cy;
            if (!anchor_positions.empty() && i < static_cast<int>(anchor_positions.size())) {
                filter_cx = anchor_positions[i].first;
                filter_cy = anchor_positions[i].second;
            } else {
                filter_cx = (pred_boxes[i][0] + pred_boxes[i][2]) * 0.5f;
                filter_cy = (pred_boxes[i][1] + pred_boxes[i][3]) * 0.5f;
            }
            for (int j = 0; j < num_gt; ++j) {
                if (!in_gt_mask[i][j]) continue;
                float iou = iou_matrix[i][j];
                int gt_cls = (j < static_cast<int>(gt_classes.size())) ? gt_classes[j] : 0;
                float score = 0.0f;
                if (gt_cls >= 0 && gt_cls < nc && i < static_cast<int>(pred_scores.size())) {
                    score = pred_scores[i][gt_cls];
                }
                // 官方对齐度: score^α * iou^β (α=1.0, β=0.5)
                float align_val = std::pow(score, config_.alpha) * std::pow(iou + config_.eps, config_.beta);
                alignment_matrix[i][j] = align_val;
                // 诊断：打印 anchor 5156 的对齐度（无 static 限制）
                if (debug::show_all_debug() && i == 5156) {
                    print(MES::_inf, "[ALIGN-5156] score={:.8f} iou={:.6f} align={:.10f} gt_cls={} nc={} pred_scores_size={}",
                           score, iou, align_val, gt_cls, nc, pred_scores.size());
                }
            }
        }

        // 4. 为每个GT选择Top-K个最对齐的预测框（仅限 anchor-in-GT）
        std::vector<bool> is_assigned(num_pred, false);
        // 诊断：统计每GT的候选数（仅打印一次）
        static bool taa_diag_printed = false;

        for (int gt_idx = 0; gt_idx < num_gt; ++gt_idx) {
            std::vector<std::pair<float, int>> candidates;
            int in_gt_count = 0;
            for (int pred_idx = 0; pred_idx < num_pred; ++pred_idx) {
                if (in_gt_mask[pred_idx][gt_idx]) {
                    candidates.push_back({alignment_matrix[pred_idx][gt_idx], pred_idx});
                    in_gt_count++;
                }
            }
            if (debug::show_all_debug() && !taa_diag_printed) {
                float gt_w = gt_boxes[gt_idx][2] - gt_boxes[gt_idx][0];
                float gt_h = gt_boxes[gt_idx][3] - gt_boxes[gt_idx][1];
                float ext_w = gt_processed[gt_idx][2] - gt_processed[gt_idx][0];
                float ext_h = gt_processed[gt_idx][3] - gt_processed[gt_idx][1];
                print(MES::_inf, "[TAA-DIAG] gt[{}]: orig={:.0f}x{:.0f} ext={:.0f}x{:.0f} in_gt_candidates={}/{} topk={} strides={}",
                       gt_idx, gt_w, gt_h, ext_w, ext_h, in_gt_count, num_pred, config_.topk,
                       strides.empty() ? "empty" : "ok");
            }

            std::sort(candidates.begin(), candidates.end(),
                [](const auto& a, const auto& b) { return a.first > b.first; });

            int assigned_count = 0;
            for (const auto& [align_score, pred_idx] : candidates) {
                if (assigned_count >= config_.topk) break;

                float iou = iou_matrix[pred_idx][gt_idx];
                if (iou < 0.0f) continue;

                if (!is_assigned[pred_idx]) {
                    result.assigned_gt_inds[pred_idx] = gt_idx;
                    result.assigned_gt_ious[pred_idx] = iou;
                    result.assigned_gt_weights[pred_idx] = align_score;
                    is_assigned[pred_idx] = true;
                    assigned_count++;
                }
            }
        }
        taa_diag_printed = true;

        // 5. 统计正负样本数量
        result.num_pos = 0;
        for (int i = 0; i < num_pred; ++i) {
            if (result.assigned_gt_inds[i] >= 0) {
                result.num_pos++;
            } else {
                result.num_neg++;
            }
        }

        // 6. 原始对齐度总和（归一化前）+ 归一化权重 + 填充 target_scores
        // 对齐 Ultralytics: target_scores_sum = max(target_scores.sum(), 1)
        // Ultralytics 的 target_scores 是原始 score^α * iou^β，不做归一化
        if (result.num_pos > 0) {
            float weight_sum = 0.0f;
            for (int i = 0; i < num_pred; ++i) {
                if (result.assigned_gt_inds[i] >= 0) {
                    weight_sum += result.assigned_gt_weights[i];
                }
            }
            result.raw_target_scores_sum = weight_sum;  // 原始对齐度总和
            if (weight_sum > config_.eps) {
                for (int i = 0; i < num_pred; ++i) {
                    if (result.assigned_gt_inds[i] >= 0) {
                        result.assigned_gt_weights[i] /= weight_sum;
                        // 填充 target_scores：正样本对应类 = 归一化权重
                        int gi = result.assigned_gt_inds[i];
                        int gt_cls = (gi < static_cast<int>(gt_classes.size())) ? gt_classes[gi] : 0;
                        if (gt_cls >= 0 && gt_cls < nc) {
                            result.target_scores[static_cast<size_t>(i) * nc + gt_cls] =
                                result.assigned_gt_weights[i];
                        }
                    }
                }
            }
        }

        return result;
    }

    // 兼容旧接口：单维 pred_scores
    assign_result assign(
        const std::vector<std::vector<float>>& pred_boxes,
        const std::vector<std::vector<float>>& gt_boxes,
        const std::vector<float>& pred_scores
    ) {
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
                result.assigned_gt_weights[best_pred_idx] = max_iou;
            }
        }

        result.num_pos = 0;
        for (int i = 0; i < num_pred; ++i) {
            if (result.assigned_gt_inds[i] >= 0) {
                result.num_pos++;
            } else {
                result.num_neg++;
            }
        }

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
