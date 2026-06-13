#pragma once
#define NOMINMAX
#include <opencv2/opencv.hpp>
#include <vector>
#include <string>

#include "../../../message/print.hpp"

namespace CV {
    namespace yolo {
        namespace utils {

            struct detection_visual_info {
                cv::Rect box;
                float cx, cy;
                float z;
                std::string id;
                float confidence;
            };

            inline void visualize_detections(cv::Mat& img, const std::vector<detection_visual_info>& detections, bool log_enable = false) {
                int orig_w = img.cols;
                int orig_h = img.rows;

                for (size_t i = 0; i < detections.size(); ++i) {
                    const auto& det = detections[i];
                    cv::Rect box = det.box;

                    int box_x2 = static_cast<int>(box.x + box.width);
                    int box_y2 = static_cast<int>(box.y + box.height);
                    box.x = std::max(0, std::min(box.x, orig_w));
                    box.y = std::max(0, std::min(box.y, orig_h));
                    box_x2 = std::max(0, std::min(box_x2, orig_w));
                    box_y2 = std::max(0, std::min(box_y2, orig_h));

                    cv::rectangle(img, cv::Point(box.x, box.y), cv::Point(box_x2, box_y2), cv::Scalar(0, 255, 0), 2);

                    std::string label = det.id + " " + std::to_string(static_cast<int>(det.confidence * 100)) + "%";

                    int baseline = 0;
                    cv::Size text_size = cv::getTextSize(label, cv::FONT_HERSHEY_SIMPLEX, 0.5, 1, &baseline);

                    cv::rectangle(img,
                                  cv::Point(box.x, box.y - text_size.height - baseline),
                                  cv::Point(box.x + text_size.width, box.y),
                                  cv::Scalar(0, 255, 0), cv::FILLED);

                    cv::putText(img, label,
                                cv::Point(box.x, box.y - baseline),
                                cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(0, 0, 0), 1);

                    cv::circle(img, cv::Point(static_cast<int>(det.cx), static_cast<int>(det.cy)), 3, cv::Scalar(0, 0, 255), -1);

                    cv::putText(img, std::to_string(int(det.cx)) + "," + std::to_string(int(det.cy)) + "," + std::to_string(det.z) + "cm",
                                cv::Point(static_cast<int>(det.cx), static_cast<int>(det.cy)), cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(0, 0, 255), 1);

                    if (log_enable) {
                        print(MES::_log, "<CV_yolo> 在[" + std::to_string(box.x) + "," + std::to_string(box.y) + "，深度" + std::to_string(det.z) + "]处检测到[" + det.id + "], 置信度" + std::to_string(int(det.confidence * 100)) + " % ");
                    }
                }
            }

        }
    }
}
