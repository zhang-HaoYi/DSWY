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
#include "hash_types.h"
#include "../../thread/pool.hpp"

namespace CV::hash {

    DSWY_API hash_value average_hash(const cv::Mat& image);
    DSWY_API hash_value difference_hash(const cv::Mat& image);
    DSWY_API hash_value perceptual_hash(const cv::Mat& image);
    DSWY_API hash_value color_hist_hash(const cv::Mat& image);
    DSWY_API CombinedHash compute_all(const cv::Mat& image);

} // namespace CV::hash
