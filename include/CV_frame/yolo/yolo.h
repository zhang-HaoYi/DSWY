#pragma once
#define NOMINMAX
#include <opencv2/opencv.hpp>
#include <vector>
#include <filesystem>
#include <memory>
#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <numeric>

#include "../../message/print.hpp"
#include "../../CV_frame/cv_frame.h"
#include "../../file/path.hpp"
#include "COCO_80.h"

#include <onnxruntime_cxx_api.h>

#include "yolo_types.h"
#include "yolo_types_impl.h"
#include "analysis/analysis.h"
#include "utils/utils.h"

namespace CV {
    namespace yolo {

        inline std::vector<Ort::Value> inference(yolo_task_token& token);

        inline std::vector<yolo_class_type> analysis_v8(yolo_task_token& token,
                                                        const std::vector<Ort::Value>& output_tensors,
                                                        const std::vector<std::string>& class_names,
                                                        bool show = false);

        static cv::Mat letterbox(yolo_task_token& token, int target_size);

        static cv::Mat letterbox(yolo_task_token& token, int target_size) {
            int h = token.img_rgb->rows;
            int w = token.img_rgb->cols;
            token.scale = std::min(static_cast<float>(target_size) / h, static_cast<float>(target_size) / w);

            int new_w = static_cast<int>(std::round(w * token.scale));
            int new_h = static_cast<int>(std::round(h * token.scale));

            token.dw = (target_size - new_w) / 2.0f;
            token.dh = (target_size - new_h) / 2.0f;

            cv::Mat resized;
            cv::resize(*token.img_rgb, resized, cv::Size(new_w, new_h), 0, 0, cv::INTER_LINEAR);

            cv::Mat padded = cv::Mat(target_size, target_size, CV_8UC3, cv::Scalar(114, 114, 114));
            int top = static_cast<int>(std::round(token.dh - 0.1f));
            int left = static_cast<int>(std::round(token.dw - 0.1f));

            token.pad_left = left;
            token.pad_top = top;

            resized.copyTo(padded(cv::Rect(left, top, new_w, new_h)));

            token.roi = cv::Rect(left, top, new_w, new_h);

            return padded;
        }

        inline std::vector<Ort::Value> inference(yolo_task_token& token) {
            if (token.is_init == false) {
                print(MES::_err, "<CV_yolo>  yolo_task_token 未初始化，请先调用 init()！");
                return std::vector<Ort::Value>();
            }

            if (!token.session.has_value()) {
                print(MES::_err, "<CV_yolo> ONNX Runtime session 未初始化，请先调用 init()！");
                return std::vector<Ort::Value>();
            }

            if (!token.img_rgb || token.img_rgb->empty()) {
                print(MES::_err, "<CV_yolo> 输入图像为空！");
                return std::vector<Ort::Value>();
            }

            cv::Mat input_img = letterbox(token, token.INPUT_SIZE);

            cv::Mat blob;
            cv::dnn::blobFromImage(input_img, blob, 1.0 / 255.0,
                                   cv::Size(token.INPUT_SIZE, token.INPUT_SIZE),
                                   cv::Scalar(),
                                   true, false, CV_32F);

            if (blob.type() != CV_32F) {
                print(MES::_err, "<CV_yolo> blob类型不是CV_32F，转换失败");
                return std::vector<Ort::Value>();
            }
            if (!blob.isContinuous()) {
                blob = blob.clone();
            }

            std::vector<Ort::Value> input_tensors;
            input_tensors.push_back(Ort::Value::CreateTensor<float>(
                *token.memory_info, blob.ptr<float>(), blob.total(),
                token.input_node_dims[0].data(), token.input_node_dims[0].size()
            ));

            std::vector<const char*> input_names = { token.input_node_names.c_str() };
            std::vector<const char*> output_names = { token.output_node_names.c_str() };

            std::vector<Ort::Value> output_tensors = token.session->Run(Ort::RunOptions{ nullptr },
                                                                        input_names.data(),
                                                                        input_tensors.data(),
                                                                        input_tensors.size(),
                                                                        output_names.data(),
                                                                        output_names.size());

            return output_tensors;
        }

        inline std::vector<yolo_class_type> analysis_v8(yolo_task_token& token,
                                                        const std::vector<Ort::Value>& output_tensors,
                                                        const std::vector<std::string>& class_names,
                                                        bool show) {
            return analysis::v8::analysis_v8(token, output_tensors, class_names, show);
        }

    }
}
