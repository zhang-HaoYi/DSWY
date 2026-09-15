#pragma once

#include <opencv2/opencv.hpp>
#include "hash_types.h"
#include "../../thread/pool.hpp"

namespace CV::hash {

    hash_value average_hash(const cv::Mat& image);
    hash_value difference_hash(const cv::Mat& image);
    hash_value perceptual_hash(const cv::Mat& image);
    hash_value color_hist_hash(const cv::Mat& image);
    CombinedHash compute_all(const cv::Mat& image);

} // namespace CV::hash
