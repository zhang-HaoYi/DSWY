#pragma once

// ComputeManager/GpuBackend 的实现均在 gpu_backend.cpp（库模式，decl 声明）。
// 不能包含 gpu_backend.h 的 header-only 分支：其 inline 的 ComputeManager
// 方法与 gpu_backend.obj 重复定义（LNK2005），且类布局与库不一致。
#include "gpu_backend_decl.h"
#include "../scaling/image_scaling.h"
#include "../interpolation/frame_interpolation.h"
#include <opencv2/opencv.hpp>

namespace CV {
namespace gpu {

inline bool initialize(gpu_backend_type preferred = gpu_backend_type::none) {
    return ComputeManager::instance().initialize(preferred);
}

inline void shutdown() {
    ComputeManager::instance().shutdown();
}

inline bool is_initialized() {
    return ComputeManager::instance().is_initialized();
}

inline gpu_backend_type get_current_backend() {
    return ComputeManager::instance().get_backend().get_backend_type();
}

inline std::string get_backend_info() {
    return ComputeManager::instance().get_info();
}

inline cv::Mat upscale(const cv::Mat& input, int dst_width, int dst_height,
                       const CV::scaling::config& config = {}) {
    cv::Mat result = ComputeManager::instance().upscale(input, dst_width, dst_height, config);
    
    if (result.empty() && !input.empty()) {
        print(MES::_inf, "<CV_GPU> GPU处理失败，回退到CPU处理");
        return CV::scaling::scale(input, dst_width, dst_height, config).value_or(cv::Mat());
    }
    
    return result;
}

inline cv::Mat upscale_by_ratio(const cv::Mat& input, float scale,
                                const CV::scaling::config& config = {}) {
    cv::Mat result = ComputeManager::instance().upscale_by_ratio(input, scale, config);

    if (result.empty() && !input.empty()) {
        print(MES::_inf, "<CV_GPU> GPU处理失败，回退到CPU处理");
        return CV::scaling::scale_by_ratio(input, scale, config).value_or(cv::Mat());
    }

    return result;
}

// CAS 锐化（R3/T4）：GPU 加速，无 CPU 回退路径，失败返回空 Mat
inline cv::Mat cas_sharpen(const cv::Mat& input, const CV::scaling::config& config = {}) {
    return ComputeManager::instance().cas_sharpen(input, config);
}

inline cv::Mat interpolate_frame(const cv::Mat& prev, const cv::Mat& curr,
                                 float time_ratio,
                                 const CV::interpolation::config& config = {}) {
    return ComputeManager::instance().generate_interpolated_frame(prev, curr, time_ratio, config);
}

inline std::vector<cv::Mat> interpolate_frames(const cv::Mat& prev, const cv::Mat& curr,
                                               int factor,
                                               const CV::interpolation::config& config = {}) {
    // 优先尝试 GPU 路径
    if (ComputeManager::instance().is_initialized()) {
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
    return CV::interpolation::interpolate(prev, curr, factor, config).value_or(std::vector<cv::Mat>{});
}

}
}