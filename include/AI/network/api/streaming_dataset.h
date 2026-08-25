// streaming_dataset.h - 流式数据集（按需加载 + LRU 缓存）
//
// 功能：
// - 继承 dataset_base，在 get() 时按需加载 + letterbox 预处理
// - LRU 缓存避免重复磁盘 I/O
// - 内存峰值与 cache_size 成正比，不再一次性加载全量图像
// - 支持按 split 字段（train/val/test）过滤加载
//
// 注意：
// - 图像加载已全面迁移至 image_save_router（OpenCV 驱动），不再依赖 stb_image
// - 实现已分离到 src/ai_network/api/streaming_dataset.cpp

#pragma once

#include "AI/network/api/data_loader.h"

#include <array>
#include <filesystem>
#include <list>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

// 图像加载已全面迁移至 image_save_router（OpenCV 驱动），不再依赖 stb_image

namespace AI {
namespace network {
namespace api {

// COCO 图像信息（轻量结构，从 COCO JSON 解析）
struct coco_image_entry {
    int id = 0;
    std::string file_name;
    int width = 0, height = 0;
    std::string split;  // 数据集划分：train / val / test / 空（未标注）
    // 每个标注：[category_id, x_min, y_min, width, height]
    std::vector<std::array<float, 5>> boxes;
};

// 流式数据集：按需加载 + LRU 缓存
// 继承 dataset_base，可直接替换 memory_dataset 用于 data_loader
class streaming_dataset : public dataset_base {
public:
    // 构造函数
    // @param images     图像元数据列表（从 COCO JSON 加载）
    // @param images_dir 图像文件所在目录
    // @param img_size   letterbox 目标尺寸（正方形，如 640）
    // @param cache_size LRU 缓存容量（最大缓存图像数）
    streaming_dataset(
        const std::vector<coco_image_entry>& images,
        const std::filesystem::path& images_dir,
        int img_size = 640,
        size_t cache_size = 32
    ) : images_(images), images_dir_(images_dir), img_size_(img_size), cache_size_(cache_size) {}

    size_t size() const override { return images_.size(); }

    int input_dim() const override {
        return 3 * img_size_ * img_size_;
    }

    int output_dim() const override {
        return 5;  // [class_id, cx, cy, bw, bh]
    }

    // 获取单个样本（带 LRU 缓存）
    sample get(size_t index) const override;

    // 批量加载
    std::vector<sample> get_range(size_t start, size_t count) const;

    // 创建子集（共享缓存）
    std::unique_ptr<dataset_base> subset(size_t start, size_t end) const override;

    // 清空缓存
    void clear_cache() const;

    // 获取缓存大小
    size_t cache_size() const { return cache_list_.size(); }

    // 从 NDJSON 加载图像元数据（按 split 过滤）
    // split_filter 为空串时不过滤（返回全部图像）
    static std::vector<coco_image_entry> load_from_ndjson(
        const std::string& ndjson_path,
        const std::string& split_filter = "",
        int max_count = 0,
        bool download_images = true
    );

    // 从 COCO JSON 加载图像元数据（按 split 过滤）
    // split_filter 为空串时不过滤（返回全部图像）
    static std::vector<coco_image_entry> load_coco(
        const std::filesystem::path& coco_path,
        const std::string& split_filter = "",
        int max_count = 0
    );

    // 统计 COCO JSON 中各 split 的图像数量（键为 split 值，如 "train"/"val"/"test"/""）
    // 供训练器判断数据集是否存在 val / test 划分
    static std::map<std::string, size_t> count_splits(
        const std::filesystem::path& coco_path);

private:
    // LRU 缓存类型
    using cache_list_t = std::list<std::pair<size_t, std::vector<float>>>;
    using cache_map_t = std::unordered_map<size_t, cache_list_t::iterator>;

    // 加载图像并执行 letterbox 预处理
    std::vector<float> load_and_letterbox(size_t index) const;

    // 从缓存数据构建 sample
    sample build_sample(size_t index, const std::vector<float>& pixel_data) const;

    // 数据
    std::vector<coco_image_entry> images_;
    std::filesystem::path images_dir_;
    int img_size_;
    size_t cache_size_;

    // LRU 缓存（mutable 允许 const get() 修改）
    mutable cache_list_t cache_list_;
    mutable cache_map_t cache_map_;
};

} // namespace api
} // namespace network
} // namespace AI
