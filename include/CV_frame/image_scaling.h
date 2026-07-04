#pragma once

#define _USE_MATH_DEFINES
#include <cmath>
#include <opencv2/opencv.hpp>
#include <algorithm>
#include <array>
#include "../message/print.hpp"
#include "gpu/gpu_backend.h"
#include "concepts/image_concepts.h"
#include <type_traits>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

namespace CV {

inline float lanczos_kernel(float x, int window) {
    if (x == 0.0f) return 1.0f;
    if (std::abs(x) >= static_cast<float>(window)) return 0.0f;
    
    float pi_x = M_PI * x;
    float sin_pi_x = std::sin(pi_x);
    float sin_pi_x_w = std::sin(pi_x / window);
    
    return (window * sin_pi_x * sin_pi_x_w) / (pi_x * pi_x);
}

inline cv::Mat preserve_luminance(const cv::Mat& src, const cv::Mat& dst) {
    cv::Scalar src_mean = cv::mean(src);
    cv::Scalar dst_mean = cv::mean(dst);
    
    float src_luma = 0.299f * src_mean[2] + 0.587f * src_mean[1] + 0.114f * src_mean[0];
    float dst_luma = 0.299f * dst_mean[2] + 0.587f * dst_mean[1] + 0.114f * dst_mean[0];
    
    if (src_luma > 0.0f && dst_luma > 0.0f) {
        float brightness_ratio = src_luma / dst_luma;
        
        if (brightness_ratio < 0.97f || brightness_ratio > 1.03f) {
            brightness_ratio = std::max(0.8f, std::min(1.2f, brightness_ratio));
            
            cv::Mat result;
            dst.convertTo(result, CV_32F);
            result *= brightness_ratio;
            result.convertTo(result, CV_8U);
            return result;
        }
    }
    
    return dst.clone();
}

inline cv::Mat lanczos_upscale(const cv::Mat& src, int dst_width, int dst_height, int window = 3) {
    if (src.empty()) {
        print(MES::_err, "<lanczos_upscale> 输入图像为空！");
        return cv::Mat();
    }

    int src_width = src.cols;
    int src_height = src.rows;
    
    if (src_width == dst_width && src_height == dst_height) {
        return src.clone();
    }

    cv::Mat result(dst_height, dst_width, src.type());
    
    float x_ratio = static_cast<float>(src_width) / dst_width;
    float y_ratio = static_cast<float>(src_height) / dst_height;

    if (src.channels() == 3) {
        for (int dst_y = 0; dst_y < dst_height; ++dst_y) {
            for (int dst_x = 0; dst_x < dst_width; ++dst_x) {
                float src_x = (dst_x + 0.5f) * x_ratio - 0.5f;
                float src_y = (dst_y + 0.5f) * y_ratio - 0.5f;
                
                int x_start = static_cast<int>(std::floor(src_x)) - window + 1;
                int y_start = static_cast<int>(std::floor(src_y)) - window + 1;
                
                cv::Vec3f sum(0.0f, 0.0f, 0.0f);
                float total_weight = 0.0f;
                float total_weight_abs = 0.0f;
                
                for (int ky = 0; ky < 2 * window; ++ky) {
                    int src_y_idx_raw = y_start + ky;
                    float wy = lanczos_kernel(src_y - src_y_idx_raw, window);
                    int src_y_idx = std::max(0, std::min(src_height - 1, src_y_idx_raw));
                    
                    for (int kx = 0; kx < 2 * window; ++kx) {
                        int src_x_idx_raw = x_start + kx;
                        float wx = lanczos_kernel(src_x - src_x_idx_raw, window);
                        int src_x_idx = std::max(0, std::min(src_width - 1, src_x_idx_raw));
                        
                        float weight = wx * wy;
                        
                        cv::Vec3b pixel = src.at<cv::Vec3b>(src_y_idx, src_x_idx);
                        sum[0] += static_cast<float>(pixel[0]) * weight;
                        sum[1] += static_cast<float>(pixel[1]) * weight;
                        sum[2] += static_cast<float>(pixel[2]) * weight;
                        total_weight += weight;
                        total_weight_abs += std::abs(weight);
                    }
                }
                
                if (total_weight_abs > 0.0f) {
                    cv::Vec3f result_color;
                    
                    if (std::abs(total_weight) > 0.01f) {
                        result_color = cv::Vec3f(
                            sum[0] / total_weight,
                            sum[1] / total_weight,
                            sum[2] / total_weight
                        );
                    } else {
                        result_color = cv::Vec3f(
                            sum[0] / total_weight_abs,
                            sum[1] / total_weight_abs,
                            sum[2] / total_weight_abs
                        );
                    }
                    
                    result_color[0] = std::max(0.0f, std::min(255.0f, result_color[0]));
                    result_color[1] = std::max(0.0f, std::min(255.0f, result_color[1]));
                    result_color[2] = std::max(0.0f, std::min(255.0f, result_color[2]));
                    
                    result.at<cv::Vec3b>(dst_y, dst_x) = cv::Vec3b(
                        static_cast<uchar>(std::round(result_color[0])),
                        static_cast<uchar>(std::round(result_color[1])),
                        static_cast<uchar>(std::round(result_color[2]))
                    );
                } else {
                    int nearest_x = std::max(0, std::min(src_width - 1, static_cast<int>(src_x)));
                    int nearest_y = std::max(0, std::min(src_height - 1, static_cast<int>(src_y)));
                    result.at<cv::Vec3b>(dst_y, dst_x) = src.at<cv::Vec3b>(nearest_y, nearest_x);
                }
            }
        }
    } else if (src.channels() == 1) {
        for (int dst_y = 0; dst_y < dst_height; ++dst_y) {
            for (int dst_x = 0; dst_x < dst_width; ++dst_x) {
                float src_x = (dst_x + 0.5f) * x_ratio - 0.5f;
                float src_y = (dst_y + 0.5f) * y_ratio - 0.5f;
                
                int x_start = static_cast<int>(std::floor(src_x)) - window + 1;
                int y_start = static_cast<int>(std::floor(src_y)) - window + 1;
                
                float sum = 0.0f;
                float total_weight = 0.0f;
                float total_weight_abs = 0.0f;
                
                for (int ky = 0; ky < 2 * window; ++ky) {
                    int src_y_idx_raw = y_start + ky;
                    float wy = lanczos_kernel(src_y - src_y_idx_raw, window);
                    int src_y_idx = std::max(0, std::min(src_height - 1, src_y_idx_raw));
                    
                    for (int kx = 0; kx < 2 * window; ++kx) {
                        int src_x_idx_raw = x_start + kx;
                        float wx = lanczos_kernel(src_x - src_x_idx_raw, window);
                        int src_x_idx = std::max(0, std::min(src_width - 1, src_x_idx_raw));
                        
                        float weight = wx * wy;
                        
                        uchar pixel = src.at<uchar>(src_y_idx, src_x_idx);
                        sum += static_cast<float>(pixel) * weight;
                        total_weight += weight;
                        total_weight_abs += std::abs(weight);
                    }
                }
                
                if (total_weight_abs > 0.0f) {
                    float result_val;
                    
                    if (std::abs(total_weight) > 0.01f) {
                        result_val = sum / total_weight;
                    } else {
                        result_val = sum / total_weight_abs;
                    }
                    
                    result_val = std::max(0.0f, std::min(255.0f, result_val));
                    
                    result.at<uchar>(dst_y, dst_x) = static_cast<uchar>(std::round(result_val));
                } else {
                    int nearest_x = std::max(0, std::min(src_width - 1, static_cast<int>(src_x)));
                    int nearest_y = std::max(0, std::min(src_height - 1, static_cast<int>(src_y)));
                    result.at<uchar>(dst_y, dst_x) = src.at<uchar>(nearest_y, nearest_x);
                }
            }
        }
    }

    return preserve_luminance(src, result);
}

inline cv::Mat cas_sharpen(const cv::Mat& img, float sharpness = 0.0f, float contrast = 0.0f) {
    if (img.empty()) {
        print(MES::_err, "<cas_sharpen> 输入图像为空！");
        return cv::Mat();
    }

    sharpness = std::max(0.0f, std::min(2.0f, sharpness));
    contrast = std::max(0.0f, std::min(1.0f, contrast));

    if (sharpness <= 0.0f && contrast <= 0.0f) {
        return img.clone();
    }

    cv::Mat result = img.clone();
    int width = img.cols;
    int height = img.rows;

    if (img.channels() == 3) {
        for (int y = 1; y < height - 1; ++y) {
            for (int x = 1; x < width - 1; ++x) {
                cv::Vec3b center = img.at<cv::Vec3b>(y, x);
                
                cv::Vec3f sum(0.0f, 0.0f, 0.0f);
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        cv::Vec3b pixel = img.at<cv::Vec3b>(y + dy, x + dx);
                        sum[0] += pixel[0];
                        sum[1] += pixel[1];
                        sum[2] += pixel[2];
                    }
                }
                cv::Vec3f avg = sum / 9.0f;
                
                cv::Vec3f diff;
                for (int c = 0; c < 3; ++c) {
                    diff[c] = center[c] - avg[c];
                }
                
                cv::Vec3f sharpened;
                for (int c = 0; c < 3; ++c) {
                    float val = center[c] + sharpness * diff[c];
                    
                    if (contrast > 0.0f) {
                        float mid = 127.5f;
                        val = mid + (val - mid) * (1.0f + contrast * 0.5f);
                    }
                    
                    val = std::max(0.0f, std::min(255.0f, val));
                    sharpened[c] = val;
                }
                
                result.at<cv::Vec3b>(y, x) = cv::Vec3b(
                    static_cast<uchar>(sharpened[0]),
                    static_cast<uchar>(sharpened[1]),
                    static_cast<uchar>(sharpened[2])
                );
            }
        }
    } else if (img.channels() == 1) {
        for (int y = 1; y < height - 1; ++y) {
            for (int x = 1; x < width - 1; ++x) {
                uchar center = img.at<uchar>(y, x);
                
                float sum = 0.0f;
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        sum += img.at<uchar>(y + dy, x + dx);
                    }
                }
                float avg = sum / 9.0f;
                
                float diff = center - avg;
                
                float val = center + sharpness * diff;
                
                if (contrast > 0.0f) {
                    float mid = 127.5f;
                    val = mid + (val - mid) * (1.0f + contrast * 0.5f);
                }
                
                val = std::max(0.0f, std::min(255.0f, val));
                
                result.at<uchar>(y, x) = static_cast<uchar>(val);
            }
        }
    }

    return result;
}

inline cv::Mat scale_image(
    const cv::Mat& src, 
    int dst_width, 
    int dst_height,
    const gpu::scaling_config& config = gpu::scaling_config()
) {
    if (src.empty()) {
        print(MES::_err, "<scale_image> 输入图像为空！");
        return cv::Mat();
    }

    if (dst_width <= 0 || dst_height <= 0) {
        print(MES::_err, "<scale_image> 目标尺寸无效！");
        return cv::Mat();
    }

    if (src.cols == dst_width && src.rows == dst_height) {
        if (config.sharpness > 0.0f || config.contrast > 0.0f) {
            return cas_sharpen(src, config.sharpness, config.contrast);
        }
        return src.clone();
    }

    cv::Mat result;

    if (config.use_lanczos) {
        print(MES::_log, "<scale_image> 使用 Lanczos 上采样算法");
        result = lanczos_upscale(src, dst_width, dst_height, config.lanczos_window);
    } else {
        print(MES::_log, "<scale_image> 使用双三次插值");
        cv::resize(src, result, cv::Size(dst_width, dst_height), 0, 0, cv::INTER_CUBIC);
    }

    if (config.use_cas && (config.sharpness > 0.0f || config.contrast > 0.0f)) {
        print(MES::_log, "<scale_image> 应用 CAS 锐化 (锐度=" + 
            std::to_string(config.sharpness) + ", 对比度=" + 
            std::to_string(config.contrast) + ")");
        result = cas_sharpen(result, config.sharpness, config.contrast);
    }

    return preserve_luminance(src, result);
}

inline cv::Mat scale_image_by_ratio(
    const cv::Mat& src, 
    float scale,
    const gpu::scaling_config& config = gpu::scaling_config()
) {
    if (src.empty()) {
        print(MES::_err, "<scale_image_by_ratio> 输入图像为空！");
        return cv::Mat();
    }

    if (scale <= 0.0f) {
        print(MES::_err, "<scale_image_by_ratio> 缩放比例必须大于 0！");
        return cv::Mat();
    }

    int dst_width = static_cast<int>(std::round(src.cols * scale));
    int dst_height = static_cast<int>(std::round(src.rows * scale));

    return scale_image(src, dst_width, dst_height, config);
}

inline cv::Mat downscale_image(const cv::Mat& src, float scale) {
    if (src.empty()) {
        print(MES::_err, "<downscale_image> 输入图像为空！");
        return cv::Mat();
    }

    if (scale <= 0.0f || scale >= 1.0f) {
        print(MES::_err, "<downscale_image> 缩放比例必须在 (0, 1) 范围内！");
        return cv::Mat();
    }

    int dst_width = static_cast<int>(std::round(src.cols * scale));
    int dst_height = static_cast<int>(std::round(src.rows * scale));

    cv::Mat result;
    cv::resize(src, result, cv::Size(dst_width, dst_height), 0, 0, cv::INTER_AREA);
    
    cv::Scalar src_mean = cv::mean(src);
    cv::Scalar result_mean = cv::mean(result);
    
    float src_luma = 0.299f * src_mean[2] + 0.587f * src_mean[1] + 0.114f * src_mean[0];
    float result_luma = 0.299f * result_mean[2] + 0.587f * result_mean[1] + 0.114f * result_mean[0];
    
    if (src_luma > 0.0f && result_luma > 0.0f) {
        float brightness_ratio = src_luma / result_luma;
        
        if (brightness_ratio < 0.97f || brightness_ratio > 1.03f) {
            brightness_ratio = std::max(0.8f, std::min(1.2f, brightness_ratio));
            
            cv::Mat temp;
            result.convertTo(temp, CV_32F);
            temp *= brightness_ratio;
            temp.convertTo(result, CV_8U);
        }
    }
    
    return result;
}

// ========== 模板化API ==========

// 辅助函数：任意ReadableImage到cv::Mat转换
template<ReadableImage Src>
inline cv::Mat image_to_mat(const Src& src) {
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

// 辅助函数：cv::Mat到任意目标类型转换
template<typename Dst>
inline Dst mat_to_image(const cv::Mat& mat) {
    if constexpr (std::is_same_v<Dst, cv::Mat>) {
        return mat.clone();
    } else {
        // 需要目标类型有相应的构造函数
        return Dst(mat);
    }
}

// 模板化超分API - 支持任意ReadableImage
template<typename Src, typename Dst = cv::Mat>
    requires ReadableImage<Src, typename Src::value_type>
inline Dst scale_image_templated(
    const Src& src, int dst_width, int dst_height,
    const gpu::scaling_config& config = gpu::scaling_config())
{
    if (src.rows() == 0 || src.cols() == 0) {
        print(MES::_err, "<scale_image_templated> 输入图像为空！");
        return Dst{};
    }

    if (dst_width <= 0 || dst_height <= 0) {
        print(MES::_err, "<scale_image_templated> 目标尺寸无效！");
        return Dst{};
    }

    // 转换为cv::Mat进行处理
    cv::Mat mat_src = image_to_mat(src);
    cv::Mat result;

    if (src.rows() == dst_height && src.cols() == dst_width) {
        if (config.sharpness <= 0.0f && config.contrast <= 0.0f) {
            return mat_to_image<Dst>(mat_src);
        }
        result = cas_sharpen(mat_src, config.sharpness, config.contrast);
        return mat_to_image<Dst>(result);
    }

    if (config.use_lanczos) {
        print(MES::_log, "<scale_image_templated> 使用 Lanczos 上采样算法");
        result = lanczos_upscale(mat_src, dst_width, dst_height, config.lanczos_window);
    } else {
        print(MES::_log, "<scale_image_templated> 使用双三次插值");
        cv::resize(mat_src, result, cv::Size(dst_width, dst_height), 0, 0, cv::INTER_CUBIC);
    }

    if (config.use_cas && (config.sharpness > 0.0f || config.contrast > 0.0f)) {
        print(MES::_log, "<scale_image_templated> 应用 CAS 锐化");
        result = cas_sharpen(result, config.sharpness, config.contrast);
    }

    result = preserve_luminance(mat_src, result);
    return mat_to_image<Dst>(result);
}

// 按比例缩放模板版本
template<typename Src, typename Dst = cv::Mat>
    requires ReadableImage<Src, typename Src::value_type>
inline Dst scale_image_by_ratio_templated(
    const Src& src, float scale,
    const gpu::scaling_config& config = gpu::scaling_config())
{
    if (src.rows() == 0 || src.cols() == 0) {
        print(MES::_err, "<scale_image_by_ratio_templated> 输入图像为空！");
        return Dst{};
    }

    if (scale <= 0.0f) {
        print(MES::_err, "<scale_image_by_ratio_templated> 缩放比例必须大于 0！");
        return Dst{};
    }

    int dst_width = static_cast<int>(std::round(src.cols() * scale));
    int dst_height = static_cast<int>(std::round(src.rows() * scale));

    return scale_image_templated<Src, Dst>(src, dst_width, dst_height, config);
}

}
