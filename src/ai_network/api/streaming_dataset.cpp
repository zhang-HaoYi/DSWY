// streaming_dataset.cpp - streaming_dataset 方法实现
// 将 streaming_dataset 类的实现从 header-only 分离到编译单元
//
// 功能：
// - get() 按需加载 + LRU 缓存（避免重复磁盘 I/O）
// - load_and_letterbox 执行 YOLOv8 风格 letterbox 预处理（BGR→RGB + 灰色 padding）
// - load_coco / load_from_ndjson 按 split 字段（train/val/test）过滤加载
// - count_splits 统计 COCO 各 split 的图像数量（供训练器判断划分情况）

#include "AI/network/api/streaming_dataset.h"

#include "AI/network/api/ndjson_converter.h"
#include "AI/network/api/training_types.h"  // image_save_router.h 引用 training_history，需先包含其定义
#include "AI/network/core/image_save_router.h"
#include "message/print.hpp"
#include "parser/json/json_value.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>

namespace AI {
namespace network {
namespace api {

// ========== 实例方法 ==========

// 获取单个样本（带 LRU 缓存）
// 命中：将节点 splice 到链表头部（最近使用），返回缓存数据
// 未命中：调用 load_and_letterbox 加载 + 预处理，插入缓存，必要时淘汰最久未使用
sample streaming_dataset::get(size_t index) const {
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

    // 3. 插入缓存（容量满时淘汰最久未使用）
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
std::vector<sample> streaming_dataset::get_range(size_t start, size_t count) const {
    std::vector<sample> result;
    result.reserve(count);
    for (size_t i = start; i < start + count && i < images_.size(); ++i) {
        result.push_back(get(i));
    }
    return result;
}

// 创建子集（共享缓存参数，独立缓存实例）
std::unique_ptr<dataset_base> streaming_dataset::subset(size_t start, size_t end) const {
    size_t real_end = std::min(end, images_.size());
    auto sub = std::make_unique<streaming_dataset>(
        std::vector<coco_image_entry>(
            images_.begin() + static_cast<std::ptrdiff_t>(start),
            images_.begin() + static_cast<std::ptrdiff_t>(real_end)
        ),
        images_dir_,
        img_size_,
        cache_size_
    );
    return sub;
}

// 清空缓存
void streaming_dataset::clear_cache() const {
    cache_list_.clear();
    cache_map_.clear();
}

// 加载图像并执行 letterbox 预处理
// 与 full_trainer::prepare_data 中的逻辑一致：
// - YOLOv8 标准 letterbox：保持宽高比缩放 + 灰色 padding（114/255）
// - OpenCV BGR → RGB 通道交换
// - 返回 CHW 布局 float [0,1]
// 图像缺失或加载失败时生成确定性占位噪声，保证训练流程不中断
std::vector<float> streaming_dataset::load_and_letterbox(size_t index) const {
    const auto& img_info = images_[index];
    int flat_size = 3 * img_size_ * img_size_;

    if (!img_info.file_name.empty()) {
        auto ip = images_dir_ / img_info.file_name;
        if (std::filesystem::exists(ip)) {
            int w, h;
            std::vector<unsigned char> px_buf;
            if (core::image_save_router::load_image_bgr(ip, w, h, px_buf)) {
                // letterbox：等比缩放后居中，四周灰色 padding
                float lb_scale = static_cast<float>(img_size_) / std::max(w, h);
                int new_w = static_cast<int>(w * lb_scale);
                int new_h = static_cast<int>(h * lb_scale);
                int pad_x = (img_size_ - new_w) / 2;
                int pad_y = (img_size_ - new_h) / 2;

                std::vector<float> resized(flat_size, 114.0f / 255.0f);  // 灰色 padding
                const unsigned char* px = px_buf.data();
                for (int c = 0; c < 3; ++c) {
                    for (int nh = 0; nh < new_h; ++nh) {
                        int sh = nh * h / new_h;  // 最近邻采样源行
                        for (int nw = 0; nw < new_w; ++nw) {
                            int sw = nw * w / new_w;  // 最近邻采样源列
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

    // 图像加载失败：生成确定性占位噪声图像（依赖 index，保证可复现）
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
// 目标 bbox：COCO bbox 格式 [x_min, y_min, width, height]（原图像素坐标）
// 输出格式：[class_id, cx, cy, bw, bh]（归一化到 [0,1]）
sample streaming_dataset::build_sample(size_t index, const std::vector<float>& pixel_data) const {
    sample s;
    s.input = pixel_data;  // CHW float [0,1]
    s.index = static_cast<int>(index);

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

// ========== 静态方法 ==========

// 从 NDJSON 加载图像元数据（按 split 过滤）
// 内部先调用 ndjson_converter 转换（带缓存）得到 COCO 路径，再委托 load_coco
std::vector<coco_image_entry> streaming_dataset::load_from_ndjson(
    const std::string& ndjson_path,
    const std::string& split_filter,
    int max_count,
    bool download_images
) {
    auto result = ndjson_converter::load_or_convert(
        std::filesystem::path(ndjson_path), download_images);
    if (!result.ok()) {
        print(MES::_err, "NDJSON 转换失败: " + result.error_string());
        return {};
    }
    return load_coco(result.value(), split_filter, max_count);
}

// 从 COCO JSON 加载图像元数据（按 split 过滤）
// split_filter 非空时，仅保留 images[].split == split_filter 的条目；
// split_filter 为空串时不过滤，返回全部图像
std::vector<coco_image_entry> streaming_dataset::load_coco(
    const std::filesystem::path& coco_path,
    const std::string& split_filter,
    int max_count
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

    // 解析 images 数组（含 split 字段），按 split_filter 过滤
    int count = 0;
    for (const auto& im : images_arr.as_array()) {
        if (max_count > 0 && count >= max_count) break;
        if (!im.is_object()) continue;

        coco_image_entry info;
        info.id = im["id"].is_number() ? static_cast<int>(im["id"].as_number()) : 0;
        info.file_name = im["file_name"].is_string() ? im["file_name"].as_string() : "";
        info.width = im["width"].is_number() ? static_cast<int>(im["width"].as_number()) : 0;
        info.height = im["height"].is_number() ? static_cast<int>(im["height"].as_number()) : 0;
        // 解析 split 字段（缺失视为空串）
        info.split = im["split"].is_string() ? im["split"].as_string() : "";

        // split 过滤：split_filter 非空时，空 split 视为不匹配
        if (!split_filter.empty() && info.split != split_filter) continue;

        if (!info.file_name.empty() && info.width > 0 && info.height > 0) {
            images.push_back(info);
            ++count;
        }
    }

    // 加载标注信息，按 image_id 组装到对应图像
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

    // 统计各 split 图像数，便于确认数据集划分
    size_t n_train = 0, n_val = 0, n_test = 0;
    for (const auto& img : images) {
        if (img.split == "train") ++n_train;
        else if (img.split == "val") ++n_val;
        else if (img.split == "test") ++n_test;
    }
    print(MES::_inf, "COCO 加载完成: {} 张图像，{}张train，{}张val，{}张test",
          images.size(), n_train, n_val, n_test);
    return images;
}

// 统计 COCO JSON 中各 split 的图像数量
// 键为 split 值（如 "train"/"val"/"test"/""），值为对应图像数
// 供训练器判断数据集是否包含 val / test 划分
std::map<std::string, size_t> streaming_dataset::count_splits(
    const std::filesystem::path& coco_path) {
    std::map<std::string, size_t> result;
    if (!std::filesystem::exists(coco_path)) return result;

    std::ifstream ifs(coco_path, std::ios::binary);
    if (!ifs.is_open()) return result;
    std::string content((std::istreambuf_iterator<char>(ifs)),
                        std::istreambuf_iterator<char>());

    auto root = parser::json::json_value::parse(content);
    if (!root.is_object()) return result;

    const auto& images_arr = root["images"];
    if (!images_arr.is_array()) return result;

    // 遍历 images 数组，按 split 值累计数量（缺失视为空串）
    for (const auto& im : images_arr.as_array()) {
        if (!im.is_object()) continue;
        std::string split;
        if (im["split"].is_string()) split = im["split"].as_string();
        ++result[split];
    }
    return result;
}

} // namespace api
} // namespace network
} // namespace AI
