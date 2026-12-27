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


#define _USE_MATH_DEFINES
#include <cmath>
#include <opencv2/opencv.hpp>
#include "dswy/result.hpp"
#include "CV/error.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

namespace CV::scaling {

// Lanczos 插值核心函数（轻量纯函数，保留 inline）
inline float lanczos_kernel(float x, int window) {
    if (x == 0.0f) return 1.0f;
    if (std::abs(x) >= static_cast<float>(window)) return 0.0f;

    float pi_x = M_PI * x;
    float sin_pi_x = std::sin(pi_x);
    float sin_pi_x_w = std::sin(pi_x / window);

    return (window * sin_pi_x * sin_pi_x_w) / (pi_x * pi_x);
}

// Lanczos 上采样
DSWY_API dswy::result<cv::Mat, cv_error> lanczos(
    const cv::Mat& src, int dst_width, int dst_height, int window = 3);

// 亮度保持
DSWY_API dswy::result<cv::Mat, cv_error> preserve_luminance(
    const cv::Mat& src, const cv::Mat& dst);

} // namespace CV::scaling
