#pragma once

#include <opencv2/opencv.hpp>
#include "mylib/result.hpp"
#include "CV/error.h"

namespace CV::scaling {

// CAS (Contrast Adaptive Sharpening) 锐化
mylib::result<cv::Mat, cv_error> cas_sharpen(
    const cv::Mat& img, float sharpness = 0.0f, float contrast = 0.0f);

} // namespace CV::scaling
