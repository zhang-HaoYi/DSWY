#include "CV/scaling/image_scaling.h"
#include "message/print.hpp"

namespace CV::scaling {

mylib::result<cv::Mat, cv_error> scale(
    const cv::Mat& src,
    int dst_width,
    int dst_height,
    const config& cfg)
{
    if (src.empty()) {
        print(MES::_err, "<CV_Scaling> scale: 输入图像为空！");
        return mylib::result<cv::Mat, cv_error>::failure(cv_error::empty_input);
    }

    if (dst_width <= 0 || dst_height <= 0) {
        print(MES::_err, "<CV_Scaling> scale: 目标尺寸无效！");
        return mylib::result<cv::Mat, cv_error>::failure(cv_error::invalid_param);
    }

    if (src.cols == dst_width && src.rows == dst_height) {
        if (cfg.sharpness > 0.0f || cfg.contrast > 0.0f) {
            return cas_sharpen(src, cfg.sharpness, cfg.contrast);
        }
        return mylib::result<cv::Mat, cv_error>::success(src.clone());
    }

    cv::Mat result_mat;

    if (cfg.use_lanczos) {
        print(MES::_log, "<CV_Scaling> scale: 使用 Lanczos 上采样算法");
        auto lr = lanczos(src, dst_width, dst_height, cfg.lanczos_window);
        if (!lr.ok()) return lr;
        result_mat = lr.value();
    } else {
        print(MES::_log, "<CV_Scaling> scale: 使用双三次插值");
        cv::resize(src, result_mat, cv::Size(dst_width, dst_height), 0, 0, cv::INTER_CUBIC);
    }

    if (cfg.use_cas && (cfg.sharpness > 0.0f || cfg.contrast > 0.0f)) {
        print(MES::_log, "<CV_Scaling> scale: 应用 CAS 锐化 (锐度=" +
            std::to_string(cfg.sharpness) + ", 对比度=" +
            std::to_string(cfg.contrast) + ")");
        auto sharpened = cas_sharpen(result_mat, cfg.sharpness, cfg.contrast);
        if (!sharpened.ok()) return sharpened;
        result_mat = sharpened.value();
    }

    auto preserved = preserve_luminance(src, result_mat);
    if (!preserved.ok()) return preserved;
    return mylib::result<cv::Mat, cv_error>::success(preserved.value());
}

mylib::result<cv::Mat, cv_error> scale_by_ratio(
    const cv::Mat& src,
    float scale_ratio,
    const config& cfg)
{
    if (src.empty()) {
        print(MES::_err, "<CV_Scaling> scale_by_ratio: 输入图像为空！");
        return mylib::result<cv::Mat, cv_error>::failure(cv_error::empty_input);
    }

    if (scale_ratio <= 0.0f) {
        print(MES::_err, "<CV_Scaling> scale_by_ratio: 缩放比例必须大于 0！");
        return mylib::result<cv::Mat, cv_error>::failure(cv_error::invalid_param);
    }

    int dst_width = static_cast<int>(std::round(src.cols * scale_ratio));
    int dst_height = static_cast<int>(std::round(src.rows * scale_ratio));

    return scale(src, dst_width, dst_height, cfg);
}

mylib::result<cv::Mat, cv_error> downscale(
    const cv::Mat& src, float scale)
{
    if (src.empty()) {
        print(MES::_err, "<CV_Scaling> downscale: 输入图像为空！");
        return mylib::result<cv::Mat, cv_error>::failure(cv_error::empty_input);
    }

    if (scale <= 0.0f || scale >= 1.0f) {
        print(MES::_err, "<CV_Scaling> downscale: 缩放比例必须在 (0, 1) 范围内！");
        return mylib::result<cv::Mat, cv_error>::failure(cv_error::invalid_param);
    }

    int dst_width = static_cast<int>(std::round(src.cols * scale));
    int dst_height = static_cast<int>(std::round(src.rows * scale));

    cv::Mat result_mat;
    cv::resize(src, result_mat, cv::Size(dst_width, dst_height), 0, 0, cv::INTER_AREA);

    // 亮度保持
    auto preserved = preserve_luminance(src, result_mat);
    if (!preserved.ok()) return preserved;
    return mylib::result<cv::Mat, cv_error>::success(preserved.value());
}

} // namespace CV::scaling
