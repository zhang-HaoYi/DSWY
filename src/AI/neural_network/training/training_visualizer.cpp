// training_visualizer.cpp - 训练可视化工具实现（YOLOv8 官方风格）

#include "AI/neural_network/training/training_visualizer.h"
#include "message/print.hpp"

#include <fstream>
#include <iomanip>
#include <filesystem>

#ifdef USE_OPENCV
#include <opencv2/highgui.hpp>
#include "CV/plot/plot.h"
#endif

namespace AI::neural_network::training {

TrainingVisualizer::TrainingVisualizer(const TrainConfig::VisualizationConfig& vis_cfg)
    : vis_cfg_(vis_cfg) {}

// ==============================================================================
// 辅助函数（构建 CV::plot 图表结构并落盘）
// ==============================================================================

#ifdef USE_OPENCV

namespace {

// float 序列转 double（CV::plot 折线图坐标类型为 double）
std::vector<double> to_double_series(const std::vector<float>& data) {
    std::vector<double> out;
    out.reserve(data.size());
    for (float v : data) out.push_back(static_cast<double>(v));
    return out;
}

// 绘制结果落盘：成功写 PNG，失败打印警告
template <typename T>
void save_chart_image(const mylib::result<T, CV::cv_error>& r,
                      const std::string& output_path,
                      const char* chart_name)
{
    if (r.ok()) {
        cv::imwrite(output_path, r.value());
    } else {
        print(MES::_war, "TrainingVisualizer: {} 绘制失败: {}", chart_name, r.message());
    }
}

// 构建损失折线图（Train + Val 双序列，Val 按实际 epoch 定位，不填充 0 网格）
CV::plot::line_chart build_loss_chart(
    const std::vector<float>& train_losses,
    const std::vector<float>& val_losses,
    const std::vector<int>& val_epochs)
{
    CV::plot::line_chart chart;
    chart.title = "Loss";
    chart.x_label = "Epoch";

    CV::plot::line_series train;
    train.name = "Train";
    train.y = to_double_series(train_losses);
    chart.series.push_back(std::move(train));

    if (!val_losses.empty() && !val_epochs.empty()) {
        CV::plot::line_series val;
        val.name = "Val";
        for (size_t i = 0; i < val_losses.size() && i < val_epochs.size(); ++i) {
            val.x.push_back(static_cast<double>(val_epochs[i]));
            val.y.push_back(static_cast<double>(val_losses[i]));
        }
        chart.series.push_back(std::move(val));
    }
    return chart;
}

// 构建准确率折线图
CV::plot::line_chart build_accuracy_chart(const std::vector<float>& train_accuracies) {
    CV::plot::line_chart chart;
    chart.title = "Accuracy";
    chart.x_label = "Epoch";

    CV::plot::line_series train;
    train.name = "Train";
    train.y = to_double_series(train_accuracies);
    chart.series.push_back(std::move(train));
    return chart;
}

// 构建学习率折线图
CV::plot::line_chart build_lr_chart(const std::vector<float>& learning_rates) {
    CV::plot::line_chart chart;
    chart.title = "Learning Rate";
    chart.x_label = "Epoch";

    CV::plot::line_series series;
    series.name = "Learning Rate";
    series.y = to_double_series(learning_rates);
    chart.series.push_back(std::move(series));
    return chart;
}

// 构建 PR 曲线折线图（标题携带 AP 值）
CV::plot::line_chart build_pr_chart(const TrainResult::PrCurveData& pr_data) {
    CV::plot::line_chart chart;
    chart.title = "Precision-Recall Curve (AP=" +
                  std::to_string(pr_data.average_precision).substr(0, 5) + ")";
    chart.x_label = "Recall";
    chart.y_label = "Precision";

    CV::plot::line_series series;
    series.name = "PR Curve";
    series.x = to_double_series(pr_data.recall);
    series.y = to_double_series(pr_data.precision);
    chart.series.push_back(std::move(series));
    return chart;
}

// 构建 F1 曲线折线图（标题携带最佳 F1 值）
CV::plot::line_chart build_f1_chart(const TrainResult::F1CurveData& f1_data) {
    CV::plot::line_chart chart;
    chart.title = "F1 Curve (Best F1=" +
                  std::to_string(f1_data.best_f1).substr(0, 5) + ")";
    chart.x_label = "Confidence Threshold";

    CV::plot::line_series series;
    series.name = "F1 Curve";
    series.x = to_double_series(f1_data.thresholds);
    series.y = to_double_series(f1_data.f1_scores);
    chart.series.push_back(std::move(series));
    return chart;
}

} // namespace

#endif // USE_OPENCV

// ==============================================================================
// 主生成函数
// ==============================================================================

void TrainingVisualizer::generate_all(
    const TrainResult& result,
    const std::string& output_dir,
    const std::string& model_name)
{
    std::filesystem::create_directories(output_dir);

    if (vis_cfg_.loss_curve.enabled) {
        plot_loss_curve(result.losses, result.val_losses, result.val_epochs,
                        output_dir + "/loss_curve.png");
    }
    if (vis_cfg_.accuracy_curve.enabled && !result.train_accuracies.empty()) {
        plot_accuracy_curve(result.train_accuracies, result.val_accuracies,
                            result.val_epochs, output_dir + "/accuracy_curve.png");
    }
    if (vis_cfg_.lr_curve.enabled && !result.learning_rates.empty()) {
        plot_lr_curve(result.learning_rates, output_dir + "/lr_curve.png");
    }
    if (vis_cfg_.confusion_matrix.enabled) {
        plot_confusion_matrix(result.confusion_matrix,
                              output_dir + "/confusion_matrix.png",
                              vis_cfg_.confusion_matrix.normalized);
    }
    if (vis_cfg_.pr_curve.enabled) {
        plot_pr_curve(result.pr_curve, output_dir + "/pr_curve.png");
    }
    if (vis_cfg_.f1_curve.enabled) {
        plot_f1_curve(result.f1_curve, output_dir + "/f1_curve.png");
    }

#ifdef USE_OPENCV
    // 汇总拼版：将本次已成功生成（PNG 落盘）的曲线图合并为一张 summary 图
    std::vector<std::variant<CV::plot::line_chart,
                             CV::plot::confusion_matrix_chart,
                             CV::plot::distribution_chart>> summary_charts;
    if (vis_cfg_.loss_curve.enabled &&
        std::filesystem::exists(output_dir + "/loss_curve.png")) {
        summary_charts.emplace_back(
            build_loss_chart(result.losses, result.val_losses, result.val_epochs));
    }
    if (vis_cfg_.accuracy_curve.enabled &&
        std::filesystem::exists(output_dir + "/accuracy_curve.png")) {
        summary_charts.emplace_back(build_accuracy_chart(result.train_accuracies));
    }
    if (vis_cfg_.lr_curve.enabled &&
        std::filesystem::exists(output_dir + "/lr_curve.png")) {
        summary_charts.emplace_back(build_lr_chart(result.learning_rates));
    }
    if (vis_cfg_.pr_curve.enabled &&
        std::filesystem::exists(output_dir + "/pr_curve.png")) {
        summary_charts.emplace_back(build_pr_chart(result.pr_curve));
    }
    if (vis_cfg_.f1_curve.enabled &&
        std::filesystem::exists(output_dir + "/f1_curve.png")) {
        summary_charts.emplace_back(build_f1_chart(result.f1_curve));
    }

    if (!summary_charts.empty()) {
        CV::plot::plot_config summary_cfg;
        summary_cfg.width = 1600;
        summary_cfg.height = 1000;
        save_chart_image(CV::plot::draw_charts(summary_charts, 2, summary_cfg),
                         output_dir + "/summary.png", "summary");
    }
#endif

    print(MES::_inf, "TrainingVisualizer: 可视化已生成到 {}", output_dir);
}

// ==============================================================================
// 损失曲线（YOLOv8 风格：训练 + 验证双曲线）
// ==============================================================================

void TrainingVisualizer::plot_loss_curve(
    const std::vector<float>& train_losses,
    const std::vector<float>& val_losses,
    const std::vector<int>& val_epochs,
    const std::string& output_path)
{
    // CSV 输出
    std::vector<std::string> headers = {"epoch", "train_loss"};
    std::vector<std::vector<float>> rows;
    for (size_t i = 0; i < train_losses.size(); ++i) {
        rows.push_back({static_cast<float>(i + 1), train_losses[i]});
    }
    save_csv(headers, rows, output_path.substr(0, output_path.find_last_of('.')) + ".csv");

#ifdef USE_OPENCV
    if (train_losses.empty()) return;

    // 填充图表结构，交由 CV::plot 绘制（900x500，margin 用默认值）
    auto chart = build_loss_chart(train_losses, val_losses, val_epochs);
    CV::plot::plot_config cfg;
    cfg.width = 900;
    cfg.height = 500;
    save_chart_image(CV::plot::draw_line_chart(chart, cfg), output_path, "损失曲线");
#endif
}

// ==============================================================================
// 准确率曲线
// ==============================================================================

void TrainingVisualizer::plot_accuracy_curve(
    const std::vector<float>& train_accuracies,
    const std::vector<float>& val_accuracies,
    const std::vector<int>& val_epochs,
    const std::string& output_path)
{
    std::vector<std::string> headers = {"epoch", "accuracy"};
    std::vector<std::vector<float>> rows;
    for (size_t i = 0; i < train_accuracies.size(); ++i) {
        rows.push_back({static_cast<float>(i + 1), train_accuracies[i]});
    }
    save_csv(headers, rows, output_path.substr(0, output_path.find_last_of('.')) + ".csv");

#ifdef USE_OPENCV
    if (train_accuracies.empty()) return;

    // 填充图表结构，交由 CV::plot 绘制（900x500，margin 用默认值）
    auto chart = build_accuracy_chart(train_accuracies);
    CV::plot::plot_config cfg;
    cfg.width = 900;
    cfg.height = 500;
    save_chart_image(CV::plot::draw_line_chart(chart, cfg), output_path, "准确率曲线");
#endif
}

// ==============================================================================
// 学习率曲线
// ==============================================================================

void TrainingVisualizer::plot_lr_curve(
    const std::vector<float>& learning_rates,
    const std::string& output_path)
{
    std::vector<std::string> headers = {"epoch", "learning_rate"};
    std::vector<std::vector<float>> rows;
    for (size_t i = 0; i < learning_rates.size(); ++i) {
        rows.push_back({static_cast<float>(i + 1), learning_rates[i]});
    }
    save_csv(headers, rows, output_path.substr(0, output_path.find_last_of('.')) + ".csv");

#ifdef USE_OPENCV
    if (learning_rates.empty()) return;

    // 填充图表结构，交由 CV::plot 绘制（900x400，margin 用默认值）
    auto chart = build_lr_chart(learning_rates);
    CV::plot::plot_config cfg;
    cfg.width = 900;
    cfg.height = 400;
    save_chart_image(CV::plot::draw_line_chart(chart, cfg), output_path, "学习率曲线");
#endif
}

// ==============================================================================
// 混淆矩阵热力图
// ==============================================================================

void TrainingVisualizer::plot_confusion_matrix(
    const TrainResult::ConfusionMatrix& cm,
    const std::string& output_path,
    bool normalized)
{
    if (cm.matrix.empty()) return;

    // 注：normalized 参数语义已变更 —— 迁移到 CV::plot 后由绘图模块统一按
    // 全局最大值做渐变着色，不再支持按行归一化；参数仅为保持接口兼容而保留。
    (void)normalized;

#ifdef USE_OPENCV
    // 填充图表结构，交由 CV::plot 绘制（700x600，margin 用默认值）
    CV::plot::confusion_matrix_chart chart;
    chart.title = "Confusion Matrix";
    chart.matrix = cm.matrix;
    if (!cm.class_names.empty()) {
        chart.class_names = cm.class_names;
    }
    CV::plot::plot_config cfg;
    cfg.width = 700;
    cfg.height = 600;
    save_chart_image(CV::plot::draw_confusion_matrix(chart, cfg), output_path, "混淆矩阵");
#endif
}

// ==============================================================================
// PR 曲线
// ==============================================================================

void TrainingVisualizer::plot_pr_curve(
    const TrainResult::PrCurveData& pr_data,
    const std::string& output_path)
{
    if (pr_data.precision.empty()) return;

    std::vector<std::string> headers = {"recall", "precision", "threshold"};
    std::vector<std::vector<float>> rows;
    for (size_t i = 0; i < pr_data.precision.size(); ++i) {
        rows.push_back({pr_data.recall[i], pr_data.precision[i], pr_data.thresholds[i]});
    }
    save_csv(headers, rows, output_path.substr(0, output_path.find_last_of('.')) + ".csv");

#ifdef USE_OPENCV
    // 填充图表结构，交由 CV::plot 绘制（700x600，margin 用默认值）
    auto chart = build_pr_chart(pr_data);
    CV::plot::plot_config cfg;
    cfg.width = 700;
    cfg.height = 600;
    save_chart_image(CV::plot::draw_line_chart(chart, cfg), output_path, "PR 曲线");
#endif
}

// ==============================================================================
// F1 曲线
// ==============================================================================

void TrainingVisualizer::plot_f1_curve(
    const TrainResult::F1CurveData& f1_data,
    const std::string& output_path)
{
    if (f1_data.f1_scores.empty()) return;

    std::vector<std::string> headers = {"threshold", "f1_score"};
    std::vector<std::vector<float>> rows;
    for (size_t i = 0; i < f1_data.f1_scores.size(); ++i) {
        rows.push_back({f1_data.thresholds[i], f1_data.f1_scores[i]});
    }
    save_csv(headers, rows, output_path.substr(0, output_path.find_last_of('.')) + ".csv");

#ifdef USE_OPENCV
    // 填充图表结构，交由 CV::plot 绘制（700x500，margin 用默认值）
    auto chart = build_f1_chart(f1_data);
    CV::plot::plot_config cfg;
    cfg.width = 700;
    cfg.height = 500;
    save_chart_image(CV::plot::draw_line_chart(chart, cfg), output_path, "F1 曲线");
#endif
}

// ==============================================================================
// 报告生成
// ==============================================================================

void TrainingVisualizer::generate_report(
    const TrainResult& result,
    const TrainConfig& config,
    const std::string& output_dir,
    const std::string& model_name)
{
    std::filesystem::create_directories(output_dir);
    save_json_report(result, config, output_dir + "/" + model_name + "_report.json");
}

void TrainingVisualizer::save_csv(
    const std::vector<std::string>& headers,
    const std::vector<std::vector<float>>& rows,
    const std::string& output_path)
{
    std::ofstream f(output_path);
    if (!f.is_open()) return;
    for (size_t i = 0; i < headers.size(); ++i) {
        if (i > 0) f << ",";
        f << headers[i];
    }
    f << "\n";
    for (const auto& row : rows) {
        for (size_t i = 0; i < row.size(); ++i) {
            if (i > 0) f << ",";
            f << std::fixed << std::setprecision(6) << row[i];
        }
        f << "\n";
    }
}

void TrainingVisualizer::save_json_report(
    const TrainResult& result,
    const TrainConfig& config,
    const std::string& output_path)
{
    std::ofstream f(output_path);
    if (!f.is_open()) return;
    f << "{\n";
    f << "  \"model_name\": \"" << config.model_name << "\",\n";
    f << "  \"epochs\": " << config.epochs << ",\n";
    f << "  \"batch_size\": " << config.batch_size << ",\n";
    f << "  \"learning_rate\": " << config.learning_rate << ",\n";
    f << "  \"optimizer\": \"" << config.optimizer << "\",\n";
    f << "  \"final_loss\": " << result.final_loss << ",\n";
    f << "  \"timing\": {\n";
    f << "    \"total_seconds\": " << result.timing.total_seconds << ",\n";
    f << "    \"avg_epoch_seconds\": " << result.timing.avg_epoch_seconds << "\n";
    f << "  },\n";
    f << "  \"exported_files\": [";
    for (size_t i = 0; i < result.exported_files.size(); ++i) {
        if (i > 0) f << ", ";
        f << "\"" << result.exported_files[i] << "\"";
    }
    f << "]\n";
    f << "}\n";
}

void TrainingVisualizer::save_markdown_report(
    const TrainResult& result,
    const TrainConfig& config,
    const std::string& output_path)
{
    std::ofstream f(output_path);
    if (!f.is_open()) return;
    f << "# Training Report: " << config.model_name << "\n\n";
    f << "## Configuration\n\n";
    f << "- Epochs: " << config.epochs << "\n";
    f << "- Batch Size: " << config.batch_size << "\n";
    f << "- Learning Rate: " << config.learning_rate << "\n";
    f << "- Optimizer: " << config.optimizer << "\n\n";
    f << "## Results\n\n";
    f << "- Final Loss: " << result.final_loss << "\n";
    f << "- Total Time: " << result.timing.total_seconds << "s\n";
}

} // namespace AI::neural_network::training
