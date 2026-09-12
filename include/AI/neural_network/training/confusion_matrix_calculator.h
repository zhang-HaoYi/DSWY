// confusion_matrix_calculator.h - 混淆矩阵、PR 曲线、F1 曲线计算器
//
// 功能：
// - 基于 IoU 匹配的混淆矩阵计算（支持多类别目标检测）
// - 基于置信度阈值扫描的 PR 曲线计算
// - 从 PR 曲线数据计算 F1 曲线，找出最优 F1 及对应阈值
//
// 设计说明：
// - Header-only 实现，所有方法 inline
// - 复用 training_metrics_collector.h 中的 DetectionResult / GroundTruth 结构体
// - 返回类型均为 TrainResult 中的嵌套结构体，便于直接填充结果
// - 混淆矩阵 matrix[i][j] 表示 GT 类别 i 被预测为类别 j 的数量
// - PR 曲线采用均匀采样阈值方式，每个阈值独立做 IoU 匹配
// - F1 曲线从 PR 曲线逐点计算，取最大值作为 best_f1

#pragma once

#include <vector>
#include <string>
#include <algorithm>
#include <numeric>
#include <cmath>

#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/training/training_metrics_collector.h"

namespace AI::neural_network::training {

// ============================================================================
// ConfusionMatrixCalculator - 混淆矩阵 / PR 曲线 / F1 曲线计算器
// ============================================================================
class ConfusionMatrixCalculator {
public:
    // ------------------------------------------------------------------
    // compute_iou - 计算两个边界框的 IoU
    // ------------------------------------------------------------------
    // 参数：
    //   a_l, a_t, a_r, a_b - 框 A 的左、上、右、下坐标
    //   b_l, b_t, b_r, b_b - 框 B 的左、上、右、下坐标
    // 返回：
    //   IoU 值 [0.0, 1.0]，无交集时返回 0.0
    // ------------------------------------------------------------------
    static float compute_iou(float a_l, float a_t, float a_r, float a_b,
                             float b_l, float b_t, float b_r, float b_b)
    {
        const float inter_l = std::max(a_l, b_l);
        const float inter_t = std::max(a_t, b_t);
        const float inter_r = std::min(a_r, b_r);
        const float inter_b = std::min(a_b, b_b);

        const float inter_w = std::max(0.0f, inter_r - inter_l);
        const float inter_h = std::max(0.0f, inter_b - inter_t);
        const float inter_area = inter_w * inter_h;

        const float area_a = std::max(0.0f, a_r - a_l) * std::max(0.0f, a_b - a_t);
        const float area_b = std::max(0.0f, b_r - b_l) * std::max(0.0f, b_b - b_t);
        const float union_area = area_a + area_b - inter_area;

        if (union_area <= 0.0f) {
            return 0.0f;
        }
        return inter_area / union_area;
    }

    // ------------------------------------------------------------------
    // compute_confusion_matrix - 计算混淆矩阵
    // ------------------------------------------------------------------
    // 算法：
    //   1. 按置信度降序排列所有检测结果
    //   2. 对每个检测结果，在同类别未匹配 GT 中找最高 IoU 的匹配
    //   3. IoU >= iou_threshold → TP，标记 GT 为已匹配
    //   4. 否则 → FP
    //   5. 未匹配的 GT → FN
    //   6. 构建 num_classes × num_classes 混淆矩阵
    //
    // 参数：
    //   detections    - 检测结果列表
    //   ground_truths - Ground Truth 列表
    //   num_classes   - 类别总数
    //   iou_threshold - IoU 匹配阈值（默认 0.5）
    // 返回：
    //   TrainResult::ConfusionMatrix
    // ------------------------------------------------------------------
    static TrainResult::ConfusionMatrix compute_confusion_matrix(
        const std::vector<DetectionResult>& detections,
        const std::vector<GroundTruth>& ground_truths,
        int num_classes,
        float iou_threshold = 0.5f)
    {
        TrainResult::ConfusionMatrix result;

        // 初始化混淆矩阵
        result.matrix.resize(num_classes, std::vector<int>(num_classes, 0));

        // 设置类别名称
        result.class_names.resize(num_classes);
        for (int i = 0; i < num_classes; ++i) {
            result.class_names[i] = "class_" + std::to_string(i);
        }

        result.true_positives = 0;
        result.false_positives = 0;
        result.false_negatives = 0;
        result.true_negatives = 0;

        // 拷贝 GT 列表（需要标记 matched 状态）
        std::vector<GroundTruth> gt = ground_truths;
        std::vector<bool> gt_matched(gt.size(), false);

        // 拷贝检测结果并按置信度降序排列
        std::vector<DetectionResult> sorted_dets = detections;
        std::sort(sorted_dets.begin(), sorted_dets.end(),
                  [](const DetectionResult& a, const DetectionResult& b) {
                      return a.confidence > b.confidence;
                  });

        // 对每个检测结果进行匹配
        for (const auto& det : sorted_dets) {
            float best_iou = 0.0f;
            int best_gt_idx = -1;

            // 在同类别未匹配 GT 中找最高 IoU
            for (int g = 0; g < static_cast<int>(gt.size()); ++g) {
                if (gt_matched[g]) {
                    continue;
                }
                if (gt[g].class_id != det.class_id) {
                    continue;
                }
                float iou = compute_iou(det.l, det.t, det.r, det.b,
                                        gt[g].l, gt[g].t, gt[g].r, gt[g].b);
                if (iou > best_iou) {
                    best_iou = iou;
                    best_gt_idx = g;
                }
            }

            if (best_gt_idx >= 0 && best_iou >= iou_threshold) {
                // TP：正确匹配
                gt_matched[best_gt_idx] = true;
                int gt_cls = gt[best_gt_idx].class_id;
                int det_cls = det.class_id;
                if (gt_cls >= 0 && gt_cls < num_classes &&
                    det_cls >= 0 && det_cls < num_classes) {
                    result.matrix[gt_cls][det_cls]++;
                }
                result.true_positives++;
            } else {
                // FP：未匹配或 IoU 不足
                result.false_positives++;
            }
        }

        // 统计 FN：未匹配的 GT
        for (int g = 0; g < static_cast<int>(gt.size()); ++g) {
            if (!gt_matched[g]) {
                result.false_negatives++;
            }
        }

        // TN 在目标检测中无直接意义，设为 0
        result.true_negatives = 0;

        return result;
    }

    // ------------------------------------------------------------------
    // compute_pr_curve - 计算 PR 曲线
    // ------------------------------------------------------------------
    // 算法：
    //   1. 生成 num_thresholds 个均匀分布在 (0, 1] 的置信度阈值
    //   2. 对每个阈值：
    //      a. 筛选 confidence >= threshold 的检测结果
    //      b. 按置信度降序逐一匹配 GT（贪心 IoU 匹配）
    //      c. 计算 TP / FP / precision / recall
    //   3. 用梯形法计算 AP（曲线下面积）
    //
    // 参数：
    //   detections    - 检测结果列表
    //   ground_truths - Ground Truth 列表
    //   num_classes   - 类别总数（用于预留空间，实际匹配按 class_id 进行）
    //   num_thresholds - 置信度采样点数（默认 101）
    //   iou_threshold - IoU 匹配阈值（默认 0.5）
    // 返回：
    //   TrainResult::PrCurveData
    // ------------------------------------------------------------------
    static TrainResult::PrCurveData compute_pr_curve(
        const std::vector<DetectionResult>& detections,
        const std::vector<GroundTruth>& ground_truths,
        int num_classes,
        int num_thresholds = 101,
        float iou_threshold = 0.5f)
    {
        TrainResult::PrCurveData result;
        (void)num_classes;  // 保留参数，预留未来按类别分别计算

        const int total_gt = static_cast<int>(ground_truths.size());
        const int total_det = static_cast<int>(detections.size());

        // 边界情况：无 GT 或无检测
        if (total_gt == 0 || total_det == 0) {
            result.thresholds.resize(num_thresholds, 0.0f);
            result.precision.resize(num_thresholds, 0.0f);
            result.recall.resize(num_thresholds, 0.0f);
            result.average_precision = 0.0f;
            return result;
        }

        // 按置信度降序排列检测结果（不影响原始数据）
        std::vector<DetectionResult> sorted_dets = detections;
        std::sort(sorted_dets.begin(), sorted_dets.end(),
                  [](const DetectionResult& a, const DetectionResult& b) {
                      return a.confidence > b.confidence;
                  });

        // 生成均匀分布的阈值：从 1.0 到 0.0（含端点）
        result.thresholds.resize(num_thresholds);
        result.precision.resize(num_thresholds, 0.0f);
        result.recall.resize(num_thresholds, 0.0f);

        for (int i = 0; i < num_thresholds; ++i) {
            result.thresholds[i] = 1.0f - static_cast<float>(i)
                                          / static_cast<float>(num_thresholds - 1);
        }

        // 对每个阈值独立计算 precision / recall
        for (int t = 0; t < num_thresholds; ++t) {
            const float threshold = result.thresholds[t];

            // 拷贝 GT 匹配状态
            std::vector<bool> gt_matched(total_gt, false);

            int tp = 0;
            int fp = 0;

            // 遍历置信度 >= threshold 的检测结果
            for (const auto& det : sorted_dets) {
                if (det.confidence < threshold) {
                    break;  // 后续检测置信度更低，直接退出
                }

                // 在同类别未匹配 GT 中找最佳 IoU
                float best_iou = 0.0f;
                int best_gt_idx = -1;

                for (int g = 0; g < total_gt; ++g) {
                    if (gt_matched[g]) {
                        continue;
                    }
                    if (ground_truths[g].class_id != det.class_id) {
                        continue;
                    }
                    float iou = compute_iou(det.l, det.t, det.r, det.b,
                                            ground_truths[g].l, ground_truths[g].t, ground_truths[g].r, ground_truths[g].b);
                    if (iou > best_iou) {
                        best_iou = iou;
                        best_gt_idx = g;
                    }
                }

                if (best_gt_idx >= 0 && best_iou >= iou_threshold) {
                    gt_matched[best_gt_idx] = true;
                    tp++;
                } else {
                    fp++;
                }
            }

            const int fn = total_gt - tp;
            (void)fn;

            result.precision[t] = (tp + fp > 0)
                ? static_cast<float>(tp) / static_cast<float>(tp + fp)
                : 0.0f;
            result.recall[t] = (total_gt > 0)
                ? static_cast<float>(tp) / static_cast<float>(total_gt)
                : 0.0f;
        }

        // 计算 AP（梯形法近似曲线下面积）
        // 注意：recall 从 0 递增到最大值，需要确保按 recall 排序后计算
        // 由于阈值从 1.0 到 0.0，recall 从低到高，直接计算即可
        float ap = 0.0f;
        for (int i = 1; i < num_thresholds; ++i) {
            const float delta_recall = result.recall[i] - result.recall[i - 1];
            const float avg_precision = (result.precision[i] + result.precision[i - 1]) * 0.5f;
            ap += delta_recall * avg_precision;
        }
        result.average_precision = std::max(0.0f, ap);

        return result;
    }

    // ------------------------------------------------------------------
    // compute_f1_curve - 从 PR 曲线计算 F1 曲线
    // ------------------------------------------------------------------
    // 算法：
    //   对 PR 曲线的每个采样点：
    //     F1 = 2 * precision * recall / (precision + recall)
    //   记录 best_f1 和对应的 best_threshold
    //
    // 参数：
    //   pr_curve_data - compute_pr_curve 的输出
    // 返回：
    //   TrainResult::F1CurveData
    // ------------------------------------------------------------------
    static TrainResult::F1CurveData compute_f1_curve(
        const TrainResult::PrCurveData& pr_curve_data)
    {
        TrainResult::F1CurveData result;

        const int n = static_cast<int>(pr_curve_data.thresholds.size());
        result.thresholds = pr_curve_data.thresholds;
        result.f1_scores.resize(n, 0.0f);
        result.best_f1 = 0.0f;
        result.best_threshold = 0.0f;

        for (int i = 0; i < n; ++i) {
            const float p = pr_curve_data.precision[i];
            const float r = pr_curve_data.recall[i];
            const float sum = p + r;

            result.f1_scores[i] = (sum > 0.0f)
                ? 2.0f * p * r / sum
                : 0.0f;

            if (result.f1_scores[i] > result.best_f1) {
                result.best_f1 = result.f1_scores[i];
                result.best_threshold = result.thresholds[i];
            }
        }

        return result;
    }
};

} // namespace AI::neural_network::training
