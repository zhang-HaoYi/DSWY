#pragma once

#define _USE_MATH_DEFINES
#include <cmath>
#include <opencv2/opencv.hpp>
#include "mylib/result.hpp"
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
mylib::result<cv::Mat, cv_error> lanczos(
    const cv::Mat& src, int dst_width, int dst_height, int window = 3);

// 亮度保持
mylib::result<cv::Mat, cv_error> preserve_luminance(
    const cv::Mat& src, const cv::Mat& dst);

} // namespace CV::scaling
