#pragma once
#define NOMINMAX
#include <opencv2/opencv.hpp>
#include <vector>
#include <algorithm>
#include <cmath>

#include "../../../../message/print.hpp"
#include "../../yolo_types.h"
#include "../../yolo_types_impl.h"

namespace CV {
    namespace yolo {
        namespace analysis {
            namespace v8 {

                inline std::vector<yolo_class_type> analysis_v8(yolo_task_token& token,
                                                                const std::vector<Ort::Value>& output_tensors,
                                                                const std::vector<std::string>& class_names,
                                                                bool show = false) {
                    if (output_tensors.empty()) {
                        print(MES::_err, "<CV_yolo> 模型输出为空");
                        return std::vector<yolo_class_type>();
                    }

                    const Ort::Value& output_tensor = output_tensors.front();
                    auto output_shape = output_tensor.GetTensorTypeAndShapeInfo().GetShape();
                    const int batch_size = static_cast<int>(output_shape[0]);
                    const int num_features = static_cast<int>(output_shape[1]);
                    const int num_boxes = static_cast<int>(output_shape[2]);
                    const int num_classes = num_features - 4;

                    auto& output = output_tensors[0];
                    const float* output_data = output.GetTensorData<float>();

                    if (MES::get_log_enable()) {
                        print(MES::_log, "<CV_yolo> 模型最终输出形状: [" + std::to_string(batch_size) +
                              "," + std::to_string(num_features) + "," + std::to_string(num_boxes) +
                              "] 总元素数: " + std::to_string(batch_size * num_features * num_boxes));
                        print(MES::_log, "<CV_yolo> 预期形状: [1,84,8400] 总元素数: 705600");

                        if (batch_size != 1 || num_features != 84 || num_boxes != 8400) {
                            print(MES::_war, "<CV_yolo> 输出形状不是预期的 [1,84,8400]，实际为 [" +
                                  std::to_string(batch_size) + "," + std::to_string(num_features) + "," + std::to_string(num_boxes) + "]");
                        }
                    }

                    std::vector<cv::Rect> boxes;
                    std::vector<float> scores;
                    std::vector<int> class_ids;

                    for (int i = 0; i < num_boxes; ++i) {
                        float cx = output_data[0 * num_boxes + i];
                        float cy = output_data[1 * num_boxes + i];
                        float w = output_data[2 * num_boxes + i];
                        float h = output_data[3 * num_boxes + i];

                        float max_conf = 0.0f;
                        int max_id = -1;

                        for (size_t j = 0; j < num_classes; ++j) {
                            float conf = output_data[(4 + j) * num_boxes + i];
                            if (conf > max_conf) {
                                max_conf = conf;
                                max_id = static_cast<int>(j);
                            }
                        }
                        if (max_conf < token.CONF_THRESHOLD) continue;

                        float cx_unpad = cx - static_cast<float>(token.pad_left);
                        float cy_unpad = cy - static_cast<float>(token.pad_top);

                        float cx_img = cx_unpad / token.scale;
                        float cy_img = cy_unpad / token.scale;
                        float width_img = w / token.scale;
                        float height_img = h / token.scale;

                        float x = cx_img - width_img / 2.0f;
                        float y = cy_img - height_img / 2.0f;
                        float width = width_img;
                        float height = height_img;

                        float x_clipped = std::max(x, 0.0f);
                        float y_clipped = std::max(y, 0.0f);
                        float x2_clipped = std::min(x + width, static_cast<float>(token.img_rgb->cols));
                        float y2_clipped = std::min(y + height, static_cast<float>(token.img_rgb->rows));

                        if (x2_clipped <= x_clipped || y2_clipped <= y_clipped) {
                            continue;
                        }

                        x = x_clipped;
                        y = y_clipped;
                        width = x2_clipped - x_clipped;
                        height = y2_clipped - y_clipped;

                        if (width < 1.0f) width = 1.0f;
                        if (height < 1.0f) height = 1.0f;

                        boxes.emplace_back(cv::Point2i(static_cast<int>(x), static_cast<int>(y)),
                                           cv::Size2i(static_cast<int>(width), static_cast<int>(height)));
                        scores.push_back(max_conf);
                        class_ids.push_back(max_id);
                    }

                    std::vector<int> indices;
                    cv::dnn::NMSBoxes(boxes, scores, token.CONF_THRESHOLD, token.NMS_THRESHOLD, indices);

                    std::vector<yolo_class_type> result;
                    yolo_class_type type;

                    int& orig_h = token.img_rgb->rows;
                    int& orig_w = token.img_rgb->cols;

                    const int half_win = 2;
                    int cx_int, cy_int;
                    int x1, x2, y1, y2;
                    int roi_width, roi_height;
                    int depth_type;
                    const float depth_scale = (token.dep_scale > 0.0f) ? token.dep_scale : 0.001f;
                    float sum_valid;
                    int count_valid;
                    float depth_m;

                    for (int idx : indices) {
                        cv::Rect box = boxes[idx];
                        [[maybe_unused]] float confidence = scores[idx];
                        int class_id = class_ids[idx];

                        box = box & cv::Rect(0, 0, orig_w, orig_h);

                        type.box = box;
                        type.cx = (box.x + box.width / 2.0f);
                        type.cy = (box.y + box.height / 2.0f);
                        type.id = class_names[class_id];
                        type.confidence = scores[idx];

                        if (token.img_dep && !token.img_dep->empty()) {
                            print(MES::_log, "<CV_yolo> 存在深度图，读取深度（单位：米）");
                            const cv::Mat& depth = *token.img_dep;
                            cx_int = static_cast<int>(type.cx);
                            cy_int = static_cast<int>(type.cy);

                            type.z = 0.0f;

                            if (depth.empty() || cx_int < 0 || cx_int >= depth.cols || cy_int < 0 || cy_int >= depth.rows) {
                                type.z = 0.0f;
                                continue;
                            }

                            x1 = std::max(cx_int - half_win, 0);
                            y1 = std::max(cy_int - half_win, 0);
                            x2 = std::min(cx_int + half_win, depth.cols - 1);
                            y2 = std::min(cy_int + half_win, depth.rows - 1);
                            roi_width = x2 - x1 + 1;
                            roi_height = y2 - y1 + 1;

                            sum_valid = 0.0f;
                            count_valid = 0;

                            depth_type = depth.type();
                            if (depth_type == CV_16U) {
                                const unsigned short* row_ptr;
                                for (int r = y1; r <= y2; ++r) {
                                    row_ptr = depth.ptr<unsigned short>(r);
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
                                const float* row_ptr;
                                for (int r = y1; r <= y2; ++r) {
                                    row_ptr = depth.ptr<float>(r);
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
                                const short* row_ptr;
                                for (int r = y1; r <= y2; ++r) {
                                    row_ptr = depth.ptr<short>(r);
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

                            if (count_valid > 0) {
                                type.z = sum_valid / count_valid;
                            } else {
                                type.z = 0.0f;
                            }
                        }
                        result.push_back(type);
                    }

                    if (MES::get_log_enable() || show) {
                        cv::Mat img_rgb = token.img_rgb->clone();
                        for (size_t i = 0; i < result.size(); ++i) {
                            const auto& detected_type = result[i];
                            cv::Rect box = detected_type.box;

                            int box_x2 = static_cast<int>(box.x + box.width);
                            int box_y2 = static_cast<int>(box.y + box.height);
                            box.x = std::max(0, std::min(box.x, orig_w));
                            box.y = std::max(0, std::min(box.y, orig_h));
                            box_x2 = std::max(0, std::min(box_x2, orig_w));
                            box_y2 = std::max(0, std::min(box_y2, orig_h));

                            cv::rectangle(img_rgb, cv::Point(box.x, box.y), cv::Point(box_x2, box_y2), cv::Scalar(0, 255, 0), 2);

                            std::string label = detected_type.id + " " + std::to_string(static_cast<int>(scores[i] * 100)) + "%";

                            int baseline = 0;
                            cv::Size text_size = cv::getTextSize(label, cv::FONT_HERSHEY_SIMPLEX, 0.5, 1, &baseline);

                            cv::rectangle(img_rgb,
                                          cv::Point(box.x, box.y - text_size.height - baseline),
                                          cv::Point(box.x + text_size.width, box.y),
                                          cv::Scalar(0, 255, 0), cv::FILLED);

                            cv::putText(img_rgb, label,
                                        cv::Point(box.x, box.y - baseline),
                                        cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(0, 0, 0), 1);

                            cv::circle(img_rgb, cv::Point(static_cast<int>(detected_type.cx), static_cast<int>(detected_type.cy)), 3, cv::Scalar(0, 0, 255), -1);

                            cv::putText(img_rgb, std::to_string(int(detected_type.cx)) + "," + std::to_string(int(detected_type.cy)) + "," + std::to_string(detected_type.z) + "cm",
                                        cv::Point(static_cast<int>(detected_type.cx), static_cast<int>(detected_type.cy)), cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(0, 0, 255), 1);

                            if (MES::get_log_enable()) {
                                print(MES::_log, "<CV_yolo> 在[" + std::to_string(box.x) + "," + std::to_string(box.y) + "，深度"+ std::to_string(result[i].z) + "]处检测到[" + detected_type.id + "], 置信度" + std::to_string(int(scores[i] * 100)) + " % ");
                            }
                        }

                        cv::imshow("result yolov_8", img_rgb);
                        cv::waitKey(1);
                    }

                    return result;
                }

            }
        }
    }
}
