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
 * @file frame_interpolation.h
 * @brief 帧插值模块 - 光流法帧插值
 *
 * 双层API设计：
 * - Mat层（非inline，实现在.cpp）：基础函数，直接操作 cv::Mat
 * - Concept泛型层（inline template）：任意 ReadableImage 类型自动适配
 *
 * 从 CV_frame/frame_interpolation.h 迁移，
 * 命名空间改为 CV::interpolation，返回值统一为 dswy::result。
 */

#include <opencv2/opencv.hpp>
#include <vector>
#include <utility>
#include <cmath>
#include <type_traits>

#include "../../message/print.hpp"
#include "../../dswy/result.hpp"
#include "../error.h"
#include "../concepts/image_concepts.h"
#include "interpolation_config.h"
#include "scene_change_detect.h"

namespace CV::interpolation {

// ========== Mat层API（非inline，实现在.cpp）==========

/**
 * @brief 计算两帧之间的光流场
 * @param prev_frame 前一帧
 * @param curr_frame 当前帧
 * @param flow 输出光流场 (CV_32FC2)
 * @param cfg 插值配置
 * @return result<bool, cv_error> 成功返回 true
 */
DSWY_API dswy::result<bool, cv_error> compute_optical_flow(
    const cv::Mat& prev_frame,
    const cv::Mat& curr_frame,
    cv::Mat& flow,
    const config& cfg = config());

/**
 * @brief 基于光流的运动补偿
 * @param frame 输入帧
 * @param flow 光流场
 * @param time_ratio 时间比率 (0, 1)
 * @return result<cv::Mat, cv_error> 补偿后的帧
 */
DSWY_API dswy::result<cv::Mat, cv_error> motion_compensate(
    const cv::Mat& frame,
    const cv::Mat& flow,
    float time_ratio);

/**
 * @brief 两帧加权混合
 * @param frame1 第一帧
 * @param frame2 第二帧
 * @param time_ratio 混合比率 (0, 1)，frame2 权重
 * @return result<cv::Mat, cv_error> 混合后的帧
 */
DSWY_API dswy::result<cv::Mat, cv_error> blend_frames(
    const cv::Mat& frame1,
    const cv::Mat& frame2,
    float time_ratio);

/**
 * @brief 生成单帧中间帧
 * @param prev_frame 前一帧
 * @param curr_frame 当前帧
 * @param time_ratio 时间比率 (0, 1)
 * @param cfg 插值配置
 * @return result<cv::Mat, cv_error> 中间帧
 */
DSWY_API dswy::result<cv::Mat, cv_error> generate_intermediate(
    const cv::Mat& prev_frame,
    const cv::Mat& curr_frame,
    float time_ratio,
    const config& cfg = config());

/**
 * @brief 固定倍率帧插值
 * @param prev_frame 前一帧
 * @param curr_frame 当前帧
 * @param factor 插帧倍率 (>= 2)
 * @param cfg 插值配置
 * @return result<std::vector<cv::Mat>, cv_error> 插入的中间帧序列
 */
DSWY_API dswy::result<std::vector<cv::Mat>, cv_error> interpolate(
    const cv::Mat& prev_frame,
    const cv::Mat& curr_frame,
    int factor,
    const config& cfg = config());

/**
 * @brief 自适应倍率帧插值
 * @param prev_frame 前一帧
 * @param curr_frame 当前帧
 * @param min_factor 最小倍率 (>= 2)
 * @param max_factor 最大倍率 (>= min_factor)
 * @param cfg 插值配置
 * @return result<pair<vector<Mat>, vector<float>>, cv_error> 帧序列 + 时间比率
 */
DSWY_API dswy::result<std::pair<std::vector<cv::Mat>, std::vector<float>>, cv_error> interpolate_adaptive(
    const cv::Mat& prev_frame,
    const cv::Mat& curr_frame,
    int min_factor,
    int max_factor,
    const config& cfg = config());

// ========== Concept泛型层（inline template）==========

// 辅助函数：任意ReadableImage到cv::Mat转换
template<typename Src>
inline cv::Mat interpolation_image_to_mat(const Src& src) {
    cv::Mat mat(src.rows(), src.cols(), CV_8UC(src.channels()));
    for (int r = 0; r < src.rows(); ++r) {
        for (int c = 0; c < src.cols(); ++c) {
            if constexpr (std::is_same_v<typename Src::value_type, cv::Vec3b>) {
                mat.at<cv::Vec3b>(r, c) = src.template at<cv::Vec3b>(r, c);
            } else if constexpr (std::is_same_v<typename Src::value_type, cv::Vec3f>) {
                mat.at<cv::Vec3f>(r, c) = src.template at<cv::Vec3f>(r, c);
            } else {
                mat.at<cv::Vec3b>(r, c) = src.template at<cv::Vec3b>(r, c);
            }
        }
    }
    return mat;
}

// 固定倍率插帧 - 模板化版本
template<typename Img, typename Dst = cv::Mat>
    requires ReadableImage<Img, typename Img::value_type>
inline dswy::result<std::vector<Dst>, cv_error> interpolate(
    const Img& prev, const Img& curr,
    int factor,
    const config& cfg = config())
{
    std::vector<Dst> frames;

    if (factor < 2) {
        print(MES::_err, "<CV_Interpolation> 插帧倍率必须 >= 2");
        return dswy::result<std::vector<Dst>, cv_error>::failure(
            cv_error::invalid_param, "插帧倍率必须 >= 2");
    }

    // 场景切换检测 - 确定性纯函数，GPU/CPU共用
    if (detect_scene_change(
            interpolation_image_to_mat(prev), interpolation_image_to_mat(curr))) {
        print(MES::_log, "<CV_Interpolation> 检测到场景切换，跳过插帧");
        return dswy::result<std::vector<Dst>, cv_error>::success(std::move(frames));
    }

    int num_intermediate = factor - 1;
    print(MES::_log, "<CV_Interpolation> 开始插帧，倍率: " +
        std::to_string(factor));

    for (int i = 1; i <= num_intermediate; ++i) {
        float time_ratio = static_cast<float>(i) / static_cast<float>(factor);

        auto intermediate_result = generate_intermediate(
            interpolation_image_to_mat(prev), interpolation_image_to_mat(curr),
            time_ratio, cfg);

        if (!intermediate_result) {
            print(MES::_err, "<CV_Interpolation> 中间帧生成失败: " +
                intermediate_result.error_message());
            continue;
        }

        auto& interpolated = intermediate_result.value();
        if (!interpolated.empty()) {
            if constexpr (std::is_same_v<Dst, cv::Mat>) {
                frames.push_back(std::move(interpolated));
            } else {
                frames.push_back(Dst(std::move(interpolated)));
            }
        }
    }

    print(MES::_inf, "<CV_Interpolation> 插帧完成，生成 " +
        std::to_string(frames.size()) + " 帧");

    return dswy::result<std::vector<Dst>, cv_error>::success(std::move(frames));
}

// 自适应插帧 - 模板化版本
template<typename Img, typename Dst = cv::Mat>
    requires ReadableImage<Img, typename Img::value_type>
inline dswy::result<std::pair<std::vector<Dst>, std::vector<float>>, cv_error> interpolate_adaptive(
    const Img& prev, const Img& curr,
    int min_factor, int max_factor,
    const config& cfg = config())
{
    std::vector<Dst> frames;
    std::vector<float> time_ratios;

    if (min_factor < 2 || max_factor < min_factor) {
        print(MES::_err, "<CV_Interpolation> 倍率参数无效");
        return dswy::result<std::pair<std::vector<Dst>, std::vector<float>>, cv_error>::failure(
            cv_error::invalid_param, "倍率参数无效");
    }

    // 场景切换检测
    if (detect_scene_change(
            interpolation_image_to_mat(prev), interpolation_image_to_mat(curr))) {
        print(MES::_log, "<CV_Interpolation> 检测到场景切换");
        return dswy::result<std::pair<std::vector<Dst>, std::vector<float>>, cv_error>::success(
            std::make_pair(std::move(frames), std::move(time_ratios)));
    }

    cv::Mat flow;
    auto flow_result = compute_optical_flow(
        interpolation_image_to_mat(prev),
        interpolation_image_to_mat(curr), flow, cfg);

    if (!flow_result) {
        print(MES::_err, "<CV_Interpolation> 光流计算失败");
        return dswy::result<std::pair<std::vector<Dst>, std::vector<float>>, cv_error>::failure(
            cv_error::gpu_failure, "光流计算失败");
    }

    // 计算平均运动幅度
    double total_magnitude = 0.0;
    int count = 0;
    for (int y = 0; y < flow.rows; ++y) {
        for (int x = 0; x < flow.cols; ++x) {
            cv::Vec2f flow_vec = flow.at<cv::Vec2f>(y, x);
            float magnitude = std::sqrt(flow_vec[0] * flow_vec[0] +
                                        flow_vec[1] * flow_vec[1]);
            total_magnitude += magnitude;
            count++;
        }
    }
    float avg_magnitude = static_cast<float>(total_magnitude / count);

    // 自适应倍率计算
    float motion_ratio = std::min(1.0f, avg_magnitude / 50.0f);
    int adaptive_factor = min_factor + static_cast<int>(
        (max_factor - min_factor) * motion_ratio);

    print(MES::_inf, "<CV_Interpolation> 自适应倍率: " +
        std::to_string(adaptive_factor));

    int num_intermediate = adaptive_factor - 1;
    for (int i = 1; i <= num_intermediate; ++i) {
        float time_ratio = static_cast<float>(i) / static_cast<float>(adaptive_factor);

        auto intermediate_result = generate_intermediate(
            interpolation_image_to_mat(prev), interpolation_image_to_mat(curr),
            time_ratio, cfg);

        if (intermediate_result) {
            auto& interpolated = intermediate_result.value();
            if (!interpolated.empty()) {
                if constexpr (std::is_same_v<Dst, cv::Mat>) {
                    frames.push_back(std::move(interpolated));
                } else {
                    frames.push_back(Dst(std::move(interpolated)));
                }
                time_ratios.push_back(time_ratio);
            }
        }
    }

    print(MES::_inf, "<CV_Interpolation> 完成，生成 " +
        std::to_string(frames.size()) + " 帧");

    return dswy::result<std::pair<std::vector<Dst>, std::vector<float>>, cv_error>::success(
        std::make_pair(std::move(frames), std::move(time_ratios)));
}

} // namespace CV::interpolation
