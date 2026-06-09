// training_visualizer.h - 训练可视化模块（OpenCV增强版）
// 使用 OpenCV 绘制训练曲线，包含损失曲线、准确率曲线、学习率曲线
//
// 功能：
// - 绘制训练损失曲线、准确率曲线、学习率曲线
// - 实时动态更新绘图窗口
// - 支持保存为图片文件（PNG/JPG）
// - 可配置图像尺寸、颜色、边距等参数
//
// 注意：无OpenCV时降级为CSV输出

#pragma once

#include "training_types.h"
#include "message/print.hpp"
#include <string>
#include <vector>
#include <memory>
#include <cmath>
#include <sstream>
#include <iomanip>
#include <fstream>
#include <algorithm>

// OpenCV 条件编译
#ifdef USE_OPENCV
#include <opencv2/opencv.hpp>
#endif

namespace AI {
namespace network {
namespace api {

// 可视化图表类型
enum class chart_type {
    LOSS_CURVE,         // 损失曲线
    ACCURACY_CURVE,     // 准确率曲线
    LR_CURVE,           // 学习率曲线
    ALL                 // 所有曲线
};

#ifdef USE_OPENCV
// 可视化主题（OpenCV版本）
struct visualizer_theme {
    cv::Scalar bg_color{245, 245, 245};             // 背景色（BGR）
    cv::Scalar text_color{50, 50, 50};              // 文字颜色
    cv::Scalar grid_color{200, 200, 200};            // 网格线颜色
    cv::Scalar train_loss_color{60, 80, 220};        // 训练损失曲线颜色（蓝）
    cv::Scalar val_loss_color{60, 200, 60};          // 验证损失曲线颜色（绿）
    cv::Scalar train_acc_color{220, 80, 60};         // 训练准确率曲线颜色（红）
    cv::Scalar val_acc_color{220, 200, 60};          // 验证准确率曲线颜色（橙）
    cv::Scalar lr_color{160, 60, 180};               // 学习率曲线颜色（紫）
    int font_face = cv::FONT_HERSHEY_SIMPLEX;
    double font_scale = 0.45;
    int thickness = 1;
    int curve_thickness = 2;
    int grid_line_width = 1;
    int margin_left = 70;
    int margin_right = 30;
    int margin_top = 50;
    int margin_bottom = 50;
    int title_height = 40;
};
#else
// 可视化主题（无OpenCV版本 - 占位）
struct visualizer_theme {
    int margin_left = 70;
    int margin_right = 30;
    int margin_top = 50;
    int margin_bottom = 50;
    int title_height = 40;
};
#endif

// 可视化图表配置（单图配置）
struct chart_config {
    int width = 600;
    int height = 250;
    std::string title;
    std::string x_label = "Epoch";
    std::string y_label;
    float y_min = 0.0f;
    float y_max = 1.0f;
    bool auto_scale_y = true;
    bool show_grid = true;
    bool show_legend = true;
    bool smooth_curve = false;
    int smooth_window = 5;
};

// 训练可视化器配置
struct visualizer_config {
    int image_width = 1400;
    int image_height = 900;
    int margin = 50;
    int chart_height = 250;
    int text_height = 30;
    std::string output_dir = "./";
    bool save_to_file = true;
    bool show_window = false;           // 是否显示实时窗口
    int window_display_ms = 100;        // 窗口刷新间隔（毫秒）
    std::string image_format = "png";   // 图片格式
    visualizer_theme theme;             // 主题配置
    chart_config loss_chart_config;     // 损失图配置
    chart_config acc_chart_config;      // 准确率图配置
    chart_config lr_chart_config;       // 学习率图配置

    visualizer_config() {
        loss_chart_config.title = "Loss Curve";
        loss_chart_config.y_label = "Loss";
        loss_chart_config.y_min = 0.0f;
        loss_chart_config.y_max = 2.0f;
        loss_chart_config.auto_scale_y = true;

        acc_chart_config.title = "Accuracy Curve";
        acc_chart_config.y_label = "Accuracy";
        acc_chart_config.y_min = 0.0f;
        acc_chart_config.y_max = 1.0f;
        acc_chart_config.auto_scale_y = true;

        lr_chart_config.title = "Learning Rate";
        lr_chart_config.y_label = "LR";
        lr_chart_config.y_min = 0.0f;
        lr_chart_config.y_max = 0.01f;
        lr_chart_config.auto_scale_y = true;
    }
};

// 训练可视化器
class training_visualizer {
public:
    explicit training_visualizer(const visualizer_config& config = visualizer_config())
        : config_(config) {
#ifdef USE_OPENCV
        plot_image_ = cv::Mat(
            config_.image_height,
            config_.image_width,
            CV_8UC3,
            config_.theme.bg_color
        );
        needs_redraw_ = true;
#endif
    }

    // 生成训练汇总图（主接口）
    bool generate_training_summary(
        const training_history& history,
        const training_config& train_config,
        const std::string& model_name = "Model",
        const std::string& output_path = ""
    );

    // 实时更新可视化（训练过程中调用）
    bool update_live(
        const training_history& history,
        int current_epoch,
        int total_epochs
    );

#ifdef USE_OPENCV
    // 绘制单个曲线图
    cv::Mat draw_curve_chart(
        const std::vector<float>& data,
        const std::vector<float>& val_data,
        const chart_config& cfg,
        const cv::Scalar& color,
        const cv::Scalar& val_color
    );

    // 获取当前图像
    cv::Mat get_image() const { return plot_image_; }
#endif

    // 保存为图片
    bool save_image(const std::string& path = "");

    // 设置配置
    void set_config(const visualizer_config& config) {
        config_ = config;
#ifdef USE_OPENCV
        needs_redraw_ = true;
#endif
    }

    // 平滑曲线（移动平均）
    std::vector<float> smooth_curve(
        const std::vector<float>& data,
        int window = 5
    );

    // 自动调整Y轴范围
    std::pair<float, float> auto_scale_y(
        const std::vector<float>& data,
        const std::vector<float>& val_data,
        float margin_factor = 0.1f
    );

private:
    visualizer_config config_;
#ifdef USE_OPENCV
    cv::Mat plot_image_;
#endif
    bool needs_redraw_ = true;
    int last_epoch_count_ = 0;

#ifdef USE_OPENCV
    // 绘制图表背景
    void draw_chart_background(
        cv::Mat& image,
        const cv::Rect& chart_area,
        const chart_config& cfg
    );

    // 绘制数据曲线
    void draw_data_curve(
        cv::Mat& image,
        const std::vector<float>& data,
        const cv::Rect& chart_area,
        const cv::Scalar& color,
        const chart_config& cfg,
        const std::string& label = ""
    );

    // 绘制图例
    void draw_legend(
        cv::Mat& image,
        const cv::Rect& chart_area,
        const std::vector<std::pair<std::string, cv::Scalar>>& legend_items
    );

    // 绘制标题
    void draw_title(
        cv::Mat& image,
        const std::string& title,
        const cv::Rect& chart_area
    );

    // 绘制训练参数面板
    void draw_param_panel(
        cv::Mat& image,
        const training_config& config,
        const training_history& history,
        int y_offset
    );

    // 在图像上绘制带背景的文字
    void draw_text_with_bg(
        cv::Mat& image,
        const std::string& text,
        cv::Point pos,
        const cv::Scalar& text_color,
        const cv::Scalar& bg_color,
        double font_scale = 0.45,
        int thickness = 1
    );
#endif

    // 格式化为时间字符串
    std::string format_time(float seconds);
};

// ========== 实现 ==========

inline std::vector<float> training_visualizer::smooth_curve(
    const std::vector<float>& data,
    int window
) {
    if (data.empty() || window <= 1) return data;
    
    std::vector<float> smoothed(data.size());
    int half_window = window / 2;
    
    for (size_t i = 0; i < data.size(); ++i) {
        int start = std::max(0, static_cast<int>(i) - half_window);
        int end = std::min(static_cast<int>(data.size()) - 1, static_cast<int>(i) + half_window);
        
        float sum = 0.0f;
        int count = 0;
        for (int j = start; j <= end; ++j) {
            sum += data[j];
            ++count;
        }
        smoothed[i] = sum / count;
    }
    
    return smoothed;
}

inline std::pair<float, float> training_visualizer::auto_scale_y(
    const std::vector<float>& data,
    const std::vector<float>& val_data,
    float margin_factor
) {
    if (data.empty() && val_data.empty()) {
        return {0.0f, 1.0f};
    }
    
    float y_min = std::numeric_limits<float>::max();
    float y_max = std::numeric_limits<float>::lowest();
    
    for (float v : data) {
        if (std::isfinite(v)) {
            y_min = std::min(y_min, v);
            y_max = std::max(y_max, v);
        }
    }
    for (float v : val_data) {
        if (std::isfinite(v)) {
            y_min = std::min(y_min, v);
            y_max = std::max(y_max, v);
        }
    }
    
    if (y_min >= y_max) {
        y_min = 0.0f;
        y_max = 1.0f;
    }
    
    float margin = (y_max - y_min) * margin_factor;
    if (margin < 1e-6f) margin = 0.1f;
    
    y_min = std::max(0.0f, y_min - margin);
    y_max = y_max + margin;
    
    return {y_min, y_max};
}

#ifdef USE_OPENCV
inline void training_visualizer::draw_chart_background(
    cv::Mat& image,
    const cv::Rect& chart_area,
    const chart_config& cfg
) {
    auto& theme = config_.theme;
    
    // 填充图表区域背景
    cv::rectangle(image, chart_area, cv::Scalar{255, 255, 255}, cv::FILLED);
    
    if (!cfg.show_grid) return;
    
    // 绘制网格线
    int num_grid_lines = 8;
    for (int i = 0; i <= num_grid_lines; ++i) {
        int y = chart_area.y + chart_area.height * i / num_grid_lines;
        cv::line(
            image,
            cv::Point(chart_area.x, y),
            cv::Point(chart_area.x + chart_area.width, y),
            theme.grid_color,
            theme.grid_line_width
        );
    }
    
    for (int i = 0; i <= 10; ++i) {
        int x = chart_area.x + chart_area.width * i / 10;
        cv::line(
            image,
            cv::Point(x, chart_area.y),
            cv::Point(x, chart_area.y + chart_area.height),
            theme.grid_color,
            theme.grid_line_width
        );
    }
}

inline void training_visualizer::draw_data_curve(
    cv::Mat& image,
    const std::vector<float>& data,
    const cv::Rect& chart_area,
    const cv::Scalar& color,
    const chart_config& cfg,
    const std::string& label
) {
    if (data.empty()) return;
    
    auto& theme = config_.theme;
    float y_min = cfg.y_min;
    float y_max = cfg.y_max;
    
    // 使用平滑后的数据
    std::vector<float> plot_data = data;
    if (cfg.smooth_curve) {
        plot_data = smooth_curve(data, cfg.smooth_window);
    }
    
    // 绘制曲线
    for (size_t i = 1; i < plot_data.size(); ++i) {
        float x1 = chart_area.x + (i - 1) * chart_area.width / std::max(1, static_cast<int>(plot_data.size()) - 1);
        float y1 = chart_area.y + chart_area.height * (1.0f - (plot_data[i - 1] - y_min) / std::max(y_max - y_min, 1e-6f));
        float x2 = chart_area.x + i * chart_area.width / std::max(1, static_cast<int>(plot_data.size()) - 1);
        float y2 = chart_area.y + chart_area.height * (1.0f - (plot_data[i] - y_min) / std::max(y_max - y_min, 1e-6f));
        
        // 裁剪到图表区域
        y1 = std::max(static_cast<float>(chart_area.y), std::min(y1, static_cast<float>(chart_area.y + chart_area.height)));
        y2 = std::max(static_cast<float>(chart_area.y), std::min(y2, static_cast<float>(chart_area.y + chart_area.height)));
        
        cv::line(
            image,
            cv::Point(static_cast<int>(x1), static_cast<int>(y1)),
            cv::Point(static_cast<int>(x2), static_cast<int>(y2)),
            color,
            theme.curve_thickness,
            cv::LINE_AA
        );
    }
    
    // 在数据点画小圆点
    for (size_t i = 0; i < plot_data.size(); ++i) {
        float x = chart_area.x + i * chart_area.width / std::max(1, static_cast<int>(plot_data.size()) - 1);
        float y = chart_area.y + chart_area.height * (1.0f - (plot_data[i] - y_min) / std::max(y_max - y_min, 1e-6f));
        y = std::max(static_cast<float>(chart_area.y), std::min(y, static_cast<float>(chart_area.y + chart_area.height)));
        
        cv::circle(
            image,
            cv::Point(static_cast<int>(x), static_cast<int>(y)),
            2,
            color,
            cv::FILLED,
            cv::LINE_AA
        );
    }
    
    // 在曲线末端绘制标签
    if (!label.empty() && !plot_data.empty()) {
        size_t last_idx = plot_data.size() - 1;
        float lx = chart_area.x + last_idx * chart_area.width / std::max(1, static_cast<int>(plot_data.size()) - 1);
        float ly = chart_area.y + chart_area.height * (1.0f - (plot_data[last_idx] - y_min) / std::max(y_max - y_min, 1e-6f));
        ly = std::max(static_cast<float>(chart_area.y), std::min(ly, static_cast<float>(chart_area.y + chart_area.height)));
        
        std::string label_text = label + " = " + std::to_string(plot_data.back()).substr(0, 6);
        draw_text_with_bg(
            image,
            label_text,
            cv::Point(static_cast<int>(lx) + 5, static_cast<int>(ly) - 5),
            color,
            cv::Scalar{255, 255, 255}
        );
    }
}

inline void training_visualizer::draw_legend(
    cv::Mat& image,
    const cv::Rect& chart_area,
    const std::vector<std::pair<std::string, cv::Scalar>>& legend_items
) {
    auto& theme = config_.theme;
    
    int legend_x = chart_area.x + chart_area.width - 180;
    int legend_y = chart_area.y + 5;
    int item_height = 20;
    
    // 计算图例区域大小
    int legend_width = 175;
    int legend_height = static_cast<int>(legend_items.size()) * item_height + 10;
    
    // 绘制图例背景
    cv::rectangle(
        image,
        cv::Rect(legend_x, legend_y, legend_width, legend_height),
        cv::Scalar{255, 255, 255},
        cv::FILLED
    );
    cv::rectangle(
        image,
        cv::Rect(legend_x, legend_y, legend_width, legend_height),
        cv::Scalar{180, 180, 180},
        1
    );
    
    // 绘制图例项
    for (size_t i = 0; i < legend_items.size(); ++i) {
        int y = legend_y + 10 + static_cast<int>(i) * item_height;
        
        // 颜色标记线
        cv::line(
            image,
            cv::Point(legend_x + 5, y + 7),
            cv::Point(legend_x + 30, y + 7),
            legend_items[i].second,
            3,
            cv::LINE_AA
        );
        
        // 文字
        cv::putText(
            image,
            legend_items[i].first,
            cv::Point(legend_x + 35, y + 10),
            theme.font_face,
            theme.font_scale,
            theme.text_color,
            theme.thickness,
            cv::LINE_AA
        );
    }
}

inline void training_visualizer::draw_title(
    cv::Mat& image,
    const std::string& title,
    const cv::Rect& chart_area
) {
    auto& theme = config_.theme;
    
    int text_width = cv::getTextSize(
        title, theme.font_face, 0.6, 2, nullptr
    ).width;
    
    cv::putText(
        image,
        title,
        cv::Point(
            chart_area.x + (chart_area.width - text_width) / 2,
            chart_area.y - 10
        ),
        theme.font_face,
        0.6,
        theme.text_color,
        2,
        cv::LINE_AA
    );
}

inline void training_visualizer::draw_text_with_bg(
    cv::Mat& image,
    const std::string& text,
    cv::Point pos,
    const cv::Scalar& text_color,
    const cv::Scalar& bg_color,
    double font_scale,
    int thickness
) {
    auto& theme = config_.theme;
    int baseline = 0;
    cv::Size text_size = cv::getTextSize(
        text, theme.font_face, font_scale, thickness, &baseline
    );
    
    // 背景矩形
    cv::rectangle(
        image,
        cv::Rect(
            pos.x, pos.y - text_size.height,
            text_size.width + 4, text_size.height + 4
        ),
        bg_color,
        cv::FILLED
    );
    
    // 文字
    cv::putText(
        image,
        text,
        cv::Point(pos.x + 2, pos.y),
        theme.font_face,
        font_scale,
        text_color,
        thickness,
        cv::LINE_AA
    );
}
#endif

inline std::string training_visualizer::format_time(float seconds) {
    int hrs = static_cast<int>(seconds) / 3600;
    int mins = (static_cast<int>(seconds) % 3600) / 60;
    int secs = static_cast<int>(seconds) % 60;
    
    std::ostringstream oss;
    if (hrs > 0) {
        oss << hrs << "h " << mins << "m " << secs << "s";
    } else if (mins > 0) {
        oss << mins << "m " << secs << "s";
    } else {
        oss << secs << "s";
    }
    return oss.str();
}

#ifdef USE_OPENCV
inline void training_visualizer::draw_param_panel(
    cv::Mat& image,
    const training_config& config,
    const training_history& history,
    int y_offset
) {
    auto& theme = config_.theme;
    int x = config_.theme.margin_left;
    int y = y_offset;
    int line_height = 20;
    
    // 训练参数面板
    std::vector<std::string> param_lines;
    param_lines.push_back("Training Parameters:");
    param_lines.push_back("  Epochs: " + std::to_string(config.epochs));
    param_lines.push_back("  Batch Size: " + std::to_string(config.batch_size));
    param_lines.push_back("  Initial LR: " + std::to_string(config.learning_rate));
    param_lines.push_back("  Optimizer: " + std::to_string(static_cast<int>(config.optimizer)));
    
    if (!history.epoch_times.empty()) {
        float total_time = 0.0f;
        for (float t : history.epoch_times) total_time += t;
        param_lines.push_back("  Total Time: " + format_time(total_time));
        
        float avg_time = total_time / history.epoch_times.size();
        param_lines.push_back("  Avg Epoch Time: " + format_time(avg_time));
    }
    
    if (!history.train_loss.empty()) {
        param_lines.push_back("  Final Loss: " + std::to_string(history.train_loss.back()).substr(0, 7));
    }
    if (!history.train_accuracy.empty()) {
        param_lines.push_back("  Final Acc: " + std::to_string(history.train_accuracy.back()).substr(0, 7));
    }
    
    // 绘制性能分析面板
    int panel_x = config_.image_width - config_.theme.margin_right - 250;
    std::vector<std::string> perf_lines;
    perf_lines.push_back("Performance Analysis:");
    
    if (history.train_loss.size() >= 2) {
        float loss_improvement = history.train_loss[0] - history.train_loss.back();
        perf_lines.push_back("  Loss Reduction: " + std::to_string(loss_improvement).substr(0, 7));
        perf_lines.push_back("  Improvement: " + 
            std::to_string(loss_improvement / std::max(history.train_loss[0], 1e-6f) * 100.0f).substr(0, 5) + "%");
    }
    
    // 判断是否过拟合
    if (!history.val_loss.empty() && !history.train_loss.empty()) {
        float gap = history.val_loss.back() - history.train_loss.back();
        if (gap > 0.1f) {
            perf_lines.push_back("  Warning: Possible Overfitting");
            perf_lines.push_back("  Val-Train Gap: " + std::to_string(gap).substr(0, 6));
        } else {
            perf_lines.push_back("  Fit Status: Normal");
        }
    }
    
    // 绘制两个面板
    for (size_t i = 0; i < param_lines.size(); ++i) {
        draw_text_with_bg(
            image,
            param_lines[i],
            cv::Point(x, y + static_cast<int>(i) * line_height),
            theme.text_color,
            theme.bg_color,
            0.4,
            1
        );
    }
    
    for (size_t i = 0; i < perf_lines.size(); ++i) {
        draw_text_with_bg(
            image,
            perf_lines[i],
            cv::Point(panel_x, y + static_cast<int>(i) * line_height),
            theme.text_color,
            theme.bg_color,
            0.4,
            1
        );
    }
}

inline cv::Mat training_visualizer::draw_curve_chart(
    const std::vector<float>& data,
    const std::vector<float>& val_data,
    const chart_config& cfg,
    const cv::Scalar& color,
    const cv::Scalar& val_color
) {
    cv::Mat chart(cfg.height, cfg.width, CV_8UC3, config_.theme.bg_color);
    
    // 计算图表区域（预留边距用于坐标轴标签）
    cv::Rect chart_area(
        config_.theme.margin_left,
        config_.theme.margin_top,
        cfg.width - config_.theme.margin_left - 30,
        cfg.height - config_.theme.margin_top - config_.theme.margin_bottom
    );
    
    // 绘制背景和网格
    draw_chart_background(chart, chart_area, cfg);
    
    // 自动调整Y轴范围
    float y_min = cfg.y_min;
    float y_max = cfg.y_max;
    if (cfg.auto_scale_y) {
        auto [new_min, new_max] = auto_scale_y(data, val_data);
        y_min = new_min;
        y_max = new_max;
    }
    
    // 创建带Y轴范围的临时配置
    chart_config adjusted_cfg = cfg;
    adjusted_cfg.y_min = y_min;
    adjusted_cfg.y_max = y_max;
    
    // 绘制数据曲线
    if (!data.empty()) {
        draw_data_curve(chart, data, chart_area, color, adjusted_cfg, "Train");
    }
    if (!val_data.empty()) {
        draw_data_curve(chart, val_data, chart_area, val_color, adjusted_cfg, "Val");
    }
    
    // 绘制标题
    draw_title(chart, cfg.title, chart_area);
    
    // 绘制图例
    std::vector<std::pair<std::string, cv::Scalar>> legend_items;
    if (!data.empty()) legend_items.emplace_back("Train", color);
    if (!val_data.empty()) legend_items.emplace_back("Validation", val_color);
    if (!legend_items.empty()) {
        draw_legend(chart, chart_area, legend_items);
    }
    
    // 绘制Y轴标签
    cv::putText(
        chart,
        cfg.y_label,
        cv::Point(10, 30),
        config_.theme.font_face,
        0.4,
        config_.theme.text_color,
        1,
        cv::LINE_AA
    );
    
    // 绘制Y轴刻度
    for (int i = 0; i <= 5; ++i) {
        float val = y_min + (y_max - y_min) * i / 5.0f;
        int y = chart_area.y + chart_area.height - chart_area.height * i / 5;
        
        std::ostringstream oss;
        oss << std::fixed << std::setprecision(3) << val;
        
        cv::putText(
            chart,
            oss.str(),
            cv::Point(chart_area.x - 55, y + 4),
            config_.theme.font_face,
            0.35,
            config_.theme.text_color,
            1,
            cv::LINE_AA
        );
    }
    
    // 绘制X轴标签
    int num_x_labels = std::min(10, std::max(2, static_cast<int>(data.size())));
    if (data.size() > 1) {
        for (int i = 0; i < num_x_labels; ++i) {
            int epoch = i * (static_cast<int>(data.size()) - 1) / (num_x_labels - 1);
            int x = chart_area.x + epoch * chart_area.width / std::max(1, static_cast<int>(data.size()) - 1);
            
            cv::putText(
                chart,
                std::to_string(epoch + 1),
                cv::Point(x - 8, chart_area.y + chart_area.height + 20),
                config_.theme.font_face,
                0.35,
                config_.theme.text_color,
                1,
                cv::LINE_AA
            );
        }
    }
    
    return chart;
}
#endif

inline bool training_visualizer::update_live(
    const training_history& history,
    int current_epoch,
    int total_epochs
) {
#ifdef USE_OPENCV
    if (!config_.show_window) return false;
    
    // 避免重复绘制相同数据
    size_t total_points = history.train_loss.size() + history.train_accuracy.size() + history.learning_rates.size();
    if (total_points == static_cast<size_t>(last_epoch_count_) && last_epoch_count_ > 0) {
        return true; // 无新数据，跳过
    }
    last_epoch_count_ = static_cast<int>(total_points);
    
    generate_training_summary(history, training_config{}, "Live Training");
    return true;
#else
    (void)history;
    (void)current_epoch;
    (void)total_epochs;
    return false;
#endif
}

inline bool training_visualizer::generate_training_summary(
    const training_history& history,
    const training_config& train_config,
    const std::string& model_name,
    const std::string& output_path
) {
#ifdef USE_OPENCV
    // 创建主画布
    plot_image_ = cv::Mat(
        config_.image_height,
        config_.image_width,
        CV_8UC3,
        config_.theme.bg_color
    );
    
    // 计算每个图表的可用宽度
    int chart_width = config_.image_width - config_.theme.margin_left - config_.theme.margin_right;
    
    // 配置各图表
    chart_config loss_cfg = config_.loss_chart_config;
    loss_cfg.width = chart_width;
    loss_cfg.height = config_.chart_height;
    
    chart_config acc_cfg = config_.acc_chart_config;
    acc_cfg.width = chart_width;
    acc_cfg.height = config_.chart_height;
    
    chart_config lr_cfg = config_.lr_chart_config;
    lr_cfg.width = chart_width;
    lr_cfg.height = config_.chart_height;
    
    // 自动调整Y轴范围
    if (loss_cfg.auto_scale_y && !history.train_loss.empty()) {
        auto [y_min, y_max] = auto_scale_y(history.train_loss, history.val_loss);
        loss_cfg.y_min = y_min;
        loss_cfg.y_max = y_max;
    }
    
    if (acc_cfg.auto_scale_y && !history.train_accuracy.empty()) {
        auto [y_min, y_max] = auto_scale_y(history.train_accuracy, history.val_accuracy);
        // 确保准确率范围合理（0~1）
        acc_cfg.y_min = std::max(0.0f, y_min - 0.05f);
        acc_cfg.y_max = std::min(1.0f, y_max + 0.05f);
    }
    
    if (lr_cfg.auto_scale_y && !history.learning_rates.empty()) {
        auto [y_min, y_max] = auto_scale_y(history.learning_rates, {});
        lr_cfg.y_min = std::max(0.0f, y_min * 0.9f);
        lr_cfg.y_max = y_max * 1.1f;
    }
    
    // 绘制损失曲线
    int y_offset = config_.theme.margin_top;
    cv::Mat loss_chart = draw_curve_chart(
        history.train_loss,
        history.val_loss,
        loss_cfg,
        config_.theme.train_loss_color,
        config_.theme.val_loss_color
    );
    loss_chart.copyTo(plot_image_(cv::Rect(0, y_offset, loss_chart.cols, loss_chart.rows)));
    
    // 绘制准确率曲线
    y_offset += config_.chart_height + 10;
    cv::Mat acc_chart = draw_curve_chart(
        history.train_accuracy,
        history.val_accuracy,
        acc_cfg,
        config_.theme.train_acc_color,
        config_.theme.val_acc_color
    );
    acc_chart.copyTo(plot_image_(cv::Rect(0, y_offset, acc_chart.cols, acc_chart.rows)));
    
    // 绘制学习率曲线
    y_offset += config_.chart_height + 10;
    cv::Mat lr_chart = draw_curve_chart(
        history.learning_rates,
        {},
        lr_cfg,
        config_.theme.lr_color,
        config_.theme.lr_color
    );
    lr_chart.copyTo(plot_image_(cv::Rect(0, y_offset, lr_chart.cols, lr_chart.rows)));
    
    // 绘制参数面板
    y_offset += config_.chart_height + 15;
    draw_param_panel(plot_image_, train_config, history, y_offset);
    
    // 绘制主标题
    std::string main_title = model_name + " - Training Summary";
    int title_width = cv::getTextSize(main_title, config_.theme.font_face, 0.7, 2, nullptr).width;
    cv::putText(
        plot_image_,
        main_title,
        cv::Point(
            (config_.image_width - title_width) / 2,
            30
        ),
        config_.theme.font_face,
        0.7,
        config_.theme.text_color,
        2,
        cv::LINE_AA
    );
    
    // 保存图片
    if (config_.save_to_file) {
        std::string save_path = output_path;
        if (save_path.empty()) {
            save_path = config_.output_dir + "/" + model_name + "_training_summary." + config_.image_format;
        }
        save_image(save_path);
    }
    
    // 显示窗口
    if (config_.show_window) {
        cv::imshow("Training Monitor - " + model_name, plot_image_);
        cv::waitKey(config_.window_display_ms);
    }
    
    return true;
#else
    // 无OpenCV时的降级处理
    (void)train_config;
    (void)model_name;
    (void)output_path;
    
    print(MES::_inf, "Training completed - " + std::to_string(history.train_loss.size()) + " epochs");
    if (!history.train_loss.empty()) {
        print(MES::_inf, "Final loss: " + std::to_string(history.train_loss.back()));
        print(MES::_inf, "Final accuracy: " + std::to_string(history.train_accuracy.back()));
    }
    if (!history.val_loss.empty()) {
        print(MES::_inf, "Final val_loss: " + std::to_string(history.val_loss.back()));
        print(MES::_inf, "Final val_accuracy: " + std::to_string(history.val_accuracy.back()));
    }
    
    // 保存CSV格式的训练历史
    std::string csv_path = config_.output_dir + "/" + model_name + "_history.csv";
    std::ofstream csv_file(csv_path);
    if (csv_file.is_open()) {
        csv_file << history.to_csv();
        csv_file.close();
        print(MES::_inf, "Training history saved to: " + csv_path);
    }
    
    return true;
#endif
}

inline bool training_visualizer::save_image(const std::string& path) {
#ifdef USE_OPENCV
    if (plot_image_.empty()) {
        print(MES::_war, "No image to save");
        return false;
    }
    
    // 确保目录存在
    std::filesystem::path img_path(path);
    if (img_path.has_parent_path()) {
        std::filesystem::create_directories(img_path.parent_path());
    }
    
    bool success = cv::imwrite(path, plot_image_);
    if (success) {
        print(MES::_inf, "Visualization saved to: " + path);
    } else {
        print(MES::_err, "Failed to save visualization to: " + path);
    }
    return success;
#else
    (void)path;
    print(MES::_war, "OpenCV not available - cannot save image");
    return false;
#endif
}

} // namespace api
} // namespace network
} // namespace AI
