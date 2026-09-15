#pragma once

#include <opencv2/core.hpp>
#include <vector>
#include "CV/error.h"
#include "mylib/result.hpp"

namespace CV::algo {

struct OrbConfig {
    int n_features = 500;
    float scale_factor = 1.2f;
    int n_levels = 8;
    int edge_threshold = 31;
    int first_level = 0;
    int wta_k = 2;
    int patch_size = 31;
    int fast_threshold = 20;
    float nms_threshold = 4.0f;  // NMS 距离阈值（像素），<=0 禁用 NMS
};

struct OrbResult {
    std::vector<cv::KeyPoint> key_points;
    cv::Mat descriptors;
    int detected_count = 0;
};

// 提取 ORB 特征 + 描述子
mylib::result<OrbResult, cv_error> orb_detect_and_compute(
    const cv::Mat& image,
    const OrbConfig& cfg = {});

// 仅检测关键点（不计算描述子）
mylib::result<std::vector<cv::KeyPoint>, cv_error> orb_detect(
    const cv::Mat& image,
    const OrbConfig& cfg = {});

// 匹配两组描述子（BFMatcher，Hamming 距离，交叉检查）
mylib::result<std::vector<cv::DMatch>, cv_error> orb_match(
    const cv::Mat& desc1,
    const cv::Mat& desc2);

// 良好匹配筛选（Lowe's ratio test）
mylib::result<std::vector<cv::DMatch>, cv_error> orb_match_good(
    const cv::Mat& desc1,
    const cv::Mat& desc2,
    float ratio_thresh = 0.75f);

} // namespace CV::algo
