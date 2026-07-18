#pragma once

#include "gpu_backend.h"
#include "../image_scaling.h"
#include "../frame_interpolation.h"
#include <opencv2/opencv.hpp>

namespace CV {
namespace gpu {

inline bool initialize(gpu_backend_type preferred = gpu_backend_type::none) {
    return gpu_compute_manager::instance().initialize(preferred);
}

inline void shutdown() {
    gpu_compute_manager::instance().shutdown();
}

inline bool is_initialized() {
    return gpu_compute_manager::instance().is_initialized();
}

inline gpu_backend_type get_current_backend() {
    return gpu_compute_manager::instance().get_backend().get_backend_type();
}

inline std::string get_backend_info() {
    return gpu_compute_manager::instance().get_info();
}

inline cv::Mat upscale(const cv::Mat& input, int dst_width, int dst_height,
                       const scaling_config& config = {}) {
    cv::Mat result = gpu_compute_manager::instance().upscale(input, dst_width, dst_height, config);
    
    if (result.empty() && !input.empty()) {
        print(MES::_inf, "<CV_GPU> GPU处理失败，回退到CPU处理");
        return CV::scale_image(input, dst_width, dst_height, config);
    }
    
    return result;
}

inline cv::Mat upscale_by_ratio(const cv::Mat& input, float scale,
                                const scaling_config& config = {}) {
    cv::Mat result = gpu_compute_manager::instance().upscale_by_ratio(input, scale, config);
    
    if (result.empty() && !input.empty()) {
        print(MES::_inf, "<CV_GPU> GPU处理失败，回退到CPU处理");
        return CV::scale_image_by_ratio(input, scale, config);
    }
    
    return result;
}

inline cv::Mat interpolate_frame(const cv::Mat& prev, const cv::Mat& curr,
                                 float time_ratio,
                                 const interpolation_config& config = {}) {
    return gpu_compute_manager::instance().generate_interpolated_frame(prev, curr, time_ratio, config);
}

inline std::vector<cv::Mat> interpolate_frames(const cv::Mat& prev, const cv::Mat& curr,
                                               int factor,
                                               const interpolation_config& config = {}) {
    // 优先尝试 GPU 路径
    if (gpu_compute_manager::instance().is_initialized()) {
        std::vector<cv::Mat> frames;
        if (factor < 2 || prev.empty() || curr.empty()) return frames;
        int num_intermediate = factor - 1;
        for (int i = 1; i <= num_intermediate; ++i) {
            float time_ratio = static_cast<float>(i) / static_cast<float>(factor);
            cv::Mat frame = interpolate_frame(prev, curr, time_ratio, config);
            if (!frame.empty()) frames.push_back(frame);
        }
        if (!frames.empty()) return frames;
        // GPU 全部失败，回退到 CPU
    }
    // CPU 回退
    return CV::interpolate_frames_fixed(prev, curr, factor, config);
}

}
}
