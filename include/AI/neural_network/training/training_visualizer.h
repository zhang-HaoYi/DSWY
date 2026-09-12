// training_visualizer.h - 训练可视化工具
//
// 功能：
// - 损失曲线、准确率曲线、学习率曲线绘制
// - 混淆矩阵、PR 曲线、F1 曲线可视化
// - 训练报告生成（JSON / Markdown / CSV）
//
// 设计说明：
// - OpenCV 相关绘图代码用 USE_OPENCV 宏保护，无 OpenCV 时仅生成数据文件
// - 全程无异常，方法返回 void（内部处理错误）

#pragma once

#include <string>
#include <vector>
#include <filesystem>

#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/training/training_metrics_collector.h"

#ifdef USE_OPENCV
#include <opencv2/opencv.hpp>
#endif

namespace AI::neural_network::training {

class TrainingVisualizer {
public:
    explicit TrainingVisualizer(const TrainConfig::VisualizationConfig& vis_cfg);

    /// 一键生成所有已启用的可视化图表和报告
    void generate_all(const TrainResult& result,
                      const std::string& output_dir,
                      const std::string& model_name);

    /// 绘制损失曲线（训练 + 验证）
    void plot_loss_curve(const std::vector<float>& train_losses,
                         const std::vector<float>& val_losses,
                         const std::vector<int>& val_epochs,
                         const std::string& output_path);

    /// 绘制准确率曲线（训练 + 验证）
    void plot_accuracy_curve(const std::vector<float>& train_accuracies,
                             const std::vector<float>& val_accuracies,
                             const std::vector<int>& val_epochs,
                             const std::string& output_path);

    /// 绘制学习率变化曲线
    void plot_lr_curve(const std::vector<float>& learning_rates,
                       const std::string& output_path);

    /// 绘制混淆矩阵热力图
    void plot_confusion_matrix(const TrainResult::ConfusionMatrix& cm,
                               const std::string& output_path,
                               bool normalized = true);

    /// 绘制 Precision-Recall 曲线
    void plot_pr_curve(const TrainResult::PrCurveData& pr_data,
                       const std::string& output_path);

    /// 绘制 F1 分数曲线
    void plot_f1_curve(const TrainResult::F1CurveData& f1_data,
                       const std::string& output_path);

    /// 生成完整训练报告（JSON + Markdown + CSV）
    void generate_report(const TrainResult& result,
                         const TrainConfig& config,
                         const std::string& output_dir,
                         const std::string& model_name);

private:
    const TrainConfig::VisualizationConfig& vis_cfg_;

    /// 保存数值数据为 CSV 文件
    void save_csv(const std::vector<std::string>& headers,
                  const std::vector<std::vector<float>>& rows,
                  const std::string& output_path);

    /// 保存训练报告为 JSON 格式
    void save_json_report(const TrainResult& result,
                          const TrainConfig& config,
                          const std::string& output_path);

    /// 保存训练报告为 Markdown 格式
    void save_markdown_report(const TrainResult& result,
                              const TrainConfig& config,
                              const std::string& output_path);
};

} // namespace AI::neural_network::training
