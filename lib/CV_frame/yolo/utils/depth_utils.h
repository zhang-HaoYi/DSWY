#pragma once
#define NOMINMAX
#include <opencv2/opencv.hpp>
#include <cmath>
#include <vector>

namespace CV {
    namespace yolo {
        namespace utils {

            inline float compute_depth_at_point(const cv::Mat& depth, int cx, int cy, float dep_scale = 0.001f, int half_win = 2) {
                if (depth.empty() || cx < 0 || cx >= depth.cols || cy < 0 || cy >= depth.rows) {
                    return 0.0f;
                }

                int x1 = std::max(cx - half_win, 0);
                int y1 = std::max(cy - half_win, 0);
                int x2 = std::min(cx + half_win, depth.cols - 1);
                int y2 = std::min(cy + half_win, depth.rows - 1);

                const float depth_scale = (dep_scale > 0.0f) ? dep_scale : 0.001f;
                float sum_valid = 0.0f;
                int count_valid = 0;
                float depth_m;

                int depth_type = depth.type();
                if (depth_type == CV_16U) {
                    for (int r = y1; r <= y2; ++r) {
                        const unsigned short* row_ptr = depth.ptr<unsigned short>(r);
                        for (int c = x1; c <= x2; ++c) {
                            unsigned short raw = row_ptr[c];
                            if (raw == 0) continue;
                            depth_m = static_cast<float>(raw) * depth_scale;
                            if (depth_m >= 0.01f && depth_m <= 10.0f) {
                                sum_valid += depth_m;
                                ++count_valid;
                            }
                        }
                    }
                } else if (depth_type == CV_32F) {
                    for (int r = y1; r <= y2; ++r) {
                        const float* row_ptr = depth.ptr<float>(r);
                        for (int c = x1; c <= x2; ++c) {
                            float raw = row_ptr[c];
                            if (std::isnan(raw) || raw <= 0.0f) continue;
                            depth_m = raw * depth_scale;
                            if (depth_m >= 0.01f && depth_m <= 10.0f) {
                                sum_valid += depth_m;
                                ++count_valid;
                            }
                        }
                    }
                } else if (depth_type == CV_16S) {
                    for (int r = y1; r <= y2; ++r) {
                        const short* row_ptr = depth.ptr<short>(r);
                        for (int c = x1; c <= x2; ++c) {
                            short raw = row_ptr[c];
                            if (raw <= 0) continue;
                            depth_m = static_cast<float>(raw) * depth_scale;
                            if (depth_m >= 0.01f && depth_m <= 10.0f) {
                                sum_valid += depth_m;
                                ++count_valid;
                            }
                        }
                    }
                } else {
                    for (int r = y1; r <= y2; ++r) {
                        for (int c = x1; c <= x2; ++c) {
                            unsigned short raw = depth.at<unsigned short>(r, c);
                            if (raw == 0) continue;
                            depth_m = static_cast<float>(raw) * depth_scale;
                            if (depth_m >= 0.01f && depth_m <= 10.0f) {
                                sum_valid += depth_m;
                                ++count_valid;
                            }
                        }
                    }
                }

                return (count_valid > 0) ? (sum_valid / count_valid) : 0.0f;
            }

        }
    }
}
