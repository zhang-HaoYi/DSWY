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


#include <opencv2/opencv.hpp>
#include <cmath>
#include <type_traits>
#include "dswy/result.hpp"
#include "CV/error.h"
#include "CV/scaling/scaling_config.h"
#include "CV/scaling/lanczos.h"
#include "CV/scaling/cas_sharpen.h"
#include "CV/concepts/image_concepts.h"

namespace CV::scaling {

// ========== Mat 层 API ==========

// 按目标尺寸缩放
DSWY_API dswy::result<cv::Mat, cv_error> scale(
    const cv::Mat& src,
    int dst_width,
    int dst_height,
    const config& cfg = config());

// 按比例缩放
DSWY_API dswy::result<cv::Mat, cv_error> scale_by_ratio(
    const cv::Mat& src,
    float scale_ratio,
    const config& cfg = config());

// 下采样（使用 INTER_AREA + 亮度保持）
DSWY_API dswy::result<cv::Mat, cv_error> downscale(
    const cv::Mat& src, float scale);

// ========== Concept 泛型层 ==========

// 辅助函数：任意 ReadableImage 到 cv::Mat（inline template）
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

// 辅助函数：cv::Mat 到任意目标类型转换（inline template）
template<typename Dst>
inline Dst mat_to_image(const cv::Mat& mat) {
    if constexpr (std::is_same_v<Dst, cv::Mat>) {
        return mat.clone();
    } else {
        return Dst(mat);
    }
}

// 模板化缩放 API — 支持任意 ReadableImage
template<typename Src, typename Dst = cv::Mat>
    requires ReadableImage<Src, typename Src::value_type>
dswy::result<Dst, cv_error> scale(
    const Src& src, int dst_width, int dst_height,
    const config& cfg = config())
{
    if (src.rows() == 0 || src.cols() == 0) {
        return dswy::result<Dst, cv_error>::failure(cv_error::empty_input);
    }
    if (dst_width <= 0 || dst_height <= 0) {
        return dswy::result<Dst, cv_error>::failure(cv_error::invalid_param);
    }

    cv::Mat mat_src = image_to_mat(src);

    if (src.rows() == dst_height && src.cols() == dst_width) {
        if (cfg.sharpness <= 0.0f && cfg.contrast <= 0.0f) {
            return dswy::result<Dst, cv_error>::success(mat_to_image<Dst>(mat_src));
        }
        auto sharpened = cas_sharpen(mat_src, cfg.sharpness, cfg.contrast);
        if (!sharpened.ok()) return dswy::result<Dst, cv_error>::failure(sharpened.error());
        return dswy::result<Dst, cv_error>::success(mat_to_image<Dst>(sharpened.value()));
    }

    cv::Mat result_mat;
    if (cfg.use_lanczos) {
        auto lr = lanczos(mat_src, dst_width, dst_height, cfg.lanczos_window);
        if (!lr.ok()) return dswy::result<Dst, cv_error>::failure(lr.error());
        result_mat = lr.value();
    } else {
        cv::resize(mat_src, result_mat, cv::Size(dst_width, dst_height), 0, 0, cv::INTER_CUBIC);
    }

    if (cfg.use_cas && (cfg.sharpness > 0.0f || cfg.contrast > 0.0f)) {
        auto sharpened = cas_sharpen(result_mat, cfg.sharpness, cfg.contrast);
        if (!sharpened.ok()) return dswy::result<Dst, cv_error>::failure(sharpened.error());
        result_mat = sharpened.value();
    }

    auto preserved = preserve_luminance(mat_src, result_mat);
    if (!preserved.ok()) return dswy::result<Dst, cv_error>::failure(preserved.error());
    return dswy::result<Dst, cv_error>::success(mat_to_image<Dst>(preserved.value()));
}

// 按比例缩放模板版本
template<typename Src, typename Dst = cv::Mat>
    requires ReadableImage<Src, typename Src::value_type>
dswy::result<Dst, cv_error> scale_by_ratio(
    const Src& src, float scale_ratio,
    const config& cfg = config())
{
    if (src.rows() == 0 || src.cols() == 0) {
        return dswy::result<Dst, cv_error>::failure(cv_error::empty_input);
    }
    if (scale_ratio <= 0.0f) {
        return dswy::result<Dst, cv_error>::failure(cv_error::invalid_param);
    }

    int dst_width = static_cast<int>(std::round(src.cols() * scale_ratio));
    int dst_height = static_cast<int>(std::round(src.rows() * scale_ratio));

    return scale<Src, Dst>(src, dst_width, dst_height, cfg);
}

} // namespace CV::scaling
