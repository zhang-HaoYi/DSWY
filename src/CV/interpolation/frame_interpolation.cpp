/**
 * @file frame_interpolation.cpp
 * @brief 帧插值模块 - Mat层函数实现
 *
 * 从 CV_frame/frame_interpolation.h 迁移全部非模板实现。
 * 所有函数返回 mylib::result<T, CV::cv_error>，
 * 空输入/参数无效返回 error 而不是空 Mat。
 */

#include "CV/interpolation/frame_interpolation.h"

namespace CV::interpolation {

mylib::result<bool, cv_error> compute_optical_flow(
    const cv::Mat& prev_frame,
    const cv::Mat& curr_frame,
    cv::Mat& flow,
    const config& cfg)
{
    if (prev_frame.empty() || curr_frame.empty()) {
        print(MES::_err, "<CV_Interpolation> compute_optical_flow: 输入帧为空");
        return mylib::result<bool, cv_error>::failure(
            cv_error::empty_input, "输入帧为空");
    }

    if (prev_frame.size() != curr_frame.size()) {
        print(MES::_err, "<CV_Interpolation> compute_optical_flow: 输入帧尺寸不匹配");
        return mylib::result<bool, cv_error>::failure(
            cv_error::invalid_param, "输入帧尺寸不匹配");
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
        cfg.pyr_scale,
        cfg.levels,
        cfg.winsize,
        cfg.iterations,
        cfg.poly_n,
        cfg.poly_sigma,
        cv::OPTFLOW_FARNEBACK_GAUSSIAN
    );

    return mylib::result<bool, cv_error>::success(true);
}

mylib::result<cv::Mat, cv_error> motion_compensate(
    const cv::Mat& frame,
    const cv::Mat& flow,
    float time_ratio)
{
    if (frame.empty() || flow.empty()) {
        print(MES::_err, "<CV_Interpolation> motion_compensate: 输入无效");
        return mylib::result<cv::Mat, cv_error>::failure(
            cv_error::empty_input, "输入帧或光流为空");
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

    return mylib::result<cv::Mat, cv_error>::success(std::move(result));
}

mylib::result<cv::Mat, cv_error> blend_frames(
    const cv::Mat& frame1,
    const cv::Mat& frame2,
    float time_ratio)
{
    if (frame1.empty() || frame2.empty()) {
        print(MES::_err, "<CV_Interpolation> blend_frames: 输入帧为空");
        return mylib::result<cv::Mat, cv_error>::failure(
            cv_error::empty_input, "输入帧为空");
    }

    if (frame1.size() != frame2.size()) {
        print(MES::_err, "<CV_Interpolation> blend_frames: 输入帧尺寸不匹配");
        return mylib::result<cv::Mat, cv_error>::failure(
            cv_error::invalid_param, "输入帧尺寸不匹配");
    }

    float weight1 = 1.0f - time_ratio;
    float weight2 = time_ratio;

    cv::Mat result;
    cv::addWeighted(frame1, weight1, frame2, weight2, 0.0, result);

    return mylib::result<cv::Mat, cv_error>::success(std::move(result));
}

mylib::result<cv::Mat, cv_error> generate_intermediate(
    const cv::Mat& prev_frame,
    const cv::Mat& curr_frame,
    float time_ratio,
    const config& cfg)
{
    if (prev_frame.empty() || curr_frame.empty()) {
        print(MES::_err, "<CV_Interpolation> generate_intermediate: 输入帧为空");
        return mylib::result<cv::Mat, cv_error>::failure(
            cv_error::empty_input, "输入帧为空");
    }

    if (time_ratio <= 0.0f || time_ratio >= 1.0f) {
        print(MES::_war, "<CV_Interpolation> generate_intermediate: 时间比率必须在 (0, 1) 范围内");
        return mylib::result<cv::Mat, cv_error>::success(
            time_ratio <= 0.5f ? prev_frame.clone() : curr_frame.clone());
    }

    cv::Mat flow;
    auto flow_result = compute_optical_flow(prev_frame, curr_frame, flow, cfg);
    if (!flow_result) {
        print(MES::_err, "<CV_Interpolation> generate_intermediate: 光流计算失败");
        return mylib::result<cv::Mat, cv_error>::failure(
            cv_error::gpu_failure, "光流计算失败");
    }

    std::vector<cv::Mat> flow_channels;
    cv::split(flow, flow_channels);
    cv::Mat flow_magnitude;
    cv::magnitude(flow_channels[0], flow_channels[1], flow_magnitude);

    cv::Mat fast_motion_mask;
    cv::threshold(flow_magnitude, fast_motion_mask, 15.0f, 255.0f, cv::THRESH_BINARY);

    cv::Mat fast_motion_mask_f;
    fast_motion_mask.convertTo(fast_motion_mask_f, CV_32F, 1.0 / 255.0);

    // 【R12 符号修复】插帧式反向重构（gather）：采样点为 coord − ratio·flow
    //（减号），motion_compensate 原语为加号（target = p + flow·ratio），
    // 前向流须传负 ratio——传正 ratio 内容沿运动反向偏移 2t·d（鬼影/面条
    // 根因，与 GPU 插帧路径同一修复；原语公共语义不变）
    auto warp_result = motion_compensate(prev_frame, flow, -time_ratio);
    if (!warp_result) {
        print(MES::_err, "<CV_Interpolation> generate_intermediate: 运动补偿失败");
        return mylib::result<cv::Mat, cv_error>::failure(
            cv_error::gpu_failure, "运动补偿失败");
    }
    cv::Mat warped_prev = std::move(warp_result.value());

    if (!cfg.use_bidirectional) {
        cv::Mat linear_result;
        cv::addWeighted(prev_frame, 1.0f - time_ratio, curr_frame, time_ratio, 0.0, linear_result);
        cv::addWeighted(warped_prev, 0.5f, linear_result, 0.5f, 0.0, warped_prev);
        return mylib::result<cv::Mat, cv_error>::success(std::move(warped_prev));
    }

    cv::Mat warped_curr;

    auto back_flow_result = compute_optical_flow(curr_frame, prev_frame, flow, cfg);
    if (!back_flow_result) {
        print(MES::_war, "<CV_Interpolation> generate_intermediate: 反向光流计算失败，使用单向补偿");
        warped_curr = curr_frame.clone();
    } else {
        // 【R12 符号修复】同上，反向分支 ratio 亦取负
        auto back_warp_result = motion_compensate(curr_frame, flow, -(1.0f - time_ratio));
        if (!back_warp_result) {
            warped_curr = curr_frame.clone();
        } else {
            warped_curr = std::move(back_warp_result.value());
        }
    }

    auto blend_result = blend_frames(warped_prev, warped_curr, time_ratio);
    if (!blend_result) {
        print(MES::_war, "<CV_Interpolation> generate_intermediate: 混合失败，使用线性插值");
        cv::Mat linear_result;
        cv::addWeighted(prev_frame, 1.0f - time_ratio, curr_frame, time_ratio, 0.0, linear_result);
        return mylib::result<cv::Mat, cv_error>::success(std::move(linear_result));
    }
    cv::Mat optical_flow_result = std::move(blend_result.value());

    cv::Mat linear_result;
    cv::addWeighted(prev_frame, 1.0f - time_ratio, curr_frame, time_ratio, 0.0, linear_result);

    double fast_motion_ratio = cv::countNonZero(fast_motion_mask) /
                              (fast_motion_mask.rows * fast_motion_mask.cols);
    if (fast_motion_ratio > 0.8) {
        print(MES::_log, "<CV_Interpolation> generate_intermediate: 快速运动区域超过80%，使用线性插值");
        return mylib::result<cv::Mat, cv_error>::success(std::move(linear_result));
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

    return mylib::result<cv::Mat, cv_error>::success(std::move(result));
}

mylib::result<std::vector<cv::Mat>, cv_error> interpolate(
    const cv::Mat& prev_frame,
    const cv::Mat& curr_frame,
    int factor,
    const config& cfg)
{
    if (factor < 2) {
        print(MES::_err, "<CV_Interpolation> interpolate: 插帧倍率必须 >= 2");
        return mylib::result<std::vector<cv::Mat>, cv_error>::failure(
            cv_error::invalid_param, "插帧倍率必须 >= 2");
    }

    std::vector<cv::Mat> frames;
    int num_intermediate = factor - 1;

    print(MES::_log, "<CV_Interpolation> 开始插帧，倍率: " +
        std::to_string(factor) + ", 插入帧数: " + std::to_string(num_intermediate));

    for (int i = 1; i <= num_intermediate; ++i) {
        float time_ratio = static_cast<float>(i) / static_cast<float>(factor);

        print(MES::_log, "<CV_Interpolation> 生成第 " + std::to_string(i) +
            " 帧，时间比率: " + std::to_string(time_ratio));

        auto result = generate_intermediate(prev_frame, curr_frame, time_ratio, cfg);

        if (result && !result.value().empty()) {
            frames.push_back(std::move(result.value()));
        }
    }

    print(MES::_inf, "<CV_Interpolation> 插帧完成，生成 " +
        std::to_string(frames.size()) + " 帧");

    return mylib::result<std::vector<cv::Mat>, cv_error>::success(std::move(frames));
}

mylib::result<std::pair<std::vector<cv::Mat>, std::vector<float>>, cv_error> interpolate_adaptive(
    const cv::Mat& prev_frame,
    const cv::Mat& curr_frame,
    int min_factor,
    int max_factor,
    const config& cfg)
{
    if (min_factor < 2 || max_factor < min_factor) {
        print(MES::_err, "<CV_Interpolation> interpolate_adaptive: 倍率参数无效");
        return mylib::result<std::pair<std::vector<cv::Mat>, std::vector<float>>, cv_error>::failure(
            cv_error::invalid_param, "倍率参数无效");
    }

    std::vector<cv::Mat> frames;
    std::vector<float> time_ratios;

    cv::Mat flow;
    auto flow_result = compute_optical_flow(prev_frame, curr_frame, flow, cfg);
    if (!flow_result) {
        print(MES::_err, "<CV_Interpolation> interpolate_adaptive: 光流计算失败");
        return mylib::result<std::pair<std::vector<cv::Mat>, std::vector<float>>, cv_error>::failure(
            cv_error::gpu_failure, "光流计算失败");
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

    print(MES::_inf, "<CV_Interpolation> 平均运动幅度: " +
        std::to_string(avg_magnitude) + ", 自适应倍率: " + std::to_string(adaptive_factor));

    int num_intermediate = adaptive_factor - 1;
    for (int i = 1; i <= num_intermediate; ++i) {
        float time_ratio = static_cast<float>(i) / static_cast<float>(adaptive_factor);

        auto result = generate_intermediate(prev_frame, curr_frame, time_ratio, cfg);

        if (result && !result.value().empty()) {
            frames.push_back(std::move(result.value()));
            time_ratios.push_back(time_ratio);
        }
    }

    print(MES::_inf, "<CV_Interpolation> 自适应插帧完成，生成 " +
        std::to_string(frames.size()) + " 帧");

    return mylib::result<std::pair<std::vector<cv::Mat>, std::vector<float>>, cv_error>::success(
        std::make_pair(std::move(frames), std::move(time_ratios)));
}

} // namespace CV::interpolation
