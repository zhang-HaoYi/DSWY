// training_visualizer.cpp - 训练可视化工具实现（YOLOv8 官方风格）

#include "AI/neural_network/training/training_visualizer.h"
#include "message/print.hpp"

#include <fstream>
#include <sstream>
#include <iomanip>
#include <filesystem>
#include <algorithm>
#include <cmath>

#ifdef USE_OPENCV
#include <opencv2/imgproc.hpp>
#include <opencv2/highgui.hpp>
#endif

namespace AI::neural_network::training {

// YOLOv8 官方配色方案
namespace colors {
    // BGR 格式
    const cv::Scalar bg(255, 255, 255);          // 白色背景
    const cv::Scalar panel_bg(240, 240, 240);    // 浅灰面板
    const cv::Scalar grid(200, 200, 200);        // 网格线
    const cv::Scalar text(50, 50, 50);           // 深灰文字
    const cv::Scalar title(30, 30, 30);          // 标题

    // 曲线颜色（BGR）
    const cv::Scalar train_blue(180, 100, 50);   // 训练曲线 - 蓝
    const cv::Scalar val_green(50, 180, 50);     // 验证曲线 - 绿
    const cv::Scalar box_orange(50, 140, 220);   // Box 损失 - 橙
    const cv::Scalar cls_purple(180, 80, 160);   // Class 损失 - 紫
    const cv::Scalar dfl_red(60, 80, 200);       // DFL 损失 - 红
    const cv::Scalar lr_cyan(200, 180, 50);      // 学习率 - 青
    const cv::Scalar pr_blue(200, 150, 50);      // PR 曲线 - 蓝
    const cv::Scalar f1_green(100, 200, 100);    // F1 曲线 - 绿
}

TrainingVisualizer::TrainingVisualizer(const TrainConfig::VisualizationConfig& vis_cfg)
    : vis_cfg_(vis_cfg) {}

// ==============================================================================
// 辅助函数
// ==============================================================================

#ifdef USE_OPENCV

// 绘制平滑曲线
static void draw_smooth_curve(cv::Mat& img,
    const std::vector<float>& data,
    const cv::Scalar& color,
    int margin_left, int margin_top, int plot_w, int plot_h,
    float y_min, float y_max,
    bool smooth = true)
{
    if (data.empty()) return;

    int n = static_cast<int>(data.size());
    std::vector<float> plot_data = data;

    // 高斯平滑
    if (smooth && n > 3) {
        std::vector<float> smoothed(n);
        for (int i = 0; i < n; ++i) {
            float sum = 0.0f;
            float weight_sum = 0.0f;
            for (int j = std::max(0, i - 2); j <= std::min(n - 1, i + 2); ++j) {
                float w = 1.0f / (1.0f + std::abs(j - i));
                sum += data[j] * w;
                weight_sum += w;
            }
            smoothed[i] = sum / weight_sum;
        }
        plot_data = smoothed;
    }

    auto to_x = [&](int i) {
        return margin_left + i * plot_w / std::max(1, n - 1);
    };
    auto to_y = [&](float v) {
        float ratio = (v - y_min) / std::max(y_max - y_min, 1e-6f);
        return margin_top + plot_h - static_cast<int>(ratio * plot_h);
    };

    // 绘制曲线（带抗锯齿）
    for (int i = 1; i < n; ++i) {
        cv::line(img,
            cv::Point(to_x(i - 1), to_y(plot_data[i - 1])),
            cv::Point(to_x(i), to_y(plot_data[i])),
            color, 2, cv::LINE_AA);
    }

    // 绘制数据点
    for (int i = 0; i < n; ++i) {
        cv::circle(img, cv::Point(to_x(i), to_y(plot_data[i])),
            3, color, cv::FILLED, cv::LINE_AA);
    }
}

// 绘制网格
static void draw_grid(cv::Mat& img, int margin_left, int margin_top, int plot_w, int plot_h, int rows = 5) {
    for (int i = 0; i <= rows; ++i) {
        int y = margin_top + plot_h * i / rows;
        cv::line(img, cv::Point(margin_left, y), cv::Point(margin_left + plot_w, y),
            colors::grid, 1);
    }
}

// 绘制坐标轴标签
static void draw_axis_labels(cv::Mat& img,
    float y_min, float y_max,
    int margin_left, int margin_top, int plot_h,
    int num_epochs)
{
    int rows = 5;
    for (int i = 0; i <= rows; ++i) {
        int y = margin_top + plot_h * i / rows;
        float val = y_max - (y_max - y_min) * i / rows;

        std::ostringstream oss;
        oss << std::fixed << std::setprecision(2) << val;
        cv::putText(img, oss.str(),
            cv::Point(margin_left - 50, y + 5),
            cv::FONT_HERSHEY_SIMPLEX, 0.35, colors::text, 1);
    }

    // X 轴标签
    int step = std::max(1, num_epochs / 5);
    for (int i = 0; i <= num_epochs; i += step) {
        int x = margin_left + i * (img.cols - margin_left - 30) / std::max(1, num_epochs - 1);
        cv::putText(img, std::to_string(i + 1),
            cv::Point(x - 5, margin_top + plot_h + 20),
            cv::FONT_HERSHEY_SIMPLEX, 0.35, colors::text, 1);
    }
}

// 绘制标题
static void draw_title(cv::Mat& img, const std::string& title, int y = 25) {
    int text_width = cv::getTextSize(title, cv::FONT_HERSHEY_SIMPLEX, 0.6, 2, nullptr).width;
    cv::putText(img, title,
        cv::Point((img.cols - text_width) / 2, y),
        cv::FONT_HERSHEY_SIMPLEX, 0.6, colors::title, 2, cv::LINE_AA);
}

// 绘制图例
static void draw_legend(cv::Mat& img,
    const std::vector<std::pair<std::string, cv::Scalar>>& items,
    int x, int y)
{
    int item_height = 20;
    int box_width = 150;
    int box_height = static_cast<int>(items.size()) * item_height + 10;

    // 背景
    cv::rectangle(img, cv::Point(x, y), cv::Point(x + box_width, y + box_height),
        cv::Scalar(255, 255, 255), cv::FILLED);
    cv::rectangle(img, cv::Point(x, y), cv::Point(x + box_width, y + box_height),
        cv::Scalar(180, 180, 180), 1);

    for (size_t i = 0; i < items.size(); ++i) {
        int cy = y + 10 + static_cast<int>(i) * item_height;

        // 颜色线段
        cv::line(img, cv::Point(x + 5, cy + 7), cv::Point(x + 25, cy + 7),
            items[i].second, 3, cv::LINE_AA);

        // 文字
        cv::putText(img, items[i].first,
            cv::Point(x + 30, cy + 12),
            cv::FONT_HERSHEY_SIMPLEX, 0.4, colors::text, 1, cv::LINE_AA);
    }
}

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

    int w = 900, h = 500;
    cv::Mat img(h, w, CV_8UC3, colors::bg);

    int margin_left = 80, margin_right = 30, margin_top = 50, margin_bottom = 60;
    int plot_w = w - margin_left - margin_right;
    int plot_h = h - margin_top - margin_bottom;

    // 计算 Y 轴范围
    float y_min = *std::min_element(train_losses.begin(), train_losses.end());
    float y_max = *std::max_element(train_losses.begin(), train_losses.end());
    if (!val_losses.empty()) {
        y_min = std::min(y_min, *std::min_element(val_losses.begin(), val_losses.end()));
        y_max = std::max(y_max, *std::max_element(val_losses.begin(), val_losses.end()));
    }
    float margin = (y_max - y_min) * 0.1f;
    y_min = std::max(0.0f, y_min - margin);
    y_max += margin;

    // 绘制网格和坐标轴
    draw_grid(img, margin_left, margin_top, plot_w, plot_h);
    draw_axis_labels(img, y_min, y_max, margin_left, margin_top, plot_h,
        static_cast<int>(train_losses.size()));

    // 绘制训练损失曲线
    draw_smooth_curve(img, train_losses, colors::train_blue,
        margin_left, margin_top, plot_w, plot_h, y_min, y_max);

    // 绘制验证损失曲线
    if (!val_losses.empty() && !val_epochs.empty()) {
        std::vector<float> val_on_train_grid(train_losses.size(), 0.0f);
        for (size_t i = 0; i < val_losses.size() && i < val_epochs.size(); ++i) {
            int idx = val_epochs[i] - 1;
            if (idx >= 0 && idx < static_cast<int>(val_on_train_grid.size())) {
                val_on_train_grid[idx] = val_losses[i];
            }
        }
        draw_smooth_curve(img, val_on_train_grid, colors::val_green,
            margin_left, margin_top, plot_w, plot_h, y_min, y_max, false);
    }

    // 标题和图例
    draw_title(img, "Loss");
    draw_legend(img, {{"Train", colors::train_blue}, {"Val", colors::val_green}},
        w - 180, margin_top + 10);

    // X 轴标题
    cv::putText(img, "Epoch", cv::Point(w / 2 - 20, h - 15),
        cv::FONT_HERSHEY_SIMPLEX, 0.5, colors::text, 1);

    cv::imwrite(output_path, img);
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

    int w = 900, h = 500;
    cv::Mat img(h, w, CV_8UC3, colors::bg);

    int margin_left = 80, margin_right = 30, margin_top = 50, margin_bottom = 60;
    int plot_w = w - margin_left - margin_right;
    int plot_h = h - margin_top - margin_bottom;

    float y_min = 0.0f;
    float y_max = 1.0f;

    draw_grid(img, margin_left, margin_top, plot_w, plot_h);
    draw_axis_labels(img, y_min, y_max, margin_left, margin_top, plot_h,
        static_cast<int>(train_accuracies.size()));

    draw_smooth_curve(img, train_accuracies, colors::train_blue,
        margin_left, margin_top, plot_w, plot_h, y_min, y_max);

    draw_title(img, "Accuracy");
    draw_legend(img, {{"Train", colors::train_blue}}, w - 150, margin_top + 10);

    cv::putText(img, "Epoch", cv::Point(w / 2 - 20, h - 15),
        cv::FONT_HERSHEY_SIMPLEX, 0.5, colors::text, 1);

    cv::imwrite(output_path, img);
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

    int w = 900, h = 400;
    cv::Mat img(h, w, CV_8UC3, colors::bg);

    int margin_left = 80, margin_right = 30, margin_top = 50, margin_bottom = 60;
    int plot_w = w - margin_left - margin_right;
    int plot_h = h - margin_top - margin_bottom;

    float lr_max = *std::max_element(learning_rates.begin(), learning_rates.end());
    float lr_min = *std::min_element(learning_rates.begin(), learning_rates.end());
    float margin = (lr_max - lr_min) * 0.1f;
    lr_min = std::max(0.0f, lr_min - margin);
    lr_max += margin;

    draw_grid(img, margin_left, margin_top, plot_w, plot_h);
    draw_axis_labels(img, lr_min, lr_max, margin_left, margin_top, plot_h,
        static_cast<int>(learning_rates.size()));

    draw_smooth_curve(img, learning_rates, colors::lr_cyan,
        margin_left, margin_top, plot_w, plot_h, lr_min, lr_max, false);

    draw_title(img, "Learning Rate");

    cv::putText(img, "Epoch", cv::Point(w / 2 - 20, h - 15),
        cv::FONT_HERSHEY_SIMPLEX, 0.5, colors::text, 1);

    draw_legend(img, {{"Learning Rate", colors::lr_cyan}}, w - 180, margin_top + 10);

    cv::imwrite(output_path, img);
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

    int n = static_cast<int>(cm.matrix.size());
    int cell_size = std::max(40, std::min(60, 400 / n));
    int margin = 100;
    int w = margin + n * cell_size + 40;
    int h = margin + n * cell_size + 80;

#ifdef USE_OPENCV
    cv::Mat img(h, w, CV_8UC3, colors::bg);

    // 标题
    draw_title(img, "Confusion Matrix", 30);

    // 绘制热力图
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j < n; ++j) {
            int val = cm.matrix[i][j];

            // 计算颜色强度
            float intensity = 0.0f;
            int row_sum = 0;
            for (int k = 0; k < n; ++k) row_sum += cm.matrix[i][k];

            if (row_sum > 0 && normalized) {
                intensity = static_cast<float>(val) / row_sum;
            } else if (!normalized && val > 0) {
                intensity = std::min(1.0f, static_cast<float>(val) / 100.0f);
            }

            // 白色 → 蓝色渐变
            uchar r = static_cast<uchar>(255 * (1.0f - intensity * 0.8f));
            uchar g = static_cast<uchar>(255 * (1.0f - intensity * 0.6f));
            uchar b = 255;

            int x = margin + j * cell_size;
            int y = margin + i * cell_size;

            cv::rectangle(img, cv::Point(x, y), cv::Point(x + cell_size, y + cell_size),
                cv::Scalar(b, g, r), cv::FILLED);
            cv::rectangle(img, cv::Point(x, y), cv::Point(x + cell_size, y + cell_size),
                cv::Scalar(180, 180, 180), 1);

            // 数值标签
            std::string label = std::to_string(val);
            int baseline = 0;
            cv::Size ts = cv::getTextSize(label, cv::FONT_HERSHEY_SIMPLEX, 0.5, 1, &baseline);
            cv::putText(img, label,
                cv::Point(x + (cell_size - ts.width) / 2, y + (cell_size + ts.height) / 2),
                cv::FONT_HERSHEY_SIMPLEX, 0.5, colors::text, 1, cv::LINE_AA);
        }
    }

    // 轴标签
    cv::putText(img, "Predicted", cv::Point(w / 2 - 30, h - 20),
        cv::FONT_HERSHEY_SIMPLEX, 0.5, colors::text, 1);
    cv::putText(img, "True", cv::Point(10, h / 2),
        cv::FONT_HERSHEY_SIMPLEX, 0.5, colors::text, 1);

    cv::imwrite(output_path, img);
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
    int w = 700, h = 600;
    cv::Mat img(h, w, CV_8UC3, colors::bg);

    int margin_left = 80, margin_right = 30, margin_top = 50, margin_bottom = 60;
    int plot_w = w - margin_left - margin_right;
    int plot_h = h - margin_top - margin_bottom;

    draw_grid(img, margin_left, margin_top, plot_w, plot_h);

    // 绘制 PR 曲线
    auto to_x = [&](float r) { return margin_left + static_cast<int>(r * plot_w); };
    auto to_y = [&](float p) { return margin_top + plot_h - static_cast<int>(p * plot_h); };

    for (size_t i = 1; i < pr_data.precision.size(); ++i) {
        cv::line(img,
            cv::Point(to_x(pr_data.recall[i - 1]), to_y(pr_data.precision[i - 1])),
            cv::Point(to_x(pr_data.recall[i]), to_y(pr_data.precision[i])),
            colors::pr_blue, 2, cv::LINE_AA);
    }

    // AP 标注
    std::string ap_text = "AP = " + std::to_string(pr_data.average_precision).substr(0, 5);
    cv::putText(img, ap_text,
        cv::Point(margin_left + 20, margin_top + 30),
        cv::FONT_HERSHEY_SIMPLEX, 0.6, colors::pr_blue, 2, cv::LINE_AA);

    draw_title(img, "Precision-Recall Curve");

    cv::putText(img, "Recall", cv::Point(w / 2 - 20, h - 15),
        cv::FONT_HERSHEY_SIMPLEX, 0.5, colors::text, 1);

    draw_legend(img, {{"PR Curve", colors::pr_blue}}, w - 170, margin_top + 10);

    cv::imwrite(output_path, img);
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
    int w = 700, h = 500;
    cv::Mat img(h, w, CV_8UC3, colors::bg);

    int margin_left = 80, margin_right = 30, margin_top = 50, margin_bottom = 60;
    int plot_w = w - margin_left - margin_right;
    int plot_h = h - margin_top - margin_bottom;

    draw_grid(img, margin_left, margin_top, plot_w, plot_h);

    draw_smooth_curve(img, f1_data.f1_scores, colors::f1_green,
        margin_left, margin_top, plot_w, plot_h, 0.0f, 1.0f);

    // 标注最佳 F1
    std::string f1_text = "Best F1 = " + std::to_string(f1_data.best_f1).substr(0, 5);
    cv::putText(img, f1_text,
        cv::Point(margin_left + 20, margin_top + 30),
        cv::FONT_HERSHEY_SIMPLEX, 0.6, colors::f1_green, 2, cv::LINE_AA);

    draw_title(img, "F1 Curve");

    cv::putText(img, "Confidence Threshold", cv::Point(w / 2 - 60, h - 15),
        cv::FONT_HERSHEY_SIMPLEX, 0.5, colors::text, 1);

    draw_legend(img, {{"F1 Curve", colors::f1_green}}, w - 170, margin_top + 10);

    cv::imwrite(output_path, img);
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
