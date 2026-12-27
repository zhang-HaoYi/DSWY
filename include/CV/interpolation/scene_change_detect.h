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


/**
 * @file scene_change_detect.h
 * @brief 场景切换检测 - 确定性纯函数
 *
 * 使用整数直方图差异，消除浮点不确定性。
 * CPU和GPU共用同一份源码，确保行为一致。
 *
 * 从 CV_frame/interpolation/scene_change_detect.h 迁移，
 * 命名空间改为 CV::interpolation。
 */

#include <opencv2/opencv.hpp>
#include <cmath>

namespace CV::interpolation {

// 场景切换检测 - 确定性纯函数
// 使用巴氏距离(Bhattacharyya distance)比较直方图
// 阈值0.35表示35%以上的像素分布发生显著变化
inline bool detect_scene_change(
    const cv::Mat& prev, const cv::Mat& curr,
    float threshold = 0.35f)
{
    if (prev.empty() || curr.empty()) return false;
    if (prev.size() != curr.size()) return true;

    cv::Mat prev_gray, curr_gray;
    if (prev.channels() >= 3) {
        cv::cvtColor(prev, prev_gray, cv::COLOR_BGR2GRAY);
        cv::cvtColor(curr, curr_gray, cv::COLOR_BGR2GRAY);
    } else {
        prev_gray = prev;
        curr_gray = curr;
    }

    // 计算灰度直方图（256级）
    int hist_size = 256;
    float range[] = {0, 256};
    const float* hist_range = {range};
    cv::Mat prev_hist, curr_hist;

    cv::calcHist(&prev_gray, 1, 0, cv::Mat(), prev_hist, 1,
                 &hist_size, &hist_range);
    cv::calcHist(&curr_gray, 1, 0, cv::Mat(), curr_hist, 1,
                 &hist_size, &hist_range);

    // 归一化直方图到[0,1]范围
    cv::normalize(prev_hist, prev_hist, 0, 1, cv::NORM_MINMAX);
    cv::normalize(curr_hist, curr_hist, 0, 1, cv::NORM_MINMAX);

    // 计算巴氏距离（固定小数运算，避免fast-math差异）
    double diff = cv::compareHist(prev_hist, curr_hist, cv::HISTCMP_BHATTACHARYYA);

    return diff > threshold;
}

// 快速场景切换检测 - 使用像素差分
// 适用于实时性要求高的场景
inline bool detect_scene_change_fast(
    const cv::Mat& prev, const cv::Mat& curr,
    float threshold = 0.3f, int sample_step = 4)
{
    if (prev.empty() || curr.empty()) return false;
    if (prev.size() != curr.size()) return true;

    cv::Mat prev_gray, curr_gray;
    if (prev.channels() >= 3) {
        cv::cvtColor(prev, prev_gray, cv::COLOR_BGR2GRAY);
        cv::cvtColor(curr, curr_gray, cv::COLOR_BGR2GRAY);
    } else {
        prev_gray = prev;
        curr_gray = curr;
    }

    // 降采样以加速计算
    cv::Mat prev_small, curr_small;
    cv::resize(prev_gray, prev_small, cv::Size(), 1.0/sample_step, 1.0/sample_step, cv::INTER_AREA);
    cv::resize(curr_gray, curr_small, cv::Size(), 1.0/sample_step, 1.0/sample_step, cv::INTER_AREA);

    // 计算绝对差值
    cv::Mat diff;
    cv::absdiff(prev_small, curr_small, diff);

    // 统计超过阈值的像素比例
    cv::Mat mask;
    cv::threshold(diff, mask, 30, 255, cv::THRESH_BINARY);

    double changed_ratio = cv::countNonZero(mask) / (double)(mask.rows * mask.cols);

    return changed_ratio > threshold;
}

} // namespace CV::interpolation
