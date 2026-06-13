// yolo_dataset.h - YOLO 格式数据集加载器
// 支持 YOLOv5/v8 格式的数据集加载
//
// 功能：
// - 解析 YOLO YAML 配置文件
// - 加载图像和标注
// - 数据预处理
// - Batch 采样

#pragma once

#include <vector>
#include <string>
#include <fstream>
#include <sstream>
#include <filesystem>
#include <unordered_map>
#include <random>
#include <algorithm>
#include <cmath>

#ifdef CV_FRAME_ENABLED
#include <opencv2/opencv.hpp>
#endif

namespace AI {
namespace network {
namespace api {

// ========== YOLO 标注结构 ==========

// 单个边界框标注
struct yolo_bbox {
    int class_id = 0;           // 类别 ID
    float x_center = 0.0f;      // 中心点 X（归一化）
    float y_center = 0.0f;      // 中心点 Y（归一化）
    float width = 0.0f;         // 宽度（归一化）
    float height = 0.0f;        // 高度（归一化）

    // 转换为 [x1, y1, x2, y2] 格式（归一化）
    std::vector<float> to_xyxy() const {
        return {
            x_center - width / 2,
            y_center - height / 2,
            x_center + width / 2,
            y_center + height / 2
        };
    }

    // 从 [x1, y1, x2, y2] 格式创建
    static yolo_bbox from_xyxy(int cls, float x1, float y1, float x2, float y2) {
        yolo_bbox bbox;
        bbox.class_id = cls;
        bbox.x_center = (x1 + x2) / 2;
        bbox.y_center = (y1 + y2) / 2;
        bbox.width = x2 - x1;
        bbox.height = y2 - y1;
        return bbox;
    }
};

// 单个图像样本
struct yolo_sample {
    std::string image_path;                 // 图像路径
    std::vector<yolo_bbox> bboxes;          // 边界框标注
    int width = 0;                          // 图像宽度
    int height = 0;                         // 图像高度

    bool empty() const { return image_path.empty(); }
    size_t num_objects() const { return bboxes.size(); }
};

// ========== YOLO 数据集配置 ==========

// YOLO 数据集 YAML 配置
struct yolo_dataset_config {
    std::string path;                       // 数据集根路径
    std::string train_dir = "images";       // 训练集图像目录
    std::string val_dir = "images";         // 验证集图像目录
    std::string test_dir = "images";        // 测试集图像目录
    int num_classes = 0;                    // 类别数
    std::vector<std::string> class_names;   // 类别名称列表
    std::unordered_map<int, std::string> class_id_to_name;  // ID -> 名称映射
    std::unordered_map<std::string, int> class_name_to_id;  // 名称 -> ID 映射

    bool valid() const { return !path.empty() && num_classes > 0; }
};

// ========== YOLO YAML 配置解析器 ==========

class yolo_yaml_parser {
public:
    // 解析 YAML 配置文件
    static yolo_dataset_config parse(const std::string& yaml_path) {
        yolo_dataset_config config;

        std::ifstream file(yaml_path);
        if (!file.is_open()) {
            return config;
        }

        // 获取配置文件所在目录作为基准路径
        std::filesystem::path yaml_dir = std::filesystem::path(yaml_path).parent_path();

        std::string line;
        while (std::getline(file, line)) {
            // 跳过注释和空行
            if (line.empty() || line[0] == '#') continue;

            // 去除前后空格
            line = trim(line);

            // 解析键值对
            size_t colon_pos = line.find(':');
            if (colon_pos == std::string::npos) continue;

            std::string key = trim(line.substr(0, colon_pos));
            std::string value = trim(line.substr(colon_pos + 1));

            if (key == "path") {
                // path 字段指定数据集根目录
                std::filesystem::path dataset_path(value);
                if (dataset_path.is_relative()) {
                    // 相对路径：相对于 YAML 文件所在目录
                    config.path = std::filesystem::absolute(yaml_dir / dataset_path).string();
                } else {
                    config.path = value;
                }
                // 如果路径不存在，尝试使用 YAML 文件所在目录
                if (!std::filesystem::exists(config.path)) {
                    config.path = yaml_dir.string();
                }
            } else if (key == "train") {
                config.train_dir = value;
            } else if (key == "val") {
                config.val_dir = value;
            } else if (key == "test") {
                config.test_dir = value;
            } else if (key == "nc") {
                config.num_classes = std::stoi(value);
            } else if (key == "names") {
                // names 字段后面跟着类别定义
                // 继续读取后续行直到遇到非数字开头的行或文件结束
                while (std::getline(file, line)) {
                    line = trim(line);
                    if (line.empty() || line[0] == '#') continue;

                    // 检查是否是类别定义（数字开头）
                    if (std::isdigit(line[0])) {
                        size_t pos = line.find(':');
                        if (pos != std::string::npos) {
                            int class_id = std::stoi(trim(line.substr(0, pos)));
                            std::string class_name = trim(line.substr(pos + 1));
                            config.class_names.push_back(class_name);
                            config.class_id_to_name[class_id] = class_name;
                            config.class_name_to_id[class_name] = class_id;
                        }
                    } else {
                        // 不是类别定义，可能是其他配置项
                        // 解析这一行的键值对
                        size_t pos = line.find(':');
                        if (pos != std::string::npos) {
                            std::string k = trim(line.substr(0, pos));
                            std::string v = trim(line.substr(pos + 1));
                            if (k == "nc") {
                                config.num_classes = std::stoi(v);
                            }
                            // 可以添加其他配置项的处理
                        }
                        // 继续读取，不跳出
                    }
                }
            } else if (std::isdigit(key[0])) {
                // 处理直接出现的类别定义（如 "0: apple"）
                size_t pos = line.find(':');
                if (pos != std::string::npos) {
                    int class_id = std::stoi(trim(line.substr(0, pos)));
                    std::string class_name = trim(line.substr(pos + 1));
                    config.class_names.push_back(class_name);
                    config.class_id_to_name[class_id] = class_name;
                    config.class_name_to_id[class_name] = class_id;
                }
            }
        }

        // 如果 path 为空，使用 YAML 文件所在目录
        if (config.path.empty()) {
            config.path = yaml_dir.string();
        }

        return config;
    }

private:
    // 去除字符串前后空格
    static std::string trim(const std::string& str) {
        size_t start = str.find_first_not_of(" \t\r\n");
        if (start == std::string::npos) return "";
        size_t end = str.find_last_not_of(" \t\r\n");
        return str.substr(start, end - start + 1);
    }
};

// ========== YOLO 标注文件解析器 ==========

class yolo_annotation_parser {
public:
    // 解析单个标注文件（TXT 格式）
    static std::vector<yolo_bbox> parse_file(const std::string& txt_path) {
        std::vector<yolo_bbox> bboxes;

        std::ifstream file(txt_path);
        if (!file.is_open()) {
            return bboxes;
        }

        std::string line;
        while (std::getline(file, line)) {
            if (line.empty()) continue;

            std::istringstream iss(line);
            yolo_bbox bbox;
            if (iss >> bbox.class_id >> bbox.x_center >> bbox.y_center >> bbox.width >> bbox.height) {
                bboxes.push_back(bbox);
            }
        }

        return bboxes;
    }

    // 保存标注到文件
    static bool save_file(const std::string& txt_path, const std::vector<yolo_bbox>& bboxes) {
        std::ofstream file(txt_path);
        if (!file.is_open()) {
            return false;
        }

        for (const auto& bbox : bboxes) {
            file << bbox.class_id << " "
                 << bbox.x_center << " "
                 << bbox.y_center << " "
                 << bbox.width << " "
                 << bbox.height << "\n";
        }

        return true;
    }
};

// ========== YOLO 数据集加载器 ==========

class yolo_dataset_loader {
public:
    // 从 YAML 配置文件加载数据集
    static std::vector<yolo_sample> load(
        const std::string& yaml_path,
        bool load_validation = false,
        int max_samples = -1  // -1 表示加载全部
    ) {
        std::vector<yolo_sample> samples;

        // 解析 YAML 配置
        auto config = yolo_yaml_parser::parse(yaml_path);
        if (!config.valid()) {
            return samples;
        }

        // 构建图像目录和标注目录路径
        std::filesystem::path dataset_path(config.path);
        std::string img_dir_name = load_validation ? config.val_dir : config.train_dir;
        std::filesystem::path images_dir = dataset_path / img_dir_name;
        std::filesystem::path labels_dir = dataset_path / "labels";

        // 检查目录是否存在
        if (!std::filesystem::exists(images_dir)) {
            // 尝试使用 images 子目录
            images_dir = dataset_path / "images";
            if (!std::filesystem::exists(images_dir)) {
                return samples;
            }
        }

        if (!std::filesystem::exists(labels_dir)) {
            return samples;
        }

        // 遍历图像文件
        int loaded_count = 0;
        for (const auto& entry : std::filesystem::directory_iterator(images_dir)) {
            if (!entry.is_regular_file()) continue;

            std::string img_path = entry.path().string();
            std::string ext = entry.path().extension().string();

            // 只处理图像文件
            if (ext != ".jpg" && ext != ".jpeg" && ext != ".png" && ext != ".bmp") {
                continue;
            }

            // 构建标注文件路径
            std::string img_stem = entry.path().stem().string();
            std::string txt_path = (labels_dir / (img_stem + ".txt")).string();

            // 创建样本
            yolo_sample sample;
            sample.image_path = img_path;

            // 加载标注
            if (std::filesystem::exists(txt_path)) {
                sample.bboxes = yolo_annotation_parser::parse_file(txt_path);
            }

#ifdef CV_FRAME_ENABLED
            // 获取图像尺寸
            cv::Mat img = cv::imread(img_path);
            if (!img.empty()) {
                sample.width = img.cols;
                sample.height = img.rows;
            }
#endif

            samples.push_back(sample);
            ++loaded_count;

            // 检查是否达到最大样本数
            if (max_samples > 0 && loaded_count >= max_samples) {
                break;
            }
        }

        return samples;
    }

    // 获取数据集统计信息
    static void print_stats(
        const std::vector<yolo_sample>& samples,
        const yolo_dataset_config& config
    ) {
        std::cout << "数据集统计:\n";
        std::cout << "  总样本数: " << samples.size() << "\n";

        // 统计每个类别的数量
        std::vector<int> class_counts(config.num_classes, 0);
        int total_objects = 0;

        for (const auto& sample : samples) {
            for (const auto& bbox : sample.bboxes) {
                if (bbox.class_id >= 0 && bbox.class_id < config.num_classes) {
                    ++class_counts[bbox.class_id];
                }
                ++total_objects;
            }
        }

        std::cout << "  总目标数: " << total_objects << "\n";
        std::cout << "  类别分布:\n";
        for (int i = 0; i < config.num_classes; ++i) {
            std::string name = (i < (int)config.class_names.size()) ? config.class_names[i] : std::to_string(i);
            std::cout << "    " << name << ": " << class_counts[i] << "\n";
        }
    }
};

// ========== YOLO 数据预处理 ==========

#ifdef CV_FRAME_ENABLED

class yolo_preprocessor {
public:
    // 预处理参数
    struct params {
        int target_size = 640;          // 目标尺寸
        bool normalize = true;          // 是否归一化到 [0, 1]
        std::vector<float> mean = {0.0f, 0.0f, 0.0f};    // 均值
        std::vector<float> std = {1.0f, 1.0f, 1.0f};     // 标准差
        bool to_rgb = true;             // BGR 转 RGB
    };

    // 预处理结果
    struct result {
        std::vector<float> tensor;      // 输出张量 (CHW)
        float scale;                    // 缩放比例
        int pad_x;                      // X 方向填充
        int pad_y;                      // Y 方向填充
        int orig_w;                     // 原始宽度
        int orig_h;                     // 原始高度
    };

    // 预处理单张图像
    static result preprocess(const cv::Mat& image, const params& p = {}) {
        result res;
        res.orig_w = image.cols;
        res.orig_h = image.rows;

        // 计算缩放比例（保持宽高比）
        res.scale = static_cast<float>(p.target_size) / std::max(image.cols, image.rows);

        int new_w = static_cast<int>(image.cols * res.scale);
        int new_h = static_cast<int>(image.rows * res.scale);

        // 缩放图像
        cv::Mat resized;
        cv::resize(image, resized, cv::Size(new_w, new_h));

        // 计算填充
        res.pad_x = (p.target_size - new_w) / 2;
        res.pad_y = (p.target_size - new_h) / 2;

        // 创建正方形画布并填充
        cv::Mat padded = cv::Mat::zeros(p.target_size, p.target_size, CV_8UC3);
        resized.copyTo(padded(cv::Rect(res.pad_x, res.pad_y, new_w, new_h)));

        // 转换为张量 (CHW 格式)
        int size = p.target_size * p.target_size;
        res.tensor.reserve(3 * size);

        for (int c = 0; c < 3; ++c) {
            int src_c = p.to_rgb ? (2 - c) : c;  // BGR -> RGB
            for (int h = 0; h < p.target_size; ++h) {
                for (int w = 0; w < p.target_size; ++w) {
                    float val = static_cast<float>(padded.at<cv::Vec3b>(h, w)[src_c]);
                    if (p.normalize) {
                        val = (val / 255.0f - p.mean[c]) / p.std[c];
                    }
                    res.tensor.push_back(val);
                }
            }
        }

        return res;
    }

    // 加载并预处理图像
    static result load_and_preprocess(
        const std::string& image_path,
        const params& p = {}
    ) {
        result res;
        cv::Mat image = cv::imread(image_path);
        if (image.empty()) {
            return res;
        }
        return preprocess(image, p);
    }

    // 将标注坐标从原图空间转换到模型空间
    static std::vector<yolo_bbox> transform_annotations(
        const std::vector<yolo_bbox>& bboxes,
        float scale,
        int pad_x,
        int pad_y,
        int target_size
    ) {
        std::vector<yolo_bbox> transformed;

        for (const auto& bbox : bboxes) {
            yolo_bbox new_bbox;
            new_bbox.class_id = bbox.class_id;

            // 归一化坐标 -> 像素坐标
            float x_center = bbox.x_center * target_size;
            float y_center = bbox.y_center * target_size;
            float width = bbox.width * target_size;
            float height = bbox.height * target_size;

            // 应用缩放和填充
            new_bbox.x_center = (x_center * scale + pad_x) / target_size;
            new_bbox.y_center = (y_center * scale + pad_y) / target_size;
            new_bbox.width = (width * scale) / target_size;
            new_bbox.height = (height * scale) / target_size;

            transformed.push_back(new_bbox);
        }

        return transformed;
    }
};

#endif // CV_FRAME_ENABLED

// ========== YOLO Batch 采样器 ==========

class yolo_batch_sampler {
public:
    // 构造函数
    yolo_batch_sampler(
        const std::vector<yolo_sample>& samples,
        int batch_size,
        bool shuffle = true,
        unsigned int seed = 42
    ) : samples_(samples), batch_size_(batch_size), shuffle_(shuffle), rng_(seed) {
        indices_.resize(samples_.size());
        for (size_t i = 0; i < samples_.size(); ++i) {
            indices_[i] = static_cast<int>(i);
        }
        if (shuffle_) {
            std::shuffle(indices_.begin(), indices_.end(), rng_);
        }
    }

    // 获取批次数量
    size_t num_batches() const {
        return (samples_.size() + batch_size_ - 1) / batch_size_;
    }

    // 获取数据集大小
    size_t size() const { return samples_.size(); }

    // 重置（重新打乱）
    void reset() {
        current_batch_ = 0;
        if (shuffle_) {
            std::shuffle(indices_.begin(), indices_.end(), rng_);
        }
    }

    // 获取下一个批次
    std::vector<yolo_sample> next() {
        std::vector<yolo_sample> batch;

        if (current_batch_ >= num_batches()) {
            return batch;
        }

        size_t start = current_batch_ * batch_size_;
        size_t end = std::min(start + batch_size_, samples_.size());

        for (size_t i = start; i < end; ++i) {
            batch.push_back(samples_[indices_[i]]);
        }

        ++current_batch_;
        return batch;
    }

    // 获取当前批次索引
    int current_batch_index() const { return current_batch_; }

private:
    const std::vector<yolo_sample>& samples_;
    int batch_size_;
    bool shuffle_;
    std::mt19937 rng_;
    std::vector<int> indices_;
    int current_batch_ = 0;
};

} // namespace api
} // namespace network
} // namespace AI
