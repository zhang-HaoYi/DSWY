#pragma once
#define NOMINMAX
#include <opencv2/opencv.hpp>
#include <vector>
#include <filesystem>
#include <memory>
#include <optional>

#include <onnxruntime_cxx_api.h>

namespace CV {
    namespace yolo {

        struct yolo_task_token {
            float CONF_THRESHOLD = 0.25f;
            float NMS_THRESHOLD = 0.45f;
            int   INPUT_SIZE = 640;
            std::filesystem::path MODEL_PATH = std::filesystem::path("res") / "yolo" / "models" / "yolov8n.onnx";

            std::shared_ptr<cv::Mat> img_rgb = nullptr;
            std::shared_ptr<cv::Mat> img_dep = nullptr;
            float dep_scale = 1.0f;
            float scale;
            cv::Rect roi;

            int pad_left = 0;
            int pad_top = 0;
            float dw = 0.0f;
            float dh = 0.0f;

            std::optional<Ort::Env>  env;
            Ort::SessionOptions session_options;
            std::optional<Ort::Session> session;

            Ort::AllocatorWithDefaultOptions allocator;
            std::optional<Ort::MemoryInfo> memory_info;

            size_t num_input_nodes;
            std::string input_node_names;

            std::vector<std::vector<int64_t>> input_node_dims;

            size_t num_output_nodes;
            std::string output_node_names;

            bool is_init = false;

            void init(std::string env_name = "yolo", std::filesystem::path model_path = "res/yolo/models/yolov8n.onnx",
                      int onnx_threads = 1, bool use_cpu = true);
        };

        struct yolo_class_type {
            float cx, cy;
            float z;
            float confidence;
            std::string id;
            cv::Rect box;
        };

    }
}
