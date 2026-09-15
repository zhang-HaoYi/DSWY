#include "CV/algo/orb.h"
#include <opencv2/imgproc.hpp>
#include <opencv2/features2d.hpp>
#include "message/print.hpp"

namespace CV::algo {

mylib::result<OrbResult, cv_error> orb_detect_and_compute(
    const cv::Mat& image,
    const OrbConfig& cfg)
{
    if (image.empty()) {
        return mylib::result<OrbResult, cv_error>::failure(
            cv_error::empty_input, "输入图像为空");
    }

    cv::Ptr<cv::ORB> orb = cv::ORB::create(
        cfg.n_features,
        cfg.scale_factor,
        cfg.n_levels,
        cfg.edge_threshold,
        cfg.first_level,
        cfg.wta_k,
        cv::ORB::HARRIS_SCORE,
        cfg.patch_size,
        cfg.fast_threshold);

    OrbResult result;
    cv::Mat gray;
    if (image.channels() >= 3) {
        cv::cvtColor(image, gray, cv::COLOR_BGR2GRAY);
    } else {
        gray = image;
    }

    orb->detectAndCompute(gray, cv::noArray(), result.key_points, result.descriptors);
    result.detected_count = static_cast<int>(result.key_points.size());

    print(MES::_log, "<CV_Orb> 检测到 " + std::to_string(result.detected_count) + " 个特征点");

    return mylib::result<OrbResult, cv_error>::success(std::move(result));
}

mylib::result<std::vector<cv::KeyPoint>, cv_error> orb_detect(
    const cv::Mat& image,
    const OrbConfig& cfg)
{
    if (image.empty()) {
        return mylib::result<std::vector<cv::KeyPoint>, cv_error>::failure(
            cv_error::empty_input, "输入图像为空");
    }

    cv::Ptr<cv::ORB> orb = cv::ORB::create(
        cfg.n_features,
        cfg.scale_factor,
        cfg.n_levels,
        cfg.edge_threshold,
        cfg.first_level,
        cfg.wta_k,
        cv::ORB::HARRIS_SCORE,
        cfg.patch_size,
        cfg.fast_threshold);

    std::vector<cv::KeyPoint> key_points;
    cv::Mat gray;
    if (image.channels() >= 3) {
        cv::cvtColor(image, gray, cv::COLOR_BGR2GRAY);
    } else {
        gray = image;
    }

    orb->detect(gray, key_points);

    print(MES::_log, "<CV_Orb> 检测到 " + std::to_string(key_points.size()) + " 个关键点");

    return mylib::result<std::vector<cv::KeyPoint>, cv_error>::success(std::move(key_points));
}

mylib::result<std::vector<cv::DMatch>, cv_error> orb_match(
    const cv::Mat& desc1,
    const cv::Mat& desc2)
{
    if (desc1.empty() || desc2.empty()) {
        return mylib::result<std::vector<cv::DMatch>, cv_error>::failure(
            cv_error::empty_input, "描述子为空");
    }

    cv::BFMatcher matcher(cv::NORM_HAMMING, true);
    std::vector<cv::DMatch> matches;
    matcher.match(desc1, desc2, matches);

    std::sort(matches.begin(), matches.end(),
              [](const cv::DMatch& a, const cv::DMatch& b) { return a.distance < b.distance; });

    print(MES::_log, "<CV_Orb> 匹配到 " + std::to_string(matches.size()) + " 个特征对");

    return mylib::result<std::vector<cv::DMatch>, cv_error>::success(std::move(matches));
}

mylib::result<std::vector<cv::DMatch>, cv_error> orb_match_good(
    const cv::Mat& desc1,
    const cv::Mat& desc2,
    float ratio_thresh)
{
    if (desc1.empty() || desc2.empty()) {
        return mylib::result<std::vector<cv::DMatch>, cv_error>::failure(
            cv_error::empty_input, "描述子为空");
    }

    cv::BFMatcher matcher(cv::NORM_HAMMING);
    std::vector<std::vector<cv::DMatch>> knn_matches;
    matcher.knnMatch(desc1, desc2, knn_matches, 2);

    std::vector<cv::DMatch> good_matches;
    for (const auto& m : knn_matches) {
        if (m.size() == 2 && m[0].distance < ratio_thresh * m[1].distance) {
            good_matches.push_back(m[0]);
        }
    }

    std::sort(good_matches.begin(), good_matches.end(),
              [](const cv::DMatch& a, const cv::DMatch& b) { return a.distance < b.distance; });

    print(MES::_log, "<CV_Orb> 良好匹配 " + std::to_string(good_matches.size()) +
          "/" + std::to_string(knn_matches.size()));

    return mylib::result<std::vector<cv::DMatch>, cv_error>::success(std::move(good_matches));
}

} // namespace CV::algo
