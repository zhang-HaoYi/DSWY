#pragma once

#include <opencv2/opencv.hpp>
#include <vector>
#include <cmath>
#include "../message/print.hpp"
#include "gpu/gpu_backend.h"
#include "concepts/image_concepts.h"
#include "interpolation/scene_change_detect.h"
#include <type_traits>

namespace CV {

inline bool compute_optical_flow(
    const cv::Mat& prev_frame,
    const cv::Mat& curr_frame,
    cv::Mat& flow,
    const gpu::interpolation_config& config = gpu::interpolation_config()
) {
    if (prev_frame.empty() || curr_frame.empty() || 
        prev_frame.size() != curr_frame.size()) {
        print(MES::_err, "<compute_optical_flow> 输入帧无效或尺寸不匹配");
        return false;
    }

    cv::Mat prev_gray, curr_gray;
    if (prev_frame.channels() == 3) {
        cv::cvtColor(prev_frame, prev_gray, cv::COLOR_BGR2GRAY);
        cv::cvtColor(curr_frame, curr_gray, cv::COLOR_BGR2GRAY);
    } else {
        prev_gray = prev_frame.clone();
        curr_gray = curr_frame.clone();
    }

    cv::calcOpticalFlowFarneback(
        prev_gray, curr_gray, flow,
        config.pyr_scale,
        config.levels,
        config.winsize,
        config.iterations,
        config.poly_n,
        config.poly_sigma,
        cv::OPTFLOW_FARNEBACK_GAUSSIAN
    );

    return true;
}

inline cv::Mat motion_compensate(
    const cv::Mat& frame,
    const cv::Mat& flow,
    float time_ratio
) {
    if (frame.empty() || flow.empty()) {
        print(MES::_err, "<motion_compensate> 输入无效");
        return cv::Mat();
    }

    int width = frame.cols;
    int height = frame.rows;

    cv::Mat result = cv::Mat::zeros(frame.size(), frame.type());

    cv::Mat map_x(height, width, CV_32F);
    cv::Mat map_y(height, width, CV_32F);

    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            cv::Vec2f flow_vec = flow.at<cv::Vec2f>(y, x);

            float target_x = x + flow_vec[0] * time_ratio;
            float target_y = y + flow_vec[1] * time_ratio;

            map_x.at<float>(y, x) = target_x;
            map_y.at<float>(y, x) = target_y;
        }
    }

    cv::remap(frame, result, map_x, map_y,
        cv::INTER_LINEAR, cv::BORDER_REPLICATE);

    return result;
}

inline cv::Mat blend_frames(
    const cv::Mat& frame1,
    const cv::Mat& frame2,
    float time_ratio
) {
    if (frame1.empty() || frame2.empty() || frame1.size() != frame2.size()) {
        print(MES::_err, "<blend_frames> 输入帧无效或尺寸不匹配");
        return cv::Mat();
    }

    float weight1 = 1.0f - time_ratio;
    float weight2 = time_ratio;

    cv::Mat result;
    cv::addWeighted(frame1, weight1, frame2, weight2, 0.0, result);

    return result;
}

inline cv::Mat generate_intermediate_frame(
    const cv::Mat& prev_frame,
    const cv::Mat& curr_frame,
    float time_ratio,
    const gpu::interpolation_config& config = gpu::interpolation_config()
) {
    if (prev_frame.empty() || curr_frame.empty()) {
        print(MES::_err, "<generate_intermediate_frame> 输入帧为空");
        return cv::Mat();
    }

    if (time_ratio <= 0.0f || time_ratio >= 1.0f) {
        print(MES::_war, "<generate_intermediate_frame> 时间比率必须在 (0, 1) 范围内");
        return time_ratio <= 0.5f ? prev_frame.clone() : curr_frame.clone();
    }

    cv::Mat flow;
    if (!compute_optical_flow(prev_frame, curr_frame, flow, config)) {
        print(MES::_err, "<generate_intermediate_frame> 光流计算失败");
        return cv::Mat();
    }

    std::vector<cv::Mat> flow_channels;
    cv::split(flow, flow_channels);
    cv::Mat flow_magnitude;
    cv::magnitude(flow_channels[0], flow_channels[1], flow_magnitude);

    cv::Mat fast_motion_mask;
    cv::threshold(flow_magnitude, fast_motion_mask, 15.0f, 255.0f, cv::THRESH_BINARY);

    cv::Mat fast_motion_mask_f;
    fast_motion_mask.convertTo(fast_motion_mask_f, CV_32F, 1.0 / 255.0);

    cv::Mat warped_prev = motion_compensate(prev_frame, flow, time_ratio);

    if (!config.use_bidirectional) {
        cv::Mat linear_result;
        cv::addWeighted(prev_frame, 1.0f - time_ratio, curr_frame, time_ratio, 0.0, linear_result);
        cv::addWeighted(warped_prev, 0.5f, linear_result, 0.5f, 0.0, warped_prev);
        return warped_prev;
    }

    cv::Mat flow_backwards;
    cv::Mat warped_curr;

    if (!compute_optical_flow(curr_frame, prev_frame, flow_backwards, config)) {
        print(MES::_war, "<generate_intermediate_frame> 反向光流计算失败，使用单向补偿");
        warped_curr = curr_frame.clone();
    } else {
        warped_curr = motion_compensate(curr_frame, flow_backwards, 1.0f - time_ratio);
    }

    cv::Mat optical_flow_result = blend_frames(warped_prev, warped_curr, time_ratio);

    cv::Mat linear_result;
    cv::addWeighted(prev_frame, 1.0f - time_ratio, curr_frame, time_ratio, 0.0, linear_result);

    double fast_motion_ratio = cv::countNonZero(fast_motion_mask) / 
                              (fast_motion_mask.rows * fast_motion_mask.cols);
    if (fast_motion_ratio > 0.8) {
        print(MES::_log, "<generate_intermediate_frame> 快速运动区域超过80%，使用线性插值");
        return linear_result;
    }

    std::vector<cv::Mat> optical_channels, linear_channels, result_channels;
    cv::split(optical_flow_result, optical_channels);
    cv::split(linear_result, linear_channels);

    for (size_t i = 0; i < optical_channels.size(); ++i) {
        cv::Mat optical_ch, linear_ch;
        optical_channels[i].convertTo(optical_ch, CV_32F);
        linear_channels[i].convertTo(linear_ch, CV_32F);

        cv::Mat fast_weight = fast_motion_mask_f * 0.90f + (1.0f - fast_motion_mask_f) * 0.20f;
        cv::Mat slow_weight = 1.0f - fast_weight;

        cv::Mat blended = linear_ch.mul(fast_weight) + optical_ch.mul(slow_weight);
        blended.convertTo(blended, CV_8U);
        result_channels.push_back(blended);
    }

    cv::Mat result;
    cv::merge(result_channels, result);

    return result;
}

inline std::vector<cv::Mat> interpolate_frames_fixed(
    const cv::Mat& prev_frame,
    const cv::Mat& curr_frame,
    int factor,
    const gpu::interpolation_config& config = gpu::interpolation_config()
) {
    std::vector<cv::Mat> frames;

    if (factor < 2) {
        print(MES::_err, "<interpolate_frames_fixed> 插帧倍率必须 >= 2");
        return frames;
    }

    int num_intermediate = factor - 1;

    print(MES::_log, "<interpolate_frames_fixed> 开始插帧，倍率: " + 
        std::to_string(factor) + ", 插入帧数: " + std::to_string(num_intermediate));

    for (int i = 1; i <= num_intermediate; ++i) {
        float time_ratio = static_cast<float>(i) / static_cast<float>(factor);
        
        print(MES::_log, "<interpolate_frames_fixed> 生成第 " + std::to_string(i) + 
            " 帧，时间比率: " + std::to_string(time_ratio));
        
        cv::Mat interpolated = generate_intermediate_frame(
            prev_frame, curr_frame, time_ratio, config);
        
        if (!interpolated.empty()) {
            frames.push_back(interpolated);
        }
    }

    print(MES::_inf, "<interpolate_frames_fixed> 插帧完成，生成 " + 
        std::to_string(frames.size()) + " 帧");

    return frames;
}

inline std::pair<std::vector<cv::Mat>, std::vector<float>> interpolate_frames_adaptive(
    const cv::Mat& prev_frame,
    const cv::Mat& curr_frame,
    int min_factor,
    int max_factor,
    const gpu::interpolation_config& config = gpu::interpolation_config()
) {
    std::vector<cv::Mat> frames;
    std::vector<float> time_ratios;

    if (min_factor < 2 || max_factor < min_factor) {
        print(MES::_err, "<interpolate_frames_adaptive> 倍率参数无效");
        return {frames, time_ratios};
    }

    cv::Mat flow;
    if (!compute_optical_flow(prev_frame, curr_frame, flow, config)) {
        print(MES::_err, "<interpolate_frames_adaptive> 光流计算失败");
        return {frames, time_ratios};
    }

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

    float motion_ratio = std::min(1.0f, avg_magnitude / 50.0f);
    int adaptive_factor = min_factor + static_cast<int>(
        (max_factor - min_factor) * motion_ratio);

    print(MES::_inf, "<interpolate_frames_adaptive> 平均运动幅度: " + 
        std::to_string(avg_magnitude) + ", 自适应倍率: " + std::to_string(adaptive_factor));

    int num_intermediate = adaptive_factor - 1;
    for (int i = 1; i <= num_intermediate; ++i) {
        float time_ratio = static_cast<float>(i) / static_cast<float>(adaptive_factor);
        
        cv::Mat interpolated = generate_intermediate_frame(
            prev_frame, curr_frame, time_ratio, config);
        
        if (!interpolated.empty()) {
            frames.push_back(interpolated);
            time_ratios.push_back(time_ratio);
        }
    }

    print(MES::_inf, "<interpolate_frames_adaptive> 自适应插帧完成，生成 " + 
        std::to_string(frames.size()) + " 帧");

    return {frames, time_ratios};
}

// ========== 模板化API ==========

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

// All-or-Nothing 插帧 - 模板化版本
// GPU优先，自动回退CPU，不向上传递中间状态
template<typename Img, typename Dst = cv::Mat>
    requires ReadableImage<Img, typename Img::value_type>
inline std::vector<Dst> interpolate_frames_templated(
    const Img& prev, const Img& curr,
    int factor,
    const gpu::interpolation_config& config = gpu::interpolation_config())
{
    std::vector<Dst> frames;

    if (factor < 2) {
        print(MES::_err, "<interpolate_frames_templated> 插帧倍率必须 >= 2");
        return frames;
    }

    // 场景切换检测 - 确定性纯函数，GPU/CPU共用
    if (detect_scene_change(
            interpolation_image_to_mat(prev), interpolation_image_to_mat(curr))) {
        print(MES::_log, "<interpolate_frames_templated> 检测到场景切换，跳过插帧");
        return frames;
    }

    int num_intermediate = factor - 1;
    print(MES::_log, "<interpolate_frames_templated> 开始插帧，倍率: " +
        std::to_string(factor));

    for (int i = 1; i <= num_intermediate; ++i) {
        float time_ratio = static_cast<float>(i) / static_cast<float>(factor);

        cv::Mat interpolated = generate_intermediate_frame(
            interpolation_image_to_mat(prev), interpolation_image_to_mat(curr),
            time_ratio, config);

        if (!interpolated.empty()) {
            if constexpr (std::is_same_v<Dst, cv::Mat>) {
                frames.push_back(interpolated);
            } else {
                frames.push_back(Dst(interpolated));
            }
        }
    }

    print(MES::_inf, "<interpolate_frames_templated> 插帧完成，生成 " +
        std::to_string(frames.size()) + " 帧");

    return frames;
}

// 自适应插帧 - 模板化版本
template<typename Img, typename Dst = cv::Mat>
    requires ReadableImage<Img, typename Img::value_type>
inline std::pair<std::vector<Dst>, std::vector<float>>
interpolate_frames_adaptive_templated(
    const Img& prev, const Img& curr,
    int min_factor, int max_factor,
    const gpu::interpolation_config& config = gpu::interpolation_config())
{
    std::vector<Dst> frames;
    std::vector<float> time_ratios;

    if (min_factor < 2 || max_factor < min_factor) {
        print(MES::_err, "<interpolate_frames_adaptive_templated> 倍率参数无效");
        return {frames, time_ratios};
    }

    // 场景切换检测
    if (detect_scene_change(
            interpolation_image_to_mat(prev), interpolation_image_to_mat(curr))) {
        print(MES::_log, "<interpolate_frames_adaptive_templated> 检测到场景切换");
        return {frames, time_ratios};
    }

    cv::Mat flow;
    if (!compute_optical_flow(interpolation_image_to_mat(prev),
                              interpolation_image_to_mat(curr), flow, config)) {
        print(MES::_err, "<interpolate_frames_adaptive_templated> 光流计算失败");
        return {frames, time_ratios};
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

    print(MES::_inf, "<interpolate_frames_adaptive_templated> 自适应倍率: " +
        std::to_string(adaptive_factor));

    int num_intermediate = adaptive_factor - 1;
    for (int i = 1; i <= num_intermediate; ++i) {
        float time_ratio = static_cast<float>(i) / static_cast<float>(adaptive_factor);

        cv::Mat interpolated = generate_intermediate_frame(
            interpolation_image_to_mat(prev), interpolation_image_to_mat(curr),
            time_ratio, config);

        if (!interpolated.empty()) {
            if constexpr (std::is_same_v<Dst, cv::Mat>) {
                frames.push_back(interpolated);
            } else {
                frames.push_back(Dst(interpolated));
            }
            time_ratios.push_back(time_ratio);
        }
    }

    print(MES::_inf, "<interpolate_frames_adaptive_templated> 完成，生成 " +
        std::to_string(frames.size()) + " 帧");

    return {frames, time_ratios};
}

}
