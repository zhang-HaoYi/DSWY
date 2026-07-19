// data_loader.h - 数据加载器与数据集接口
// 仿照PyTorch DataLoader风格设计
//
// 功能：
// - 数据集抽象接口
// - 批量数据加载
// - 数据打乱
// - 数据增强接口
// - 多线程加载

#pragma once

#include <vector>
#include <string>
#include <functional>
#include <random>
#include <memory>
#include <thread>
#include <mutex>
#include <queue>
#include <condition_variable>
#include <fstream>
#include <sstream>
#include <filesystem>
#include <unordered_map>

#include "message/print.hpp"
#include "parser/json/json_value.h"
#include "AI/network/api/ndjson_converter.h"

namespace AI {
namespace network {
namespace api {

// 数据样本
struct sample {
    std::vector<float> input;
    std::vector<float> target;
    int index = -1;
    std::string id;
};

// 数据集基类（抽象接口）
class dataset_base {
public:
    virtual ~dataset_base() = default;
    
    // 获取样本数量
    virtual size_t size() const = 0;
    
    // 获取单个样本
    virtual sample get(size_t index) const = 0;
    
    // 获取输入维度
    virtual int input_dim() const = 0;
    
    // 获取输出维度
    virtual int output_dim() const = 0;
    
    // 获取所有输入
    virtual std::vector<std::vector<float>> get_all_inputs() const {
        std::vector<std::vector<float>> inputs;
        for (size_t i = 0; i < size(); ++i) {
            inputs.push_back(get(i).input);
        }
        return inputs;
    }
    
    // 获取所有目标
    virtual std::vector<std::vector<float>> get_all_targets() const {
        std::vector<std::vector<float>> targets;
        for (size_t i = 0; i < size(); ++i) {
            targets.push_back(get(i).target);
        }
        return targets;
    }
    
    // 子集（用于验证集划分）
    virtual std::unique_ptr<dataset_base> subset(
        size_t start, size_t end
    ) const = 0;
};

// 内存数据集
class memory_dataset : public dataset_base {
public:
    memory_dataset() = default;
    
    memory_dataset(
        const std::vector<std::vector<float>>& inputs,
        const std::vector<std::vector<float>>& targets
    ) : inputs_(inputs), targets_(targets) {}
    
    void add_sample(const std::vector<float>& input, 
                   const std::vector<float>& target) {
        inputs_.push_back(input);
        targets_.push_back(target);
    }
    
    size_t size() const override { return inputs_.size(); }
    
    sample get(size_t index) const override {
        sample s;
        s.input = inputs_[index];
        s.target = targets_[index];
        s.index = static_cast<int>(index);
        return s;
    }
    
    int input_dim() const override {
        return inputs_.empty() ? 0 : static_cast<int>(inputs_[0].size());
    }
    
    int output_dim() const override {
        return targets_.empty() ? 0 : static_cast<int>(targets_[0].size());
    }
    
    std::unique_ptr<dataset_base> subset(
        size_t start, size_t end
    ) const override {
        auto sub = std::make_unique<memory_dataset>();
        for (size_t i = start; i < end && i < inputs_.size(); ++i) {
            sub->add_sample(inputs_[i], targets_[i]);
        }
        return sub;
    }
    
private:
    std::vector<std::vector<float>> inputs_;
    std::vector<std::vector<float>> targets_;
};

// 数据增强函数类型
using augment_func = std::function<void(std::vector<float>&)>;

// 数据加载器配置
struct data_loader_config {
    int batch_size = 32;
    bool shuffle = true;
    bool drop_last = false;         // 是否丢弃最后不完整的批次
    int num_workers = 0;            // 工作线程数（0表示主线程）
    unsigned int random_seed = 42;
    augment_func augment = nullptr; // 数据增强函数
};

// 批次数据
struct batch {
    std::vector<std::vector<float>> inputs;
    std::vector<std::vector<float>> targets;
    std::vector<int> indices;
    int batch_index = -1;
    
    // 转换为连续内存（用于GPU传输）
    std::vector<float> flatten_inputs() const {
        std::vector<float> flat;
        for (const auto& inp : inputs) {
            flat.insert(flat.end(), inp.begin(), inp.end());
        }
        return flat;
    }
    
    std::vector<float> flatten_targets() const {
        std::vector<float> flat;
        for (const auto& tgt : targets) {
            flat.insert(flat.end(), tgt.begin(), tgt.end());
        }
        return flat;
    }
    
    size_t size() const { return inputs.size(); }
};

// 数据加载器（仿PyTorch DataLoader）
class data_loader {
public:
    data_loader(
        std::shared_ptr<dataset_base> dataset,
        const data_loader_config& config = {}
    ) : dataset_(dataset), config_(config) {
        indices_.resize(dataset_->size());
        for (size_t i = 0; i < dataset_->size(); ++i) {
            indices_[i] = static_cast<int>(i);
        }
        
        rng_.seed(config_.random_seed);
        
        if (config_.shuffle) {
            shuffle();
        }
    }
    
    // 获取批次数量
    size_t num_batches() const {
        size_t n = dataset_->size() / config_.batch_size;
        if (!config_.drop_last && 
            dataset_->size() % config_.batch_size != 0) {
            ++n;
        }
        return n;
    }
    
    // 获取数据集大小
    size_t size() const { return dataset_->size(); }
    
    // 获取批次大小
    int batch_size() const { return config_.batch_size; }
    
    // 打乱数据
    void shuffle() {
        std::shuffle(indices_.begin(), indices_.end(), rng_);
    }
    
    // 重置（重新打乱）
    void reset() {
        current_batch_ = 0;
        if (config_.shuffle) {
            shuffle();
        }
    }
    
    // 获取下一个批次
    batch next() {
        batch b;
        
        if (current_batch_ >= num_batches()) {
            return b;
        }
        
        size_t start = current_batch_ * config_.batch_size;
        size_t end = std::min(start + config_.batch_size, dataset_->size());
        
        // 处理最后一个不完整批次
        if (config_.drop_last && 
            end - start < static_cast<size_t>(config_.batch_size)) {
            return b;
        }
        
        b.batch_index = current_batch_;
        
        for (size_t i = start; i < end; ++i) {
            size_t idx = indices_[i];
            sample s = dataset_->get(idx);
            
            // 应用数据增强
            if (config_.augment) {
                config_.augment(s.input);
            }
            
            b.inputs.push_back(s.input);
            b.targets.push_back(s.target);
            b.indices.push_back(static_cast<int>(idx));
        }
        
        ++current_batch_;
        return b;
    }
    
    // 迭代访问
    class iterator {
    public:
        iterator(data_loader* loader, size_t batch_idx)
            : loader_(loader), batch_idx_(batch_idx) {}
        
        batch operator*() {
            loader_->current_batch_ = static_cast<int>(batch_idx_);
            return loader_->next();
        }
        
        iterator& operator++() {
            ++batch_idx_;
            return *this;
        }
        
        bool operator!=(const iterator& other) const {
            return batch_idx_ != other.batch_idx_;
        }
        
    private:
        data_loader* loader_;
        size_t batch_idx_;
    };
    
    // 迭代器接口
    iterator begin() {
        reset();
        return iterator(this, 0);
    }
    
    iterator end() {
        return iterator(this, num_batches());
    }
    
    // 获取所有批次（用于预加载）
    std::vector<batch> get_all_batches() {
        std::vector<batch> batches;
        reset();
        for (size_t i = 0; i < num_batches(); ++i) {
            batches.push_back(next());
        }
        return batches;
    }
    
    // 划分验证集
    std::pair<std::unique_ptr<data_loader>, std::unique_ptr<data_loader>>
    split(float val_ratio = 0.2f) {
        size_t val_size = static_cast<size_t>(dataset_->size() * val_ratio);
        size_t train_size = dataset_->size() - val_size;
        
        auto train_dataset = dataset_->subset(0, train_size);
        auto val_dataset = dataset_->subset(train_size, dataset_->size());
        
        auto train_loader = std::make_unique<data_loader>(
            std::shared_ptr<dataset_base>(train_dataset.release()),
            config_
        );
        auto val_loader = std::make_unique<data_loader>(
            std::shared_ptr<dataset_base>(val_dataset.release()),
            config_
        );
        
        return {std::move(train_loader), std::move(val_loader)};
    }
    
private:
    std::shared_ptr<dataset_base> dataset_;
    data_loader_config config_;
    std::vector<int> indices_;
    std::mt19937 rng_;
    int current_batch_ = 0;
};

// 数据集工具函数
namespace dataset_utils {

// 划分数据集
inline std::pair<std::vector<std::vector<float>>, std::vector<std::vector<float>>>
split_inputs(
    const std::vector<std::vector<float>>& inputs,
    float ratio = 0.2f
) {
    size_t split_idx = static_cast<size_t>(inputs.size() * (1.0f - ratio));
    
    std::vector<std::vector<float>> first(inputs.begin(), inputs.begin() + split_idx);
    std::vector<std::vector<float>> second(inputs.begin() + split_idx, inputs.end());
    
    return {first, second};
}

// 归一化数据
inline void normalize(
    std::vector<std::vector<float>>& data,
    float mean = 0.0f,
    float std = 1.0f
) {
    for (auto& sample : data) {
        for (auto& val : sample) {
            val = (val - mean) / std;
        }
    }
}

// 计算均值和标准差
inline std::pair<float, float> compute_mean_std(
    const std::vector<std::vector<float>>& data
) {
    float sum = 0.0f;
    size_t count = 0;
    
    for (const auto& sample : data) {
        for (float val : sample) {
            sum += val;
            ++count;
        }
    }
    
    float mean = sum / count;
    
    float sq_sum = 0.0f;
    for (const auto& sample : data) {
        for (float val : sample) {
            float diff = val - mean;
            sq_sum += diff * diff;
        }
    }
    
    float std = std::sqrt(sq_sum / count);
    
    return {mean, std};
}

// 打乱数据
inline void shuffle_data(
    std::vector<std::vector<float>>& inputs,
    std::vector<std::vector<float>>& targets,
    unsigned int seed = 42
) {
    std::mt19937 rng(seed);
    size_t n = inputs.size();
    
    for (size_t i = n - 1; i > 0; --i) {
        std::uniform_int_distribution<size_t> dist(0, i);
        size_t j = dist(rng);
        
        std::swap(inputs[i], inputs[j]);
        std::swap(targets[i], targets[j]);
    }
}

} // namespace dataset_utils

// ========== P1 扩展：数据集格式枚举与统一加载器 ==========

// 数据集格式枚举
enum class dataset_format {
    CSV,        // CSV 文件
    YOLO,       // YOLO 格式（图像 + 标注）
    COCO,       // COCO JSON 格式
    MNIST,      // MNIST 二进制格式
    MEMORY,     // 内存生成（xor/spiral/sin/circle）
    JSONL,      // JSON Lines 格式（Ultralytics NDJSON 等）
    NDJSON      // NDJSON 格式（JSONL 别名，语义等同）
};

// 数据集配置
struct dataset_config {
    std::string path;
    dataset_format format = dataset_format::MEMORY;
    std::string dataset_type = "xor";    // xor, spiral, sin, circle（MEMORY 时有效）
    bool shuffle = true;
    float val_ratio = 0.0f;              // 验证集比例，0 表示不划分
    std::vector<int> target_classes;     // 目标类别（YOLO/COCO 时有效）
    std::string annotation_file;         // 标注文件路径（COCO 时有效）
    std::string image_dir;               // 图像目录（YOLO/COCO 时有效）
    int batch_size = 32;
    unsigned int seed = 42;
    bool download_images = true;         // NDJSON/JSONL 时是否下载远程图像
};

// 图像数据集（用于 CNN/YOLO）
struct image_dataset {
    std::vector<std::string> image_paths;
    std::vector<std::vector<float>> labels;   // 边界框/类别
    std::vector<std::string> class_names;
    
    size_t size() const { return image_paths.size(); }
    bool empty() const { return image_paths.empty(); }
};

// 数据集加载器（统一入口，支持多种格式）
class dataset_loader {
public:
    // 从文件加载数据集
    static std::shared_ptr<dataset_base> load(
        const std::string& path,
        dataset_format format,
        const dataset_config& config = {}
    ) {
        switch (format) {
            case dataset_format::CSV:
                return load_csv(path, config);
            case dataset_format::YOLO:
                // YOLO 格式返回 image_dataset，需通过适配器转换
                return nullptr;
            case dataset_format::COCO:
                return load_coco(path, config);
            case dataset_format::MNIST:
                return load_mnist(path, config);
            case dataset_format::JSONL:
            case dataset_format::NDJSON:
                return load_ndjson(path, config);
            default:
                return nullptr;
        }
    }

    // 生成内置数据集
    static std::shared_ptr<dataset_base> generate(
        const std::string& type,  // xor, spiral, sin, circle
        const dataset_config& config = {}
    ) {
        auto ds = std::make_shared<memory_dataset>();
        std::mt19937 rng(config.seed);
        const int samples = 1000;

        if (type == "xor") {
            // XOR 数据集：两个二进制输入，输出异或结果
            std::uniform_real_distribution<float> dist(0.0f, 1.0f);
            for (int i = 0; i < samples; ++i) {
                float x = dist(rng) > 0.5f ? 1.0f : 0.0f;
                float y = dist(rng) > 0.5f ? 1.0f : 0.0f;
                float target = (x != y) ? 1.0f : 0.0f;
                ds->add_sample({x, y}, {target});
            }
        } else if (type == "spiral") {
            // 螺旋数据集：多类螺旋分布
            std::normal_distribution<float> noise(0.0f, 0.1f);
            int num_classes = 3;
            int per_class = 200;
            for (int c = 0; c < num_classes; ++c) {
                for (int i = 0; i < per_class; ++i) {
                    float t = static_cast<float>(i) / per_class;
                    float angle = t * 4.0f * 3.14159f + c * 2.0f * 3.14159f / num_classes;
                    float r = t + 0.1f;
                    float x = r * std::sin(angle) + noise(rng);
                    float y = r * std::cos(angle) + noise(rng);
                    std::vector<float> target(num_classes, 0.0f);
                    target[c] = 1.0f;
                    ds->add_sample({x, y}, target);
                }
            }
        } else if (type == "sin") {
            // 正弦数据集：回归
            std::uniform_real_distribution<float> dist(-3.0f, 3.0f);
            for (int i = 0; i < samples; ++i) {
                float x = dist(rng);
                ds->add_sample({x}, {std::sin(x)});
            }
        } else if (type == "circle") {
            // 圆形数据集：点在圆内/外二分类
            std::uniform_real_distribution<float> dist(-2.0f, 2.0f);
            for (int i = 0; i < samples; ++i) {
                float x = dist(rng);
                float y = dist(rng);
                bool inside = (x * x + y * y) < 1.0f;
                ds->add_sample({x, y}, {inside ? 1.0f : 0.0f});
            }
        }

        return ds;
    }

    // 加载图像数据集
    static image_dataset load_image_dataset(
        const std::string& path,
        dataset_format format  // YOLO, COCO
    ) {
        image_dataset ds;
        // TODO: 实现 YOLO/COCO 格式加载
        return ds;
    }

private:
    // CSV 格式加载
    static std::shared_ptr<dataset_base> load_csv(
        const std::string& path,
        const dataset_config& config
    ) {
        auto ds = std::make_shared<memory_dataset>();
        std::ifstream file(path);
        if (!file.is_open()) return ds;

        std::string line;
        while (std::getline(file, line)) {
            std::stringstream ss(line);
            std::vector<float> values;
            std::string token;
            while (std::getline(ss, token, ',')) {
                values.push_back(std::stof(token));
            }
            if (values.size() >= 2) {
                std::vector<float> input(values.begin(), values.end() - 1);
                std::vector<float> target = {values.back()};
                ds->add_sample(input, target);
            }
        }
        return ds;
    }

    // MNIST 格式加载
    static std::shared_ptr<dataset_base> load_mnist(
        const std::string& path,
        const dataset_config& config
    ) {
        // TODO: 实现 MNIST 二进制格式加载
        return nullptr;
    }

    // COCO 格式加载（基础版：每个标注一个 sample）
    // input  = [image_id, width, height]
    // target = [category_id, x_min, y_min, bbox_w, bbox_h]
    // 注：图像像素数据需通过 image_dataset 接口加载，此处仅返回标注信息
    static std::shared_ptr<dataset_base> load_coco(
        const std::string& path,
        const dataset_config& config
    ) {
        auto ds = std::make_shared<memory_dataset>();
        if (!std::filesystem::exists(path)) {
            print(MES::_err, "COCO 标注文件不存在: " + path);
            return ds;
        }

        // 读取整个文件
        std::ifstream ifs(path, std::ios::binary);
        if (!ifs.is_open()) {
            print(MES::_err, "无法打开 COCO 标注文件: " + path);
            return ds;
        }
        std::string content((std::istreambuf_iterator<char>(ifs)),
                             std::istreambuf_iterator<char>());

        auto root = parser::json::json_value::parse(content);
        if (root.is_null() || !root.is_object()) {
            print(MES::_err, "COCO JSON 解析失败: " + path);
            return ds;
        }

        // 建立 image_id -> (width, height) 映射
        std::unordered_map<int, std::pair<int, int>> img_size;
        const auto& images = root["images"];
        if (images.is_array()) {
            for (const auto& im : images.as_array()) {
                if (!im.is_object()) continue;
                int id = im["id"].is_number() ? static_cast<int>(im["id"].as_number()) : 0;
                int w = im["width"].is_number() ? static_cast<int>(im["width"].as_number()) : 0;
                int h = im["height"].is_number() ? static_cast<int>(im["height"].as_number()) : 0;
                img_size[id] = {w, h};
            }
        }

        // 遍历 annotations，每个生成一个 sample
        const auto& anns = root["annotations"];
        if (anns.is_array()) {
            for (const auto& ann : anns.as_array()) {
                if (!ann.is_object()) continue;
                int image_id = ann["image_id"].is_number() ?
                    static_cast<int>(ann["image_id"].as_number()) : 0;
                int cat_id = ann["category_id"].is_number() ?
                    static_cast<int>(ann["category_id"].as_number()) : 0;

                const auto& bbox = ann["bbox"];
                if (!bbox.is_array() || bbox.size() < 4) continue;

                auto it = img_size.find(image_id);
                int w = (it != img_size.end()) ? it->second.first : 0;
                int h = (it != img_size.end()) ? it->second.second : 0;

                std::vector<float> input = {
                    static_cast<float>(image_id),
                    static_cast<float>(w),
                    static_cast<float>(h)
                };
                std::vector<float> target = {
                    static_cast<float>(cat_id),
                    static_cast<float>(bbox[0].as_number()),
                    static_cast<float>(bbox[1].as_number()),
                    static_cast<float>(bbox[2].as_number()),
                    static_cast<float>(bbox[3].as_number())
                };
                ds->add_sample(input, target);
            }
        }

        print(MES::_inf, "COCO 加载完成: " + std::to_string(ds->size()) + " 个标注");
        return ds;
    }

    // NDJSON/JSONL 格式加载
    // 1. 调用 ndjson_converter 智能转换（带缓存）得到 COCO 标注文件路径
    // 2. 委托 load_coco 加载转换后的 COCO 数据集
    static std::shared_ptr<dataset_base> load_ndjson(
        const std::string& path,
        const dataset_config& config
    ) {
        auto result = ndjson_converter::load_or_convert(
            std::filesystem::path(path), config.download_images);
        if (!result.ok()) {
            print(MES::_err, "NDJSON 转换失败: " + result.error_string());
            return nullptr;
        }
        // 转换成功，加载生成的 COCO 数据集
        return load_coco(result.value().string(), config);
    }
};

} // namespace api
} // namespace network
} // namespace AI
