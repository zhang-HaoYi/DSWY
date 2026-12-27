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


#include <opencv2/opencv.hpp>
#include "dswy/result.hpp"
#include "CV/error.h"

namespace CV::scaling {

// CAS (Contrast Adaptive Sharpening) 锐化
DSWY_API dswy::result<cv::Mat, cv_error> cas_sharpen(
    const cv::Mat& img, float sharpness = 0.0f, float contrast = 0.0f);

} // namespace CV::scaling
