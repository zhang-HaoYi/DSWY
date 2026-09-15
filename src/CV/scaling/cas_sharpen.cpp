#include "CV/scaling/cas_sharpen.h"
#include "message/print.hpp"

namespace CV::scaling {

mylib::result<cv::Mat, cv_error> cas_sharpen(
    const cv::Mat& img, float sharpness, float contrast)
{
    if (img.empty()) {
        print(MES::_err, "<CV_Scaling> cas_sharpen: 输入图像为空！");
        return mylib::result<cv::Mat, cv_error>::failure(cv_error::empty_input);
    }

    sharpness = std::max(0.0f, std::min(2.0f, sharpness));
    contrast = std::max(0.0f, std::min(1.0f, contrast));

    if (sharpness <= 0.0f && contrast <= 0.0f) {
        return mylib::result<cv::Mat, cv_error>::success(img.clone());
    }

    cv::Mat out = img.clone();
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

                out.at<cv::Vec3b>(y, x) = cv::Vec3b(
                    static_cast<uchar>(sharpened[0]),
                    static_cast<uchar>(sharpened[1]),
                    static_cast<uchar>(sharpened[2]));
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

                out.at<uchar>(y, x) = static_cast<uchar>(val);
            }
        }
    }

    return mylib::result<cv::Mat, cv_error>::success(out);
}

} // namespace CV::scaling
