// training_metrics_collector.cpp - 训练指标收集器实现

#include "AI/neural_network/training/training_metrics_collector.h"
#include "AI/neural_network/training/confusion_matrix_calculator.h"
#include "message/print.hpp"

#include <algorithm>
#include <numeric>

namespace AI::neural_network::training {

void TrainingMetricsCollector::record_detections(
    std::vector<DetectionResult> detections,
    std::vector<GroundTruth> ground_truths,
    int num_classes)
{
    num_classes_ = num_classes;
    // 合并所有检测结果和GT到单个列表
    for (auto& det : detections) {
        all_detections_flat_.push_back(std::move(det));
    }
    for (auto& gt : ground_truths) {
        all_ground_truths_flat_.push_back(std::move(gt));
    }
}

void TrainingMetricsCollector::compute_confusion_matrix(float iou_threshold) {
    confusion_matrix_ = ConfusionMatrixCalculator::compute_confusion_matrix(
        all_detections_flat_, all_ground_truths_flat_, num_classes_, iou_threshold);
}

void TrainingMetricsCollector::compute_pr_curve(int num_thresholds) {
    pr_curve_ = ConfusionMatrixCalculator::compute_pr_curve(
        all_detections_flat_, all_ground_truths_flat_, num_classes_, num_thresholds);
}

void TrainingMetricsCollector::compute_f1_curve(int num_thresholds) {
    // 先计算 PR 曲线（如果还没计算）
    if (pr_curve_.precision.empty()) {
        compute_pr_curve(num_thresholds);
    }
    f1_curve_ = ConfusionMatrixCalculator::compute_f1_curve(pr_curve_);
}

void TrainingMetricsCollector::fill_result(TrainResult& result) const {
    // 只在数据非空时才覆盖（避免清空已有的数据）
    if (!accuracies_.empty()) {
        result.train_accuracies = accuracies_;
    }
    if (!learning_rates_.empty()) {
        result.learning_rates = learning_rates_;
    }
    if (confusion_matrix_.matrix.size() > 0) {
        result.confusion_matrix = confusion_matrix_;
    }
    if (!pr_curve_.precision.empty()) {
        result.pr_curve = pr_curve_;
    }
    if (!f1_curve_.f1_scores.empty()) {
        result.f1_curve = f1_curve_;
    }
}

} // namespace AI::neural_network::training
