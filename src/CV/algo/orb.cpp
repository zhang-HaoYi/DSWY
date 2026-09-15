#include "CV/algo/orb.h"
#include <opencv2/imgproc.hpp>
#include <opencv2/features2d.hpp>
#include <algorithm>
#include <cmath>
#include "message/print.hpp"

namespace CV::algo {

// ── OrbDetector ──

OrbDetector::OrbDetector(const OrbConfig& cfg)
    : cfg_(cfg)
{
    orb_ = cv::ORB::create(
        cfg_.n_features,
        cfg_.scale_factor,
        cfg_.n_levels,
        cfg_.edge_threshold,
        cfg_.first_level,
        cfg_.wta_k,
        cfg_.score_type,
        cfg_.patch_size,
        cfg_.fast_threshold);

    // CLAHE 预处理：配置了才启用
    if (cfg_.clahe_clip > 0.0f) {
        clahe_ = cv::createCLAHE(cfg_.clahe_clip, cv::Size(cfg_.clahe_tile, cfg_.clahe_tile));
    }
}

cv_error OrbDetector::prepare_gray(const cv::Mat& image)
{
    // 灰度转换（复用成员缓冲，同尺寸时 cvtColor 不重新分配）
    if (image.channels() >= 3) {
        cv::cvtColor(image, gray_buf_, cv::COLOR_BGR2GRAY);
    } else {
        image.copyTo(gray_buf_);   // 拷贝到成员缓冲，保证 CLAHE 输入/输出生命周期一致
    }
    if (clahe_) {
        clahe_->apply(gray_buf_, gray_buf_);   // 原地增强对比度，低纹理增益明显
    }
    return cv_error::success;
}

std::vector<int> OrbDetector::grid_select(const std::vector<cv::KeyPoint>& kps) const
{
    const int n = static_cast<int>(kps.size());
    std::vector<int> all(n);
    for (int i = 0; i < n; ++i) all[i] = i;

    // 未启用均匀网格：退化为全局 response 降序 + 全局贪心 NMS
    if (!cfg_.uniform_grid || cfg_.uniform_grid_cell <= 0) {
        std::sort(all.begin(), all.end(),
                  [&kps](int a, int b) { return kps[a].response > kps[b].response; });
        if (cfg_.nms_threshold <= 0.0f) return all;

        std::vector<int> kept;
        kept.reserve(all.size());
        const float thr2 = cfg_.nms_threshold * cfg_.nms_threshold;
        for (int idx : all) {
            bool suppress = false;
            for (int k : kept) {
                float dx = kps[idx].pt.x - kps[k].pt.x;
                float dy = kps[idx].pt.y - kps[k].pt.y;
                if (dx * dx + dy * dy < thr2) { suppress = true; break; }
            }
            if (!suppress) kept.push_back(idx);
        }
        return kept;
    }

    // 网格分桶：桶内按 response 降序 + 桶内贪心 NMS，跨桶互不抑制 → 特征均匀遍布
    const int cell = cfg_.uniform_grid_cell;
    int min_x = INT_MAX, min_y = INT_MAX, max_x = INT_MIN, max_y = INT_MIN;
    for (const auto& kp : kps) {
        min_x = std::min(min_x, static_cast<int>(kp.pt.x));
        max_x = std::max(max_x, static_cast<int>(kp.pt.x));
        min_y = std::min(min_y, static_cast<int>(kp.pt.y));
        max_y = std::max(max_y, static_cast<int>(kp.pt.y));
    }
    const int cols = (max_x - min_x) / cell + 1;
    const int rows = (max_y - min_y) / cell + 1;

    std::vector<std::vector<int>> buckets(static_cast<size_t>(cols) * rows);
    for (int i = 0; i < n; ++i) {
        const int cx = std::min(cols - 1, (static_cast<int>(kps[i].pt.x) - min_x) / cell);
        const int cy = std::min(rows - 1, (static_cast<int>(kps[i].pt.y) - min_y) / cell);
        buckets[static_cast<size_t>(cy) * cols + cx].push_back(i);
    }

    std::vector<int> kept;
    kept.reserve(n);
    const float thr2 = cfg_.nms_threshold * cfg_.nms_threshold;
    for (auto& bucket : buckets) {
        if (bucket.empty()) continue;
        // 桶内 response 降序
        std::sort(bucket.begin(), bucket.end(),
                  [&kps](int a, int b) { return kps[a].response > kps[b].response; });
        // 桶内贪心 NMS
        for (int idx : bucket) {
            bool suppress = false;
            for (int k : kept) {
                if (kps[idx].pt.x - kps[k].pt.x >= cell ||
                    kps[idx].pt.y - kps[k].pt.y >= cell) continue;   // 不同桶邻域快速跳过
                float dx = kps[idx].pt.x - kps[k].pt.x;
                float dy = kps[idx].pt.y - kps[k].pt.y;
                if (dx * dx + dy * dy < thr2) { suppress = true; break; }
            }
            if (!suppress) kept.push_back(idx);
        }
    }
    return kept;
}

mylib::result<OrbResult, cv_error> OrbDetector::detect_and_compute(
    const cv::Mat& image,
    const cv::Mat& mask)
{
    if (image.empty()) {
        return mylib::result<OrbResult, cv_error>::failure(
            cv_error::empty_input, "输入图像为空");
    }

    const cv_error err = prepare_gray(image);
    if (err != cv_error::success) {
        return mylib::result<OrbResult, cv_error>::failure(err, "灰度预处理失败");
    }

    OrbResult result;
    orb_->detectAndCompute(gray_buf_, mask.empty() ? cv::noArray() : mask,
                           result.key_points, result.descriptors);

    // 均匀网格筛选：同步过滤 key_points 和 descriptors
    if ((cfg_.uniform_grid || cfg_.nms_threshold > 0.0f) && result.key_points.size() > 1) {
        const auto keep = grid_select(result.key_points);
        std::vector<cv::KeyPoint> filtered_kps;
        filtered_kps.reserve(keep.size());
        cv::Mat filtered_desc;
        if (!result.descriptors.empty()) {
            filtered_desc.create(static_cast<int>(keep.size()),
                                 result.descriptors.cols, result.descriptors.type());
        }
        for (size_t i = 0; i < keep.size(); ++i) {
            filtered_kps.push_back(result.key_points[keep[i]]);
            if (!result.descriptors.empty()) {
                result.descriptors.row(keep[i]).copyTo(filtered_desc.row(static_cast<int>(i)));
            }
        }
        result.key_points = std::move(filtered_kps);
        result.descriptors = filtered_desc;
    }

    result.detected_count = static_cast<int>(result.key_points.size());

    // LSD 线特征（配置了才启用）：仅输出线段，不含描述子
    if (cfg_.enable_lsd) {
        cv::Ptr<cv::LineSegmentDetector> lsd = cv::createLineSegmentDetector();
        std::vector<cv::Vec4f> lines;
        lsd->detect(gray_buf_, lines);
        result.line_segments = std::move(lines);
    }

    // 日志去重：仅检出数量变化时打印，避免逐帧刷屏/刷盘
    if (result.detected_count != last_logged_count_) {
        last_logged_count_ = result.detected_count;
        print(MES::_log, "<CV_Orb> 检测到 " + std::to_string(result.detected_count) + " 个特征点");
    }

    return mylib::result<OrbResult, cv_error>::success(std::move(result));
}

mylib::result<std::vector<cv::KeyPoint>, cv_error> OrbDetector::detect(
    const cv::Mat& image,
    const cv::Mat& mask)
{
    if (image.empty()) {
        return mylib::result<std::vector<cv::KeyPoint>, cv_error>::failure(
            cv_error::empty_input, "输入图像为空");
    }

    const cv_error err = prepare_gray(image);
    if (err != cv_error::success) {
        return mylib::result<std::vector<cv::KeyPoint>, cv_error>::failure(err, "灰度预处理失败");
    }

    std::vector<cv::KeyPoint> key_points;
    orb_->detect(gray_buf_, key_points, mask.empty() ? cv::noArray() : mask);

    // 均匀网格筛选
    if ((cfg_.uniform_grid || cfg_.nms_threshold > 0.0f) && key_points.size() > 1) {
        const auto keep = grid_select(key_points);
        std::vector<cv::KeyPoint> filtered;
        filtered.reserve(keep.size());
        for (int idx : keep) {
            filtered.push_back(key_points[idx]);
        }
        key_points = std::move(filtered);
    }

    // 日志去重：仅检出数量变化时打印
    const int count = static_cast<int>(key_points.size());
    if (count != last_logged_count_) {
        last_logged_count_ = count;
        print(MES::_log, "<CV_Orb> 检测到 " + std::to_string(count) + " 个关键点");
    }

    return mylib::result<std::vector<cv::KeyPoint>, cv_error>::success(std::move(key_points));
}

// ── 便捷自由函数 ──

mylib::result<OrbResult, cv_error> orb_detect_and_compute(
    const cv::Mat& image,
    const OrbConfig& cfg,
    const cv::Mat& mask)
{
    OrbDetector detector(cfg);
    return detector.detect_and_compute(image, mask);
}

mylib::result<std::vector<cv::KeyPoint>, cv_error> orb_detect(
    const cv::Mat& image,
    const OrbConfig& cfg,
    const cv::Mat& mask)
{
    OrbDetector detector(cfg);
    return detector.detect(image, mask);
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

mylib::result<std::vector<cv::DMatch>, cv_error> orb_match_flann(
    const cv::Mat& desc1,
    const cv::Mat& desc2,
    float ratio_thresh)
{
    if (desc1.empty() || desc2.empty()) {
        return mylib::result<std::vector<cv::DMatch>, cv_error>::failure(
            cv_error::empty_input, "描述子为空");
    }
    // LSH 索引只支持 8 位二进制描述子（ORB 天然满足）
    if (desc1.type() != CV_8U || desc2.type() != CV_8U) {
        return mylib::result<std::vector<cv::DMatch>, cv_error>::failure(
            cv_error::invalid_param, "FLANN/LSH 匹配要求 CV_8U 描述子");
    }

    // LSH 参数：12 张哈希表，key 20 位，多探查 1 次（ORB 描述子常用配置）
    const cv::Ptr<cv::flann::IndexParams> index_params =
        cv::makePtr<cv::flann::LshIndexParams>(12, 20, 1);
    cv::FlannBasedMatcher matcher(index_params);

    // LSH 召回有限，ratio test 需要每查询 2 个近邻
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

    print(MES::_log, "<CV_Orb> FLANN 匹配 " + std::to_string(good_matches.size()) +
          "/" + std::to_string(knn_matches.size()));

    return mylib::result<std::vector<cv::DMatch>, cv_error>::success(std::move(good_matches));
}

} // namespace CV::algo
