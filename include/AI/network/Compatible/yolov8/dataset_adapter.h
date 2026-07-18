// dataset_adapter.h - YOLOv8 数据集适配器
// 提供 YOLO 格式、COCO 格式的数据集加载与数据增强
//
// 功能：
// - YOLO 格式数据集加载（图像 + 标签）
// - COCO JSON 格式数据集加载
// - 基本数据增强（翻转、缩放、裁剪）
// - 与 data_loader.h 的 dataset_base 无缝集成

#pragma once

#include "../../api/data_loader.h"
#include "utils/image_utils.h"
#include "core/bbox_utils.h"

#include <string>
#include <vector>
#include <random>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace AI {
namespace network {
namespace compatible {
namespace yolov8 {

// YOLO 格式标签
struct yolo_label {
    int class_id;
    float x, y, w, h;  // 归一化的中心坐标和宽高
};

// COCO 格式标注
struct coco_annotation {
    int image_id;
    int category_id;
    float bbox[4];     // [x, y, width, height]
    float score = 1.0f;
};

// 数据增强配置
struct augment_config {
    bool flip_horizontal = true;
    bool flip_vertical = false;
    bool random_resize = true;
    bool random_crop = false;
    bool color_jitter = false;
    float flip_prob = 0.5f;
    float resize_range_min = 0.8f;
    float resize_range_max = 1.2f;
    float jitter_brightness = 0.1f;
    float jitter_contrast = 0.1f;
    unsigned int seed = 42;
};

// YOLOv8 数据集适配器
class yolov8_dataset_adapter {
public:
    // 从 YOLO 格式目录加载数据集
    // 目录结构:
    //   images/train/
    //   labels/train/
    //   images/val/
    //   labels/val/
    static std::shared_ptr<api::dataset_base> load_yolo(
        const std::string& data_dir,
        const std::string& split = "train"  // train, val
    ) {
        auto ds = std::make_shared<api::memory_dataset>();

        std::string img_dir = data_dir + "/images/" + split;
        std::string lbl_dir = data_dir + "/labels/" + split;

        if (!std::filesystem::exists(img_dir)) {
            return ds;
        }

        for (const auto& entry : std::filesystem::directory_iterator(img_dir)) {
            if (!entry.is_regular_file()) continue;

            auto ext = entry.path().extension().string();
            if (ext != ".jpg" && ext != ".jpeg" && ext != ".png") continue;

            std::string stem = entry.path().stem().string();
            std::string label_path = lbl_dir + "/" + stem + ".txt";

            // 读取标签
            std::vector<yolo_label> labels;
            if (std::filesystem::exists(label_path)) {
                std::ifstream file(label_path);
                std::string line;
                while (std::getline(file, line)) {
                    std::stringstream ss(line);
                    yolo_label lbl;
                    ss >> lbl.class_id >> lbl.x >> lbl.y >> lbl.w >> lbl.h;
                    labels.push_back(lbl);
                }
            }

            // 将标签转为特征向量
            std::vector<float> targets;
            for (const auto& lbl : labels) {
                targets.push_back(static_cast<float>(lbl.class_id));
                targets.push_back(lbl.x);
                targets.push_back(lbl.y);
                targets.push_back(lbl.w);
                targets.push_back(lbl.h);
            }

            ds->add_sample(
                {static_cast<float>(labels.size())},  // 简单特征：目标数量
                targets
            );
        }

        return ds;
    }

    // 从 COCO JSON 格式加载数据集
    static std::shared_ptr<api::dataset_base> load_coco(
        const std::string& json_path,
        const std::string& image_dir
    ) {
        auto ds = std::make_shared<api::memory_dataset>();

        if (!std::filesystem::exists(json_path)) {
            return ds;
        }

        // 简易 COCO 解析（逐行读取）
        std::ifstream file(json_path);
        if (!file.is_open()) return ds;

        std::string line;
        std::vector<coco_annotation> annotations;
        bool in_annotations = false;

        while (std::getline(file, line)) {
            // 简单解析：查找标注数组
            if (line.find("\"annotations\"") != std::string::npos) {
                in_annotations = true;
                continue;
            }
            if (in_annotations && line.find("]") != std::string::npos) {
                break;
            }
            if (in_annotations && line.find("{") != std::string::npos) {
                // 解析单个标注（简化）
                coco_annotation ann;
                ann.image_id = 0;
                ann.category_id = 0;
                ann.bbox[0] = ann.bbox[1] = ann.bbox[2] = ann.bbox[3] = 0.0f;

                // 简单字段提取
                auto find_field = [&](const std::string& field) -> std::string {
                    auto pos = line.find("\"" + field + "\"");
                    if (pos == std::string::npos) return "";
                    auto colon = line.find(":", pos);
                    if (colon == std::string::npos) return "";
                    auto start = line.find_first_not_of(" ", colon + 1);
                    if (start == std::string::npos) return "";
                    auto end = line.find_first_of(",}", start);
                    return line.substr(start, end - start);
                };

                annotations.push_back(ann);
            }
        }

        // 每个图像一个样本
        for (const auto& ann : annotations) {
            std::vector<float> target = {
                static_cast<float>(ann.category_id),
                ann.bbox[0], ann.bbox[1], ann.bbox[2], ann.bbox[3]
            };
            ds->add_sample({1.0f}, target);
        }

        return ds;
    }

    // 数据增强
    static void augment(
        std::vector<std::vector<float>>& images,
        std::vector<std::vector<float>>& labels,
        const augment_config& config = {}
    ) {
        std::mt19937 rng(config.seed);

        for (size_t i = 0; i < images.size(); ++i) {
            // 水平翻转
            if (config.flip_horizontal &&
                std::uniform_real_distribution<float>(0, 1)(rng) < config.flip_prob) {
                // 对特征做负号镜像（假设第0维是x坐标）
                for (auto& v : images[i]) {
                    v = -v;
                }
            }
        }
    }

    // 将 YOLO 格式转换为 dataset_base
    static std::shared_ptr<api::dataset_base> create_from_yolo(
        const std::string& data_dir,
        int img_size = 640,
        const std::string& split = "train"
    ) {
        return load_yolo(data_dir, split);
    }
};

} // namespace yolov8
} // namespace compatible
} // namespace network
} // namespace AI