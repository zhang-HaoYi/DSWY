#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名与 dswy:: 命名空间）
// ==============================================================================


// plot 绘图子模块 —— 纯面向过程的轻量图表绘制
// 基于 OpenCV 绘图原语（Hershey 字体 + LINE_AA），不依赖任何第三方绘图库
// 注意：Hershey 字体无法渲染中文等非 ASCII 字符，遇到时会打印警告并以序号代替

#include <string>
#include <vector>
#include <variant>
#include <opencv2/core.hpp>
#include "CV/error.h"
#include "dswy/result.hpp"

namespace CV::plot {

// 折线图单条序列
struct line_series {
    std::string name;               // 可空；非空则进图例
    std::vector<double> x;          // 空 -> 自动取 0..n-1
    std::vector<double> y;
};

// 折线图（多条 series 叠加同一坐标系）
struct line_chart {
    std::string title, x_label, y_label;   // 全部可空
    std::vector<line_series> series;
};

// 混淆矩阵图（蓝白单色渐变）
struct confusion_matrix_chart {
    std::string title;
    std::vector<std::vector<int>> matrix;  // 行=真实，列=预测
    std::vector<std::string> class_names;  // 空 -> 0..n-1
};

// 数据集标签分布图（柱状图）
struct distribution_chart {
    std::string title, x_label, y_label;
    std::vector<int> labels;               // 类别 id 列表，内部自动统计计数
    std::vector<std::string> class_names;
};

// 绘图通用配置
struct plot_config {
    int width = 800;
    int height = 600;
    int margin = 60;
};

// 单张折线图（多条 series 叠加同一坐标系）
DSWY_API dswy::result<cv::Mat, cv_error> draw_line_chart(
    const line_chart& chart, const plot_config& config = {});

// 单张混淆矩阵
DSWY_API dswy::result<cv::Mat, cv_error> draw_confusion_matrix(
    const confusion_matrix_chart& chart, const plot_config& config = {});

// 单张数据集标签分布（柱状图）
DSWY_API dswy::result<cv::Mat, cv_error> draw_dataset_distribution(
    const distribution_chart& chart, const plot_config& config = {});

// 多图拼版：任意混合三种图表按网格排入一张图；cols<=0 时自动取 ceil(sqrt(n))
DSWY_API dswy::result<cv::Mat, cv_error> draw_charts(
    const std::vector<std::variant<line_chart, confusion_matrix_chart, distribution_chart>>& charts,
    int cols = 0,
    const plot_config& config = {});

} // namespace CV::plot
