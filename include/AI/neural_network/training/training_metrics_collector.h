// training_metrics_collector.h - 训练指标收集器
//
// 功能：
// - 收集每个 epoch 的 loss / accuracy / learning rate
// - 收集检测结果与 Ground Truth，用于计算混淆矩阵、PR 曲线、F1 曲线
// - 将收集的指标填充到 TrainResult 结构中
//
// 设计说明：
// - 构造时接收 TrainConfig::VisualizationConfig，据此决定启用哪些指标计算
// - 计算方法（compute_*）返回计算结果并缓存到内部成员
// - fill_result() 将收集的数据填充到 TrainResult 引用中

#pragma once

#include <string>
#include <vector>
#include <map>
#include <memory>

#include "AI/neural_network/training/dag_trainer.h"

namespace AI::neural_network::training {

// 单个检测结果
struct DetectionResult {
    int class_id = -1;          ///< 预测类别 ID
    float confidence = 0.0f;    ///< 置信度
    float l = 0.0f;             ///< 左边界 (left)
    float t = 0.0f;             ///< 上边界 (top)
    float r = 0.0f;             ///< 右边界 (right)
    float b = 0.0f;             ///< 下边界 (bottom)
    bool matched = false;       ///< 是否已与某个 GT 匹配
    int gt_class_id = -1;       ///< 匹配到的 GT 类别 ID（未匹配时为 -1）
    float iou = 0.0f;           ///< 与匹配 GT 的 IoU
};

// Ground Truth 标注
struct GroundTruth {
    int class_id = -1;          ///< 真实类别 ID
    float l = 0.0f;             ///< 左边界 (left)
    float t = 0.0f;             ///< 上边界 (top)
    float r = 0.0f;             ///< 右边界 (right)
    float b = 0.0f;             ///< 下边界 (bottom)
};

// 训练指标收集器
class TrainingMetricsCollector {
public:
    explicit TrainingMetricsCollector(const TrainConfig::VisualizationConfig& vis_cfg)
        : vis_cfg_(vis_cfg) {}

    // 记录每个 epoch 的训练指标
    void record_epoch(int epoch, float loss, float accuracy, float lr) {
        losses_.push_back(loss);
        accuracies_.push_back(accuracy);
        learning_rates_.push_back(lr);
    }

    // 记录一批检测结果和对应的 Ground Truth
    // num_classes: 类别总数（含背景或不含背景，取决于数据集定义）
    void record_detections(std::vector<DetectionResult> detections,
                           std::vector<GroundTruth> ground_truths,
                           int num_classes);

    // 计算混淆矩阵（需要先调用 record_detections 收集检测结果）
    // iou_threshold: 判定检测正确的 IoU 阈值
    void compute_confusion_matrix(float iou_threshold);

    // 计算 PR 曲线
    // num_thresholds: 置信度采样点数（均匀分布在 [0, 1]）
    void compute_pr_curve(int num_thresholds);

    // 计算 F1 曲线
    // num_thresholds: 置信度采样点数
    void compute_f1_curve(int num_thresholds);

    // ---- const 访问器 ----

    const TrainResult::ConfusionMatrix& confusion_matrix() const { return confusion_matrix_; }
    const TrainResult::PrCurveData& pr_curve() const { return pr_curve_; }
    const TrainResult::F1CurveData& f1_curve() const { return f1_curve_; }
    const std::vector<float>& losses() const { return losses_; }
    const std::vector<float>& accuracies() const { return accuracies_; }
    const std::vector<float>& learning_rates() const { return learning_rates_; }

    // 将收集的指标填充到 TrainResult 引用中
    void fill_result(TrainResult& result) const;

    // 设置类别名称列表（用于混淆矩阵的行列标签）
    void set_class_names(const std::vector<std::string>& names) { class_names_ = names; }

    // 获取类别名称列表
    const std::vector<std::string>& class_names() const { return class_names_; }

private:
    TrainConfig::VisualizationConfig vis_cfg_;

    // 每 epoch 的训练曲线数据
    std::vector<float> losses_;
    std::vector<float> accuracies_;
    std::vector<float> learning_rates_;

    int num_classes_ = 0;

    // 指标计算结果
    TrainResult::ConfusionMatrix confusion_matrix_;
    TrainResult::PrCurveData pr_curve_;
    TrainResult::F1CurveData f1_curve_;

    // 类别名称
    std::vector<std::string> class_names_;

    // 累积的检测结果（跨 batch / epoch）
    std::vector<std::vector<DetectionResult>> all_detections_;
    std::vector<std::vector<GroundTruth>> all_ground_truths_;

    // 扁平化的检测结果和GT（用于 Calculator）
    std::vector<DetectionResult> all_detections_flat_;
    std::vector<GroundTruth> all_ground_truths_flat_;
};

} // namespace AI::neural_network::training
