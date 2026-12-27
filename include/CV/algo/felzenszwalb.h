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


#include <opencv2/core.hpp>
#include <vector>
#include "CV/error.h"
#include "dswy/result.hpp"

namespace CV::algo {

// 边界结构体
struct Edge {
    int a, b;       // 像素索引
    float weight;   // 权重
    Edge(int a, int b, float w) : a(a), b(b), weight(w) {}
    bool operator<(const Edge& e) const { return weight < e.weight; }
};

// Felzenszwalb 图像分割
//
// img       原始图像（CV_8UC3 或 CV_32FC3）
// sigma     高斯模糊参数（默认 0.8）
// k         超参数：100 精细 / 300 中等 / 500 粗略（默认 125）
// min_size  最小区域大小（默认 200）
// colored   true 返回彩色标签图，false 返回整数标签图
DSWY_API dswy::result<cv::Mat, cv_error> felzenszwalb(
    const cv::Mat& img,
    float sigma = 0.8f,
    float k = 125.0f,
    int min_size = 200,
    bool colored = false);

// 从标签图提取各区域的裁剪图
DSWY_API dswy::result<std::vector<cv::Mat>, cv_error> get_mats_from_labels(
    const cv::Mat& image, const cv::Mat& labels);

// 从彩色分割图提取各区域的裁剪图
DSWY_API dswy::result<std::vector<cv::Mat>, cv_error> get_mats_from_colored(
    const cv::Mat& image, const cv::Mat& colored);

// 轻量辅助函数（inline）
inline cv::Vec3f get_pixel(const cv::Mat& smoothed, int y, int x) {
    return smoothed.at<cv::Vec3f>(y, x);
}

inline float color_distance(const cv::Vec3f& c1, const cv::Vec3f& c2) {
    float dr = c1[0] - c2[0];
    float dg = c1[1] - c2[1];
    float db = c1[2] - c2[2];
    return dr * dr + dg * dg + db * db;
}

} // namespace CV::algo
