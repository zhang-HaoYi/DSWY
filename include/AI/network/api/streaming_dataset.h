// streaming_dataset.h - 流式数据集（按需加载 + LRU 缓存）
//
// 功能：
// - 继承 dataset_base，在 get() 时按需加载 + letterbox 预处理
// - LRU 缓存避免重复磁盘 I/O
// - 内存峰值与 cache_size 成正比，不再一次性加载全量图像
//
// 注意：
// - 图像加载已全面迁移至 image_save_router（OpenCV 驱动），不再依赖 stb_image

#pragma once

#include "AI/network/api/data_loader.h"
#include "AI/network/api/dataset_paths.h"
#include "AI/network/api/ndjson_converter.h"
#include "AI/network/core/image_save_router.h"
#include "message/print.hpp"

#include <list>
#include <unordered_map>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>

// 图像加载已全面迁移至 image_save_router（OpenCV 驱动），不再依赖 stb_image

namespace AI {
namespace network {
namespace api {

// COCO 图像信息（轻量结构，从 COCO JSON 解析）
struct coco_image_entry {
    int id = 0;
    std::string file_name;
    int width = 0, height = 0;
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
    sample get(size_t index) const override {
        if (index >= images_.size()) return {};

        // 1. 查 LRU 缓存
        auto it = cache_map_.find(index);
        if (it != cache_map_.end()) {
            // 缓存命中：移到链表头部（最近使用）
            cache_list_.splice(cache_list_.begin(), cache_list_, it->second);
            return build_sample(index, it->second->second);
        }

        // 2. 缓存未命中：加载 + letterbox
        auto pixel_data = load_and_letterbox(index);

        // 3. 插入缓存（可能淘汰最久未使用）
        if (cache_list_.size() >= cache_size_) {
            auto& back = cache_list_.back();
            cache_map_.erase(back.first);
            cache_list_.pop_back();
        }
        cache_list_.emplace_front(index, std::move(pixel_data));
        cache_map_[index] = cache_list_.begin();

        return build_sample(index, cache_list_.front().second);
    }

    // 批量加载
    std::vector<sample> get_range(size_t start, size_t count) const {
        std::vector<sample> result;
        result.reserve(count);
        for (size_t i = start; i < start + count && i < images_.size(); ++i) {
            result.push_back(get(i));
        }
        return result;
    }

    // 创建子集（共享缓存）
    std::unique_ptr<dataset_base> subset(size_t start, size_t end) const override {
        size_t real_end = std::min(end, images_.size());
        auto sub = std::make_unique<streaming_dataset>(
            std::vector<coco_image_entry>(
                images_.begin() + static_cast<ptrdiff_t>(start),
                images_.begin() + static_cast<ptrdiff_t>(real_end)
            ),
            images_dir_,
            img_size_,
            cache_size_
        );
        return sub;
    }

    // 清空缓存
    void clear_cache() const {
        cache_list_.clear();
        cache_map_.clear();
    }

    // 获取缓存大小
    size_t cache_size() const { return cache_list_.size(); }

    // 从 COCO JSON 加载图像元数据
    // 复用 ndjson_converter 转换后的 COCO 路径
    static std::vector<coco_image_entry> load_from_ndjson(
        const std::string& ndjson_path,
        int max_count = 0,
        bool download_images = true
    ) {
        auto result = ndjson_converter::load_or_convert(
            std::filesystem::path(ndjson_path), download_images);
        if (!result.ok()) {
            print(MES::_err, "NDJSON 转换失败: " + result.error_string());
            return {};
        }
        return load_coco(result.value(), max_count);
    }

    // 从 COCO JSON 加载图像元数据
    static std::vector<coco_image_entry> load_coco(
        const std::filesystem::path& coco_path,
        int max_count = 0
    ) {
        std::vector<coco_image_entry> images;
        if (!std::filesystem::exists(coco_path)) return images;

        std::ifstream ifs(coco_path, std::ios::binary);
        if (!ifs.is_open()) return images;
        std::string content((std::istreambuf_iterator<char>(ifs)),
                            std::istreambuf_iterator<char>());

        auto root = parser::json::json_value::parse(content);
        if (!root.is_object()) return images;

        const auto& images_arr = root["images"];
        if (!images_arr.is_array()) return images;

        int count = 0;
        for (const auto& im : images_arr.as_array()) {
            if (max_count > 0 && count >= max_count) break;
            if (!im.is_object()) continue;

            coco_image_entry info;
            info.id = im["id"].is_number() ? static_cast<int>(im["id"].as_number()) : 0;
            info.file_name = im["file_name"].is_string() ? im["file_name"].as_string() : "";
            info.width = im["width"].is_number() ? static_cast<int>(im["width"].as_number()) : 0;
            info.height = im["height"].is_number() ? static_cast<int>(im["height"].as_number()) : 0;

            if (!info.file_name.empty() && info.width > 0 && info.height > 0) {
                images.push_back(info);
                ++count;
            }
        }

        // 加载标注信息
        const auto& anns = root["annotations"];
        if (anns.is_array()) {
            for (const auto& ann : anns.as_array()) {
                if (!ann.is_object()) continue;
                int image_id = ann["image_id"].is_number()
                    ? static_cast<int>(ann["image_id"].as_number()) : -1;
                int cat_id = ann["category_id"].is_number()
                    ? static_cast<int>(ann["category_id"].as_number()) : 0;
                const auto& bbox = ann["bbox"];
                if (!bbox.is_array() || bbox.size() < 4) continue;

                for (auto& img : images) {
                    if (img.id == image_id) {
                        img.boxes.push_back({
                            static_cast<float>(cat_id),
                            static_cast<float>(bbox[0].as_number()),
                            static_cast<float>(bbox[1].as_number()),
                            static_cast<float>(bbox[2].as_number()),
                            static_cast<float>(bbox[3].as_number())
                        });
                        break;
                    }
                }
            }
        }

        print(MES::_inf, "COCO 加载完成: {} 张图像", images.size());
        return images;
    }

private:
    // LRU 缓存类型
    using cache_list_t = std::list<std::pair<size_t, std::vector<float>>>;
    using cache_map_t = std::unordered_map<size_t, cache_list_t::iterator>;

    // 加载图像并执行 letterbox 预处理
    // 与 full_trainer::prepare_data 中的逻辑一致
    std::vector<float> load_and_letterbox(size_t index) const {
        const auto& img_info = images_[index];
        int flat_size = 3 * img_size_ * img_size_;

        if (!img_info.file_name.empty()) {
            auto ip = images_dir_ / img_info.file_name;
            if (std::filesystem::exists(ip)) {
                int w, h;
                std::vector<unsigned char> px_buf;
                if (core::image_save_router::load_image_bgr(ip, w, h, px_buf)) {
                    // YOLOv8 标准 letterbox：保持宽高比 + padding
                    float lb_scale = static_cast<float>(img_size_) / std::max(w, h);
                    int new_w = static_cast<int>(w * lb_scale);
                    int new_h = static_cast<int>(h * lb_scale);
                    int pad_x = (img_size_ - new_w) / 2;
                    int pad_y = (img_size_ - new_h) / 2;

                    std::vector<float> resized(flat_size, 114.0f / 255.0f);  // 灰色 padding
                    const unsigned char* px = px_buf.data();
                    for (int c = 0; c < 3; ++c) {
                        for (int nh = 0; nh < new_h; ++nh) {
                            int sh = nh * h / new_h;
                            for (int nw = 0; nw < new_w; ++nw) {
                                int sw = nw * w / new_w;
                                // OpenCV BGR → RGB 通道交换
                                int src_c = 2 - c;
                                int src_idx = (sh * w + sw) * 3 + src_c;
                                int dst_idx = c * img_size_ * img_size_
                                            + (nh + pad_y) * img_size_ + (nw + pad_x);
                                if (src_idx < w * h * 3) {
                                    resized[dst_idx] = px[src_idx] / 255.0f;
                                }
                            }
                        }
                    }
                    return resized;
                }
            }
        }

        // 图像加载失败：生成占位噪声图像
        std::vector<float> placeholder(flat_size, 0.0f);
        for (int c = 0; c < 3; ++c) {
            for (int th = 0; th < img_size_; ++th) {
                for (int tw = 0; tw < img_size_; ++tw) {
                    int idx = c * img_size_ * img_size_ + th * img_size_ + tw;
                    float val = static_cast<float>(
                        ((index * 31 + c * 17 + th * 7 + tw * 3) % 256)) / 255.0f;
                    placeholder[idx] = val;
                }
            }
        }
        print(MES::_war, "使用占位图像（样本 {}/{}，源图像缺失）",
              index + 1, images_.size());
        return placeholder;
    }

    // 从缓存数据构建 sample
    sample build_sample(size_t index, const std::vector<float>& pixel_data) const {
        sample s;
        s.input = pixel_data;  // CHW float [0,1]
        s.index = static_cast<int>(index);

        // 目标 bbox：从 COCO 标注中提取
        // COCO bbox 格式：[x_min, y_min, width, height]（原图像素坐标）
        // 输出格式：[class_id, cx, cy, bw, bh]（归一化 [0,1]）
        if (!images_[index].boxes.empty()) {
            const auto& box = images_[index].boxes[0];
            float x_min = box[1];
            float y_min = box[2];
            float bbox_w = box[3];
            float bbox_h = box[4];
            float cx = (x_min + bbox_w / 2.0f) / images_[index].width;
            float cy = (y_min + bbox_h / 2.0f) / images_[index].height;
            float nw = bbox_w / images_[index].width;
            float nh = bbox_h / images_[index].height;
            s.target = {box[0], cx, cy, nw, nh};
        } else {
            s.target = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
        }

        return s;
    }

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
