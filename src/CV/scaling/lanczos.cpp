#define _USE_MATH_DEFINES
#include "CV/scaling/lanczos.h"
#include "message/print.hpp"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

namespace CV::scaling {

mylib::result<cv::Mat, cv_error> preserve_luminance(
    const cv::Mat& src, const cv::Mat& dst)
{
    if (src.empty() || dst.empty()) {
        return mylib::result<cv::Mat, cv_error>::failure(cv_error::empty_input);
    }

    cv::Scalar src_mean = cv::mean(src);
    cv::Scalar dst_mean = cv::mean(dst);

    float src_luma = 0.299f * static_cast<float>(src_mean[2])
                   + 0.587f * static_cast<float>(src_mean[1])
                   + 0.114f * static_cast<float>(src_mean[0]);
    float dst_luma = 0.299f * static_cast<float>(dst_mean[2])
                   + 0.587f * static_cast<float>(dst_mean[1])
                   + 0.114f * static_cast<float>(dst_mean[0]);

    if (src_luma > 0.0f && dst_luma > 0.0f) {
        float brightness_ratio = src_luma / dst_luma;

        if (brightness_ratio < 0.97f || brightness_ratio > 1.03f) {
            brightness_ratio = std::max(0.8f, std::min(1.2f, brightness_ratio));

            cv::Mat result;
            dst.convertTo(result, CV_32F);
            result *= brightness_ratio;
            result.convertTo(result, CV_8U);
            return mylib::result<cv::Mat, cv_error>::success(result);
        }
    }

    return mylib::result<cv::Mat, cv_error>::success(dst.clone());
}

mylib::result<cv::Mat, cv_error> lanczos(
    const cv::Mat& src, int dst_width, int dst_height, int window)
{
    if (src.empty()) {
        print(MES::_err, "<CV_Scaling> lanczos: 输入图像为空！");
        return mylib::result<cv::Mat, cv_error>::failure(cv_error::empty_input);
    }

    int src_width = src.cols;
    int src_height = src.rows;

    if (src_width == dst_width && src_height == dst_height) {
        return mylib::result<cv::Mat, cv_error>::success(src.clone());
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
                            sum[2] / total_weight);
                    } else {
                        result_color = cv::Vec3f(
                            sum[0] / total_weight_abs,
                            sum[1] / total_weight_abs,
                            sum[2] / total_weight_abs);
                    }

                    result_color[0] = std::max(0.0f, std::min(255.0f, result_color[0]));
                    result_color[1] = std::max(0.0f, std::min(255.0f, result_color[1]));
                    result_color[2] = std::max(0.0f, std::min(255.0f, result_color[2]));

                    result.at<cv::Vec3b>(dst_y, dst_x) = cv::Vec3b(
                        static_cast<uchar>(std::round(result_color[0])),
                        static_cast<uchar>(std::round(result_color[1])),
                        static_cast<uchar>(std::round(result_color[2])));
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

    auto preserved = preserve_luminance(src, result);
    if (!preserved.ok()) return preserved;
    return mylib::result<cv::Mat, cv_error>::success(preserved.value());
}

} // namespace CV::scaling
