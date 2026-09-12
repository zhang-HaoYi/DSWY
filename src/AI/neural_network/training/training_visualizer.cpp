// training_visualizer.cpp - 训练可视化工具实现

#include "AI/neural_network/training/training_visualizer.h"
#include "message/print.hpp"

#include <fstream>
#include <sstream>
#include <iomanip>
#include <filesystem>

#ifdef USE_OPENCV
#include <opencv2/imgproc.hpp>
#include <opencv2/highgui.hpp>
#endif

namespace AI::neural_network::training {

TrainingVisualizer::TrainingVisualizer(const TrainConfig::VisualizationConfig& vis_cfg)
    : vis_cfg_(vis_cfg) {}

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
    int w = 800, h = 400;
    cv::Mat img(h, w, CV_8UC3, cv::Scalar(245, 245, 245));
    if (train_losses.empty()) {
        cv::imwrite(output_path, img);
        return;
    }
    float y_min = *std::min_element(train_losses.begin(), train_losses.end());
    float y_max = *std::max_element(train_losses.begin(), train_losses.end());
    if (!val_losses.empty()) {
        y_min = std::min(y_min, *std::min_element(val_losses.begin(), val_losses.end()));
        y_max = std::max(y_max, *std::max_element(val_losses.begin(), val_losses.end()));
    }
    float margin = (y_max - y_min) * 0.1f;
    y_min = std::max(0.0f, y_min - margin);
    y_max += margin;

    auto to_x = [&](int i) { return 60 + i * (w - 90) / std::max(1, static_cast<int>(train_losses.size()) - 1); };
    auto to_y = [&](float v) { return h - 40 - static_cast<int>((v - y_min) / std::max(y_max - y_min, 1e-6f) * (h - 80)); };

    // 绘制训练损失曲线
    for (size_t i = 1; i < train_losses.size(); ++i) {
        cv::line(img, cv::Point(to_x(i - 1), to_y(train_losses[i - 1])),
                 cv::Point(to_x(i), to_y(train_losses[i])),
                 cv::Scalar(60, 80, 220), 2, cv::LINE_AA);
    }

    // 绘制验证损失曲线
    for (size_t i = 1; i < val_losses.size(); ++i) {
        int x1 = 0, x2 = 0;
        if (i - 1 < val_epochs.size() && i < val_epochs.size()) {
            x1 = to_x(val_epochs[i - 1] - 1);
            x2 = to_x(val_epochs[i] - 1);
        }
        cv::line(img, cv::Point(x1, to_y(val_losses[i - 1])),
                 cv::Point(x2, to_y(val_losses[i])),
                 cv::Scalar(60, 200, 60), 2, cv::LINE_AA);
    }

    cv::putText(img, "Loss Curve", cv::Point(w / 2 - 40, 25),
                cv::FONT_HERSHEY_SIMPLEX, 0.6, cv::Scalar(50, 50, 50), 2);
    cv::imwrite(output_path, img);
#endif
}

void TrainingVisualizer::plot_accuracy_curve(
    const std::vector<float>& train_accuracies,
    const std::vector<float>& val_accuracies,
    const std::vector<int>& val_epochs,
    const std::string& output_path)
{
    std::vector<std::string> headers = {"epoch", "train_accuracy"};
    std::vector<std::vector<float>> rows;
    for (size_t i = 0; i < train_accuracies.size(); ++i) {
        rows.push_back({static_cast<float>(i + 1), train_accuracies[i]});
    }
    save_csv(headers, rows, output_path.substr(0, output_path.find_last_of('.')) + ".csv");

#ifdef USE_OPENCV
    int w = 800, h = 400;
    cv::Mat img(h, w, CV_8UC3, cv::Scalar(245, 245, 245));
    if (train_accuracies.empty()) { cv::imwrite(output_path, img); return; }

    auto to_x = [&](int i) { return 60 + i * (w - 90) / std::max(1, static_cast<int>(train_accuracies.size()) - 1); };
    auto to_y = [&](float v) { return h - 40 - static_cast<int>(v * (h - 80)); };

    for (size_t i = 1; i < train_accuracies.size(); ++i) {
        cv::line(img, cv::Point(to_x(i - 1), to_y(train_accuracies[i - 1])),
                 cv::Point(to_x(i), to_y(train_accuracies[i])),
                 cv::Scalar(220, 80, 60), 2, cv::LINE_AA);
    }
    cv::putText(img, "Accuracy Curve", cv::Point(w / 2 - 50, 25),
                cv::FONT_HERSHEY_SIMPLEX, 0.6, cv::Scalar(50, 50, 50), 2);
    cv::imwrite(output_path, img);
#endif
}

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
    int w = 800, h = 300;
    cv::Mat img(h, w, CV_8UC3, cv::Scalar(245, 245, 245));
    if (learning_rates.empty()) { cv::imwrite(output_path, img); return; }

    float lr_max = *std::max_element(learning_rates.begin(), learning_rates.end());
    auto to_x = [&](int i) { return 60 + i * (w - 90) / std::max(1, static_cast<int>(learning_rates.size()) - 1); };
    auto to_y = [&](float v) { return h - 40 - static_cast<int>((v / std::max(lr_max, 1e-6f)) * (h - 80)); };

    for (size_t i = 1; i < learning_rates.size(); ++i) {
        cv::line(img, cv::Point(to_x(i - 1), to_y(learning_rates[i - 1])),
                 cv::Point(to_x(i), to_y(learning_rates[i])),
                 cv::Scalar(160, 60, 180), 2, cv::LINE_AA);
    }
    cv::putText(img, "Learning Rate", cv::Point(w / 2 - 45, 25),
                cv::FONT_HERSHEY_SIMPLEX, 0.6, cv::Scalar(50, 50, 50), 2);
    cv::imwrite(output_path, img);
#endif
}

void TrainingVisualizer::plot_confusion_matrix(
    const TrainResult::ConfusionMatrix& cm,
    const std::string& output_path,
    bool normalized)
{
    if (cm.matrix.empty()) return;

    int n = static_cast<int>(cm.matrix.size());
    int cell = std::max(30, 300 / n);
    int margin = 80;
    int w = margin + n * cell + 20;
    int h = margin + n * cell + 20;

#ifdef USE_OPENCV
    cv::Mat img(h, w, CV_8UC3, cv::Scalar(255, 255, 255));

    for (int i = 0; i < n; ++i) {
        for (int j = 0; j < n; ++j) {
            int val = cm.matrix[i][j];
            float intensity = 0.0f;
            int row_sum = 0;
            for (int k = 0; k < n; ++k) row_sum += cm.matrix[i][k];
            if (row_sum > 0 && normalized) {
                intensity = static_cast<float>(val) / row_sum;
            } else if (!normalized && cm.true_positives + cm.false_positives > 0) {
                intensity = static_cast<float>(val) / (cm.true_positives + cm.false_positives);
            }
            uchar gray = static_cast<uchar>(255 * (1.0f - intensity));
            cv::rectangle(img,
                cv::Point(margin + j * cell, margin + i * cell),
                cv::Point(margin + (j + 1) * cell, margin + (i + 1) * cell),
                cv::Scalar(gray, gray, gray), cv::FILLED);
            cv::rectangle(img,
                cv::Point(margin + j * cell, margin + i * cell),
                cv::Point(margin + (j + 1) * cell, margin + (i + 1) * cell),
                cv::Scalar(180, 180, 180), 1);

            std::string label = std::to_string(val);
            int baseline = 0;
            cv::Size ts = cv::getTextSize(label, cv::FONT_HERSHEY_SIMPLEX, 0.35, 1, &baseline);
            cv::putText(img, label,
                cv::Point(margin + j * cell + (cell - ts.width) / 2,
                          margin + i * cell + (cell + ts.height) / 2),
                cv::FONT_HERSHEY_SIMPLEX, 0.35, cv::Scalar(0, 0, 0), 1);
        }
    }
    cv::putText(img, "Confusion Matrix", cv::Point(w / 2 - 60, 25),
                cv::FONT_HERSHEY_SIMPLEX, 0.6, cv::Scalar(50, 50, 50), 2);
    cv::imwrite(output_path, img);
#endif
}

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
    int w = 600, h = 500;
    cv::Mat img(h, w, CV_8UC3, cv::Scalar(245, 245, 245));
    auto to_x = [&](float r) { return 60 + static_cast<int>(r * (w - 100)); };
    auto to_y = [&](float p) { return h - 50 - static_cast<int>(p * (h - 100)); };

    for (size_t i = 1; i < pr_data.precision.size(); ++i) {
        cv::line(img, cv::Point(to_x(pr_data.recall[i - 1]), to_y(pr_data.precision[i - 1])),
                 cv::Point(to_x(pr_data.recall[i]), to_y(pr_data.precision[i])),
                 cv::Scalar(200, 100, 50), 2, cv::LINE_AA);
    }
    cv::putText(img, "PR Curve (AP=" + std::to_string(pr_data.average_precision).substr(0, 5) + ")",
                cv::Point(w / 2 - 80, 25), cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(50, 50, 50), 1);
    cv::putText(img, "Recall", cv::Point(w / 2 - 20, h - 10),
                cv::FONT_HERSHEY_SIMPLEX, 0.4, cv::Scalar(100, 100, 100), 1);
    cv::imwrite(output_path, img);
#endif
}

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
    int w = 600, h = 400;
    cv::Mat img(h, w, CV_8UC3, cv::Scalar(245, 245, 245));
    auto to_x = [&](float t) { return 60 + static_cast<int>(t * (w - 100)); };
    auto to_y = [&](float f) { return h - 50 - static_cast<int>(f * (h - 100)); };

    for (size_t i = 1; i < f1_data.f1_scores.size(); ++i) {
        cv::line(img, cv::Point(to_x(f1_data.thresholds[i - 1]), to_y(f1_data.f1_scores[i - 1])),
                 cv::Point(to_x(f1_data.thresholds[i]), to_y(f1_data.f1_scores[i])),
                 cv::Scalar(50, 150, 200), 2, cv::LINE_AA);
    }
    cv::putText(img, "F1 Curve (best=" + std::to_string(f1_data.best_f1).substr(0, 5) + ")",
                cv::Point(w / 2 - 80, 25), cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(50, 50, 50), 1);
    cv::imwrite(output_path, img);
#endif
}

void TrainingVisualizer::generate_report(
    const TrainResult& result,
    const TrainConfig& config,
    const std::string& output_dir,
    const std::string& model_name)
{
    std::filesystem::create_directories(output_dir);
    if (vis_cfg_.loss_curve.save_csv) {
        save_json_report(result, config, output_dir + "/" + model_name + "_report.json");
    }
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
