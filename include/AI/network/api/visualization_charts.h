// visualization_charts.h - 可视化图表扩展模块
// 提供混淆矩阵、ROC曲线、PR曲线等高级可视化功能
//
// 功能：
// - 混淆矩阵热力图（Confusion Matrix Heatmap）
// - ROC曲线（Receiver Operating Characteristic）
// - PR曲线（Precision-Recall Curve）
// - 交互式可视化（缩放、悬停、区域选择）
//
// 依赖：OpenCV（条件编译）

#pragma once

#include "message/print.hpp"
#include "metrics.h"

#include <vector>
#include <string>
#include <cmath>
#include <algorithm>
#include <sstream>
#include <iomanip>
#include <numeric>
#include <map>

#include <filesystem>

// OpenCV 条件编译
#ifdef USE_OPENCV
#include <opencv2/opencv.hpp>
#endif

namespace AI {
namespace network {
namespace api {

// 交互式可视化配置
struct interactive_config {
    bool enable_zoom = true;
    bool enable_hover = true;
    bool enable_region_select = false;
    double zoom_factor = 1.2;
    std::string window_name = "Visualization";
};

// 混淆矩阵可视化配置
struct confusion_matrix_config {
    int image_width = 600;
    int image_height = 600;
    int margin = 80;
    bool show_values = true;
    bool show_percentages = false;
    bool normalize = false;
    std::string title = "Confusion Matrix";
    std::vector<std::string> class_names;
    interactive_config interactive;
};

// ROC曲线配置
struct roc_curve_config {
    int image_width = 700;
    int image_height = 600;
    int margin = 80;
    std::string title = "ROC Curve";
    std::string positive_label = "Positive";
    bool show_auc = true;
    bool show_thresholds = false;
    interactive_config interactive;
};

// PR曲线配置
struct pr_curve_config {
    int image_width = 700;
    int image_height = 600;
    int margin = 80;
    std::string title = "Precision-Recall Curve";
    std::string positive_label = "Positive";
    bool show_ap = true;    // Average Precision
    interactive_config interactive;
};

// 交互式可视化状态
struct interactive_state {
    double scale = 1.0;
    double offset_x = 0.0;
    double offset_y = 0.0;
    cv::Point mouse_pos;
    bool mouse_down = false;
    cv::Point drag_start;
    cv::Rect selection_rect;
    bool has_selection = false;
};

// ========== 可视化图表生成器 ==========

class chart_visualizer {
public:
    // 生成混淆矩阵热力图
    static cv::Mat draw_confusion_matrix(
        const std::vector<std::vector<int>>& matrix,
        const confusion_matrix_config& config = {}
    );

    // 生成ROC曲线
    static cv::Mat draw_roc_curve(
        const std::vector<float>& scores,
        const std::vector<int>& labels,
        const roc_curve_config& config = {}
    );

    // 生成PR曲线
    static cv::Mat draw_pr_curve(
        const std::vector<float>& scores,
        const std::vector<int>& labels,
        const pr_curve_config& config = {}
    );

    // 生成多类ROC曲线（One-vs-Rest）
    static cv::Mat draw_multiclass_roc(
        const std::vector<std::vector<float>>& scores,
        const std::vector<int>& labels,
        int num_classes,
        const roc_curve_config& config = {}
    );

    // 显示交互式窗口
    static void show_interactive(
        const cv::Mat& image,
        const interactive_config& config = {}
    );

    // 保存图像
    static bool save_chart(const cv::Mat& image, const std::string& path);

private:
    // 计算ROC曲线点
    static void compute_roc_points(
        const std::vector<float>& scores,
        const std::vector<int>& labels,
        std::vector<float>& fpr,
        std::vector<float>& tpr,
        std::vector<float>& thresholds
    );

    // 计算AUC
    static float compute_auc(
        const std::vector<float>& x,
        const std::vector<float>& y
    );

    // 计算PR曲线点
    static void compute_pr_points(
        const std::vector<float>& scores,
        const std::vector<int>& labels,
        std::vector<float>& precision,
        std::vector<float>& recall,
        std::vector<float>& thresholds
    );

    // 计算AP（Average Precision）
    static float compute_average_precision(
        const std::vector<float>& precision,
        const std::vector<float>& recall
    );

    // 交互式窗口回调
    static void on_mouse(int event, int x, int y, int flags, void* userdata);

    // 绘制图表背景
    static void draw_chart_base(
        cv::Mat& image,
        const cv::Rect& chart_area,
        const std::string& title,
        const std::string& x_label,
        const std::string& y_label,
        float x_min, float x_max,
        float y_min, float y_max
    );

    // 绘制对角线（参考线）
    static void draw_diagonal(
        cv::Mat& image,
        const cv::Rect& chart_area
    );

    // 绘制数值标签
    static void draw_value_label(
        cv::Mat& image,
        const std::string& text,
        cv::Point pos,
        const cv::Scalar& color = cv::Scalar{50, 50, 50}
    );
};

// ========== 实现 ==========

inline void chart_visualizer::draw_value_label(
    cv::Mat& image,
    const std::string& text,
    cv::Point pos,
    const cv::Scalar& color
) {
    int baseline = 0;
    cv::Size text_size = cv::getTextSize(text, cv::FONT_HERSHEY_SIMPLEX, 0.5, 1, &baseline);
    
    // 背景
    cv::rectangle(
        image,
        cv::Rect(pos.x, pos.y - text_size.height, text_size.width + 4, text_size.height + 4),
        cv::Scalar{255, 255, 255},
        cv::FILLED
    );
    
    // 文字
    cv::putText(
        image,
        text,
        cv::Point(pos.x + 2, pos.y),
        cv::FONT_HERSHEY_SIMPLEX,
        0.5,
        color,
        1,
        cv::LINE_AA
    );
}

inline void chart_visualizer::draw_chart_base(
    cv::Mat& image,
    const cv::Rect& chart_area,
    const std::string& title,
    const std::string& x_label,
    const std::string& y_label,
    float x_min, float x_max,
    float y_min, float y_max
) {
    // 填充背景
    cv::rectangle(image, chart_area, cv::Scalar{255, 255, 255}, cv::FILLED);
    
    // 绘制网格
    for (int i = 0; i <= 10; ++i) {
        int x = chart_area.x + chart_area.width * i / 10;
        cv::line(image, cv::Point(x, chart_area.y), 
                 cv::Point(x, chart_area.y + chart_area.height),
                 cv::Scalar{230, 230, 230}, 1);
        
        int y = chart_area.y + chart_area.height * i / 10;
        cv::line(image, cv::Point(chart_area.x, y),
                 cv::Point(chart_area.x + chart_area.width, y),
                 cv::Scalar{230, 230, 230}, 1);
    }
    
    // 绘制边框
    cv::rectangle(image, chart_area, cv::Scalar{100, 100, 100}, 2);
    
    // X轴标签
    for (int i = 0; i <= 5; ++i) {
        float val = x_min + (x_max - x_min) * i / 5.0f;
        int x = chart_area.x + chart_area.width * i / 5;
        
        std::ostringstream oss;
        oss << std::fixed << std::setprecision(2) << val;
        cv::putText(image, oss.str(), cv::Point(x - 15, chart_area.y + chart_area.height + 20),
                    cv::FONT_HERSHEY_SIMPLEX, 0.4, cv::Scalar{50, 50, 50}, 1, cv::LINE_AA);
    }
    
    // Y轴标签
    for (int i = 0; i <= 5; ++i) {
        float val = y_min + (y_max - y_min) * i / 5.0f;
        int y = chart_area.y + chart_area.height - chart_area.height * i / 5;
        
        std::ostringstream oss;
        oss << std::fixed << std::setprecision(2) << val;
        cv::putText(image, oss.str(), cv::Point(chart_area.x - 50, y + 4),
                    cv::FONT_HERSHEY_SIMPLEX, 0.4, cv::Scalar{50, 50, 50}, 1, cv::LINE_AA);
    }
    
    // X轴标题
    int x_label_width = cv::getTextSize(x_label, cv::FONT_HERSHEY_SIMPLEX, 0.5, 1, nullptr).width;
    cv::putText(image, x_label,
                cv::Point(chart_area.x + (chart_area.width - x_label_width) / 2,
                          chart_area.y + chart_area.height + 45),
                cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar{50, 50, 50}, 1, cv::LINE_AA);
    
    // Y轴标题
    cv::putText(image, y_label, cv::Point(15, chart_area.y - 10),
                cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar{50, 50, 50}, 1, cv::LINE_AA);
    
    // 主标题
    int title_width = cv::getTextSize(title, cv::FONT_HERSHEY_SIMPLEX, 0.65, 2, nullptr).width;
    cv::putText(image, title,
                cv::Point(image.cols / 2 - title_width / 2, 30),
                cv::FONT_HERSHEY_SIMPLEX, 0.65, cv::Scalar{30, 30, 30}, 2, cv::LINE_AA);
}

inline void chart_visualizer::draw_diagonal(
    cv::Mat& image,
    const cv::Rect& chart_area
) {
    cv::line(
        image,
        cv::Point(chart_area.x, chart_area.y + chart_area.height),
        cv::Point(chart_area.x + chart_area.width, chart_area.y),
        cv::Scalar{200, 200, 200},
        1,
        cv::LINE_AA
    );
}

inline void chart_visualizer::compute_roc_points(
    const std::vector<float>& scores,
    const std::vector<int>& labels,
    std::vector<float>& fpr,
    std::vector<float>& tpr,
    std::vector<float>& thresholds
) {
    if (scores.empty() || labels.empty() || scores.size() != labels.size()) return;
    
    // 创建索引并按分数排序（降序）
    size_t n = scores.size();
    std::vector<size_t> indices(n);
    std::iota(indices.begin(), indices.end(), 0);
    
    std::sort(indices.begin(), indices.end(), [&](size_t a, size_t b) {
        return scores[a] > scores[b];
    });
    
    // 统计正负样本数
    int total_pos = 0;
    int total_neg = 0;
    for (int label : labels) {
        if (label > 0) ++total_pos;
        else ++total_neg;
    }
    
    if (total_pos == 0 || total_neg == 0) return;
    
    fpr.clear();
    tpr.clear();
    thresholds.clear();
    
    // 从(1,1)开始，向(0,0)移动
    int tp = 0;
    int fp = 0;
    
    fpr.push_back(1.0f);
    tpr.push_back(1.0f);
    thresholds.push_back(scores[indices[0]] + 0.01f);
    
    for (size_t i = 0; i < n; ++i) {
        size_t idx = indices[i];
        if (labels[idx] > 0) {
            ++tp;
        } else {
            ++fp;
        }
        
        float current_fpr = static_cast<float>(total_neg - fp) / total_neg;
        float current_tpr = static_cast<float>(total_pos - tp) / total_pos;
        
        fpr.push_back(current_fpr);
        tpr.push_back(current_tpr);
        
        if (i + 1 < n) {
            thresholds.push_back((scores[idx] + scores[indices[i + 1]]) / 2.0f);
        } else {
            thresholds.push_back(scores[idx] - 0.01f);
        }
    }
}

inline float chart_visualizer::compute_auc(
    const std::vector<float>& x,
    const std::vector<float>& y
) {
    if (x.size() < 2 || x.size() != y.size()) return 0.5f;
    
    float auc = 0.0f;
    for (size_t i = 1; i < x.size(); ++i) {
        auc += (x[i - 1] - x[i]) * (y[i - 1] + y[i]) / 2.0f;
    }
    
    return auc;
}

inline void chart_visualizer::compute_pr_points(
    const std::vector<float>& scores,
    const std::vector<int>& labels,
    std::vector<float>& precision,
    std::vector<float>& recall,
    std::vector<float>& thresholds
) {
    std::vector<float> fpr, tpr;
    compute_roc_points(scores, labels, fpr, tpr, thresholds);
    
    if (fpr.empty()) return;
    
    // 从ROC点计算PR点
    size_t n = scores.size();
    std::vector<size_t> indices(n);
    std::iota(indices.begin(), indices.end(), 0);
    
    std::sort(indices.begin(), indices.end(), [&](size_t a, size_t b) {
        return scores[a] > scores[b];
    });
    
    int total_pos = 0;
    for (int label : labels) {
        if (label > 0) ++total_pos;
    }
    
    precision.clear();
    recall.clear();
    
    int tp = 0;
    int fp = 0;
    
    // 初始点（高阈值）
    precision.push_back(1.0f);
    recall.push_back(0.0f);
    
    for (size_t i = 0; i < n; ++i) {
        size_t idx = indices[i];
        if (labels[idx] > 0) {
            ++tp;
        } else {
            ++fp;
        }
        
        float current_precision = (tp + fp > 0) ? 
            static_cast<float>(tp) / (tp + fp) : 1.0f;
        float current_recall = static_cast<float>(tp) / total_pos;
        
        precision.push_back(current_precision);
        recall.push_back(current_recall);
    }
    
    // 最后一个点
    precision.push_back(static_cast<float>(total_pos) / scores.size());
    recall.push_back(1.0f);
}

inline float chart_visualizer::compute_average_precision(
    const std::vector<float>& precision,
    const std::vector<float>& recall
) {
    if (precision.size() < 2) return 0.0f;
    
    float ap = 0.0f;
    for (size_t i = 1; i < precision.size(); ++i) {
        ap += (recall[i] - recall[i - 1]) * precision[i];
    }
    
    return ap;
}

inline cv::Mat chart_visualizer::draw_confusion_matrix(
    const std::vector<std::vector<int>>& matrix,
    const confusion_matrix_config& config
) {
#ifdef USE_OPENCV
    if (matrix.empty() || matrix[0].empty()) {
        return cv::Mat::zeros(100, 100, CV_8UC3);
    }
    
    int num_classes = static_cast<int>(matrix.size());
    cv::Mat image(config.image_height, config.image_width, CV_8UC3, cv::Scalar{255, 255, 255});
    
    int cell_size = std::min(
        (config.image_width - 2 * config.margin) / num_classes,
        (config.image_height - 2 * config.margin) / num_classes
    );
    
    int grid_width = cell_size * num_classes;
    int grid_height = cell_size * num_classes;
    
    int offset_x = (config.image_width - grid_width) / 2;
    int offset_y = (config.image_height - grid_height) / 2;
    
    // 计算最大值（用于颜色映射）
    int max_val = 0;
    for (const auto& row : matrix) {
        for (int val : row) {
            max_val = std::max(max_val, val);
        }
    }
    if (max_val == 0) max_val = 1;
    
    // 绘制混淆矩阵单元格
    for (int i = 0; i < num_classes; ++i) {
        for (int j = 0; j < num_classes; ++j) {
            int val = matrix[i][j];
            cv::Rect cell(
                offset_x + j * cell_size,
                offset_y + i * cell_size,
                cell_size,
                cell_size
            );
            
            // 颜色映射：从蓝色（低）到红色（高）
            float intensity = static_cast<float>(val) / max_val;
            cv::Scalar color(
                255 * (1.0f - intensity),     // B通道递减
                255 * (1.0f - intensity * 0.5f), // G通道
                255 * (1.0f - intensity)       // R通道递减
            );
            
            cv::rectangle(image, cell, color, cv::FILLED);
            cv::rectangle(image, cell, cv::Scalar{200, 200, 200}, 1);
            
            // 显示数值
            if (config.show_values) {
                std::string text = std::to_string(val);
                if (config.show_percentages && max_val > 0) {
                    text += "\n(" + std::to_string(static_cast<int>(val * 100.0f / max_val)) + "%)";
                }
                
                int baseline = 0;
                cv::Size text_size = cv::getTextSize(
                    "99", cv::FONT_HERSHEY_SIMPLEX, 0.4, 1, &baseline
                );
                
                cv::Point text_pos(
                    cell.x + (cell_size - text_size.width) / 2,
                    cell.y + (cell_size + text_size.height) / 2
                );
                
                // 选择文字颜色（深色背景用白字）
                cv::Scalar text_color = (intensity > 0.5f) ?
                    cv::Scalar{255, 255, 255} : cv::Scalar{30, 30, 30};
                
                cv::putText(image, text, text_pos,
                    cv::FONT_HERSHEY_SIMPLEX, 0.4, text_color, 1, cv::LINE_AA);
            }
        }
    }
    
    // 绘制标签
    for (int i = 0; i < num_classes; ++i) {
        std::string label;
        if (i < static_cast<int>(config.class_names.size())) {
            label = config.class_names[i];
        } else {
            label = std::to_string(i);
        }
        
        // X轴标签（预测类）
        int baseline = 0;
        cv::Size text_size = cv::getTextSize(
            label, cv::FONT_HERSHEY_SIMPLEX, 0.4, 1, &baseline
        );
        
        cv::putText(image, label,
            cv::Point(offset_x + i * cell_size + (cell_size - text_size.width) / 2,
                      offset_y + grid_height + 25),
            cv::FONT_HERSHEY_SIMPLEX, 0.4, cv::Scalar{50, 50, 50}, 1, cv::LINE_AA);
        
        // Y轴标签（真实类）
        cv::putText(image, label,
            cv::Point(offset_x - text_size.width - 10,
                      offset_y + i * cell_size + (cell_size + text_size.height) / 2),
            cv::FONT_HERSHEY_SIMPLEX, 0.4, cv::Scalar{50, 50, 50}, 1, cv::LINE_AA);
    }
    
    // X轴标题
    cv::putText(image, "Predicted",
        cv::Point(offset_x + grid_width / 2 - 40, offset_y + grid_height + 50),
        cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar{50, 50, 50}, 1, cv::LINE_AA);
    
    // Y轴标题
    cv::putText(image, "True",
        cv::Point(10, offset_y + grid_height / 2),
        cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar{50, 50, 50}, 1, cv::LINE_AA);
    
    // 主标题
    int title_width = cv::getTextSize(config.title, cv::FONT_HERSHEY_SIMPLEX, 0.6, 2, nullptr).width;
    cv::putText(image, config.title,
        cv::Point((config.image_width - title_width) / 2, 35),
        cv::FONT_HERSHEY_SIMPLEX, 0.6, cv::Scalar{30, 30, 30}, 2, cv::LINE_AA);
    
    return image;
#else
    (void)matrix;
    (void)config;
    print(MES::_war, "OpenCV not available - cannot draw confusion matrix");
    return cv::Mat();
#endif
}

inline cv::Mat chart_visualizer::draw_roc_curve(
    const std::vector<float>& scores,
    const std::vector<int>& labels,
    const roc_curve_config& config
) {
#ifdef USE_OPENCV
    cv::Mat image(config.image_height, config.image_width, CV_8UC3, cv::Scalar{255, 255, 255});
    
    cv::Rect chart_area(
        config.margin,
        50,
        config.image_width - 2 * config.margin,
        config.image_height - 2 * config.margin - 20
    );
    
    // 计算ROC曲线点
    std::vector<float> fpr, tpr, thresholds;
    compute_roc_points(scores, labels, fpr, tpr, thresholds);
    
    if (fpr.empty()) {
        cv::putText(image, "Insufficient data for ROC curve",
            cv::Point(150, 300), cv::FONT_HERSHEY_SIMPLEX, 0.6,
            cv::Scalar{100, 100, 100}, 1, cv::LINE_AA);
        return image;
    }
    
    // 绘制图表背景
    draw_chart_base(image, chart_area, config.title,
        "False Positive Rate (FPR)",
        "True Positive Rate (TPR)",
        0.0f, 1.0f, 0.0f, 1.0f);
    
    // 绘制对角线（随机分类器）
    draw_diagonal(image, chart_area);
    
    // 绘制ROC曲线
    if (fpr.size() > 1) {
        std::vector<cv::Point> curve_points;
        for (size_t i = 0; i < fpr.size(); ++i) {
            int x = chart_area.x + static_cast<int>(fpr[i] * chart_area.width);
            int y = chart_area.y + chart_area.height - static_cast<int>(tpr[i] * chart_area.height);
            curve_points.push_back(cv::Point(x, y));
        }
        
        // 绘制曲线（多段线）
        for (size_t i = 1; i < curve_points.size(); ++i) {
            cv::line(image, curve_points[i - 1], curve_points[i],
                     cv::Scalar{60, 80, 220}, 2, cv::LINE_AA);
        }
        
        // 绘制数据点
        for (size_t i = 0; i < curve_points.size(); i += std::max(1, static_cast<int>(curve_points.size()) / 20)) {
            cv::circle(image, curve_points[i], 3, cv::Scalar{60, 80, 220}, cv::FILLED, cv::LINE_AA);
        }
    }
    
    // 显示AUC值
    if (config.show_auc) {
        float auc = compute_auc(fpr, tpr);
        std::ostringstream oss;
        oss << "AUC = " << std::fixed << std::setprecision(4) << auc;
        
        draw_value_label(image, oss.str(),
            cv::Point(chart_area.x + 10, chart_area.y + 25),
            cv::Scalar{60, 80, 220});
        
        // 在右上角显示
        int text_width = cv::getTextSize(oss.str(), cv::FONT_HERSHEY_SIMPLEX, 0.5, 1, nullptr).width;
        cv::putText(image, oss.str(),
            cv::Point(chart_area.x + chart_area.width - text_width - 10, chart_area.y + 25),
            cv::FONT_HERSHEY_SIMPLEX, 0.6, cv::Scalar{60, 80, 220}, 2, cv::LINE_AA);
    }
    
    return image;
#else
    (void)scores;
    (void)labels;
    (void)config;
    print(MES::_war, "OpenCV not available - cannot draw ROC curve");
    return cv::Mat();
#endif
}

inline cv::Mat chart_visualizer::draw_pr_curve(
    const std::vector<float>& scores,
    const std::vector<int>& labels,
    const pr_curve_config& config
) {
#ifdef USE_OPENCV
    cv::Mat image(config.image_height, config.image_width, CV_8UC3, cv::Scalar{255, 255, 255});
    
    cv::Rect chart_area(
        config.margin,
        50,
        config.image_width - 2 * config.margin,
        config.image_height - 2 * config.margin - 20
    );
    
    // 计算PR曲线点
    std::vector<float> precision, recall, thresholds;
    compute_pr_points(scores, labels, precision, recall, thresholds);
    
    if (precision.empty()) {
        cv::putText(image, "Insufficient data for PR curve",
            cv::Point(150, 300), cv::FONT_HERSHEY_SIMPLEX, 0.6,
            cv::Scalar{100, 100, 100}, 1, cv::LINE_AA);
        return image;
    }
    
    // 绘制图表背景
    draw_chart_base(image, chart_area, config.title,
        "Recall",
        "Precision",
        0.0f, 1.0f, 0.0f, 1.0f);
    
    // 绘制PR曲线
    if (precision.size() > 1) {
        std::vector<cv::Point> curve_points;
        for (size_t i = 0; i < precision.size(); ++i) {
            int x = chart_area.x + static_cast<int>(recall[i] * chart_area.width);
            int y = chart_area.y + chart_area.height - static_cast<int>(precision[i] * chart_area.height);
            curve_points.push_back(cv::Point(x, y));
        }
        
        // 绘制曲线
        for (size_t i = 1; i < curve_points.size(); ++i) {
            cv::line(image, curve_points[i - 1], curve_points[i],
                     cv::Scalar{60, 200, 60}, 2, cv::LINE_AA);
        }
        
        // 绘制数据点
        for (size_t i = 0; i < curve_points.size(); 
             i += std::max(1, static_cast<int>(curve_points.size()) / 20)) {
            cv::circle(image, curve_points[i], 3, cv::Scalar{60, 200, 60}, cv::FILLED, cv::LINE_AA);
        }
    }
    
    // 显示AP值
    if (config.show_ap) {
        float ap = compute_average_precision(precision, recall);
        std::ostringstream oss;
        oss << "AP = " << std::fixed << std::setprecision(4) << ap;
        
        draw_value_label(image, oss.str(),
            cv::Point(chart_area.x + 10, chart_area.y + 25),
            cv::Scalar{60, 200, 60});
        
        int text_width = cv::getTextSize(oss.str(), cv::FONT_HERSHEY_SIMPLEX, 0.5, 1, nullptr).width;
        cv::putText(image, oss.str(),
            cv::Point(chart_area.x + chart_area.width - text_width - 10, chart_area.y + 25),
            cv::FONT_HERSHEY_SIMPLEX, 0.6, cv::Scalar{60, 200, 60}, 2, cv::LINE_AA);
    }
    
    return image;
#else
    (void)scores;
    (void)labels;
    (void)config;
    print(MES::_war, "OpenCV not available - cannot draw PR curve");
    return cv::Mat();
#endif
}

inline cv::Mat chart_visualizer::draw_multiclass_roc(
    const std::vector<std::vector<float>>& scores,
    const std::vector<int>& labels,
    int num_classes,
    const roc_curve_config& config
) {
#ifdef USE_OPENCV
    cv::Mat image(config.image_height + 50, config.image_width, CV_8UC3, cv::Scalar{255, 255, 255});
    
    cv::Rect chart_area(
        config.margin,
        50,
        config.image_width - 2 * config.margin,
        config.image_height - 2 * config.margin
    );
    
    // 绘制图表背景
    draw_chart_base(image, chart_area, config.title + " (One-vs-Rest)",
        "False Positive Rate (FPR)",
        "True Positive Rate (TPR)",
        0.0f, 1.0f, 0.0f, 1.0f);
    
    // 绘制对角线
    draw_diagonal(image, chart_area);
    
    // 为每个类别绘制ROC曲线
    std::vector<cv::Scalar> colors = {
        {60, 80, 220},   // 蓝
        {60, 200, 60},   // 绿
        {60, 80, 220},   // 红
        {160, 60, 180},  // 紫
        {60, 200, 200},  // 青
        {200, 60, 60},   // 橙
        {60, 60, 200},   // 粉
        {200, 200, 60},  // 黄
        {60, 140, 100},  // 棕
        {140, 60, 200}   // 紫红
    };
    
    float total_auc = 0.0f;
    std::vector<std::string> legend_texts;
    
    for (int c = 0; c < num_classes && c < 10; ++c) {
        // 构建二分类标签（One-vs-Rest）
        std::vector<int> binary_labels(labels.size());
        std::vector<float> class_scores(scores.size());
        
        for (size_t i = 0; i < labels.size(); ++i) {
            binary_labels[i] = (labels[i] == c) ? 1 : 0;
            class_scores[i] = (static_cast<size_t>(c) < scores[i].size()) ? scores[i][c] : 0.0f;
        }
        
        // 计算ROC
        std::vector<float> fpr, tpr, thresholds;
        compute_roc_points(class_scores, binary_labels, fpr, tpr, thresholds);
        
        if (fpr.empty()) continue;
        
        // 绘制曲线
        cv::Scalar color = colors[c % colors.size()];
        for (size_t i = 1; i < fpr.size(); ++i) {
            int x1 = chart_area.x + static_cast<int>(fpr[i - 1] * chart_area.width);
            int y1 = chart_area.y + chart_area.height - static_cast<int>(tpr[i - 1] * chart_area.height);
            int x2 = chart_area.x + static_cast<int>(fpr[i] * chart_area.width);
            int y2 = chart_area.y + chart_area.height - static_cast<int>(tpr[i] * chart_area.height);
            cv::line(image, cv::Point(x1, y1), cv::Point(x2, y2), color, 2, cv::LINE_AA);
        }
        
        float auc = compute_auc(fpr, tpr);
        total_auc += auc;
        
        std::string class_name = (c < static_cast<int>(config.positive_label.size())) ?
            std::string(1, config.positive_label[c]) : std::to_string(c);
        
        std::ostringstream oss;
        oss << "Class " << c << " (AUC = " << std::fixed << std::setprecision(3) << auc << ")";
        legend_texts.push_back(oss.str());
    }
    
    // 绘制图例
    float macro_auc = total_auc / num_classes;
    std::ostringstream macro_oss;
    macro_oss << "Macro AUC = " << std::fixed << std::setprecision(4) << macro_auc;
    cv::putText(image, macro_oss.str(),
        cv::Point(chart_area.x + 10, chart_area.y + 25),
        cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar{30, 30, 30}, 1, cv::LINE_AA);
    
    return image;
#else
    (void)scores;
    (void)labels;
    (void)num_classes;
    (void)config;
    print(MES::_war, "OpenCV not available - cannot draw multiclass ROC");
    return cv::Mat();
#endif
}

inline void chart_visualizer::on_mouse(int event, int x, int y, int flags, void* userdata) {
    auto* state = static_cast<interactive_state*>(userdata);
    state->mouse_pos = cv::Point(x, y);
    
    if (event == cv::EVENT_LBUTTONDOWN) {
        state->mouse_down = true;
        state->drag_start = cv::Point(x, y);
        state->selection_rect = cv::Rect(x, y, 0, 0);
    } else if (event == cv::EVENT_MOUSEMOVE && state->mouse_down) {
        state->selection_rect = cv::Rect(
            std::min(state->drag_start.x, x),
            std::min(state->drag_start.y, y),
            std::abs(x - state->drag_start.x),
            std::abs(y - state->drag_start.y)
        );
        state->has_selection = true;
    } else if (event == cv::EVENT_LBUTTONUP) {
        state->mouse_down = false;
    } else if (event == cv::EVENT_MOUSEWHEEL) {
        int delta = cv::getMouseWheelDelta(flags);
        if (delta > 0) {
            state->scale *= 1.1;
        } else {
            state->scale /= 1.1;
        }
        state->scale = std::max(0.1, std::min(state->scale, 10.0));
    }
}

inline void chart_visualizer::show_interactive(
    const cv::Mat& image,
    const interactive_config& config
) {
#ifdef USE_OPENCV
    std::string window_name = config.window_name;
    cv::namedWindow(window_name, cv::WINDOW_NORMAL | cv::WINDOW_KEEPRATIO);
    
    interactive_state state;
    cv::setMouseCallback(window_name, on_mouse, &state);
    
    cv::Mat display = image.clone();
    cv::imshow(window_name, display);
    
    print(MES::_inf, "Interactive visualization controls:");
    print(MES::_inf, "  - Scroll wheel: Zoom in/out");
    print(MES::_inf, "  - Left click + drag: Region selection");
    print(MES::_inf, "  - Press 's': Save current view");
    print(MES::_inf, "  - Press 'r': Reset view");
    print(MES::_inf, "  - Press ESC: Close window");
    
    while (true) {
        int key = cv::waitKey(30) & 0xFF;
        
        if (key == 27) break;  // ESC
        else if (key == 's' || key == 'S') {
            // 保存当前视图
            std::string filename = "visualization_snapshot_" + 
                std::to_string(std::chrono::system_clock::to_time_t(
                    std::chrono::system_clock::now())) + ".png";
            cv::imwrite(filename, display);
            print(MES::_inf, "Snapshot saved: " + filename);
        } else if (key == 'r' || key == 'R') {
            // 重置视图
            state.scale = 1.0;
            state.offset_x = 0.0;
            state.offset_y = 0.0;
            display = image.clone();
            cv::imshow(window_name, display);
        }
        
        // 更新显示（缩放和拖拽）
        if (state.scale != 1.0 || state.offset_x != 0.0 || state.offset_y != 0.0) {
            cv::Mat transformed;
            cv::Mat transform_matrix = cv::Mat::eye(2, 3, CV_64F);
            transform_matrix.at<double>(0, 0) = state.scale;
            transform_matrix.at<double>(1, 1) = state.scale;
            transform_matrix.at<double>(0, 2) = state.offset_x;
            transform_matrix.at<double>(1, 2) = state.offset_y;
            
            cv::warpAffine(image, transformed, transform_matrix, image.size());
            cv::imshow(window_name, transformed);
        }
        
        // 显示鼠标位置信息
        if (state.has_selection) {
            cv::Mat display_with_rect = display.clone();
            cv::rectangle(display_with_rect, state.selection_rect, cv::Scalar{0, 255, 0}, 2);
            cv::imshow(window_name, display_with_rect);
        }
    }
    
    cv::destroyWindow(window_name);
#else
    (void)image;
    (void)config;
    print(MES::_war, "OpenCV not available - interactive mode disabled");
#endif
}

inline bool chart_visualizer::save_chart(const cv::Mat& image, const std::string& path) {
#ifdef USE_OPENCV
    if (image.empty()) {
        print(MES::_war, "Cannot save empty chart image");
        return false;
    }
    
    // 确保目录存在
    std::filesystem::path file_path(path);
    if (file_path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(file_path.parent_path(), ec);
    }
    
    bool success = cv::imwrite(path, image);
    if (success) {
        print(MES::_inf, "Chart saved to: " + path);
    } else {
        print(MES::_err, "Failed to save chart: " + path);
    }
    return success;
#else
    (void)image;
    (void)path;
    print(MES::_war, "OpenCV not available - cannot save chart");
    return false;
#endif
}

} // namespace api
} // namespace network
} // namespace AI