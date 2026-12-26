// dswy_dataset.h - DSWY_data_json 直读数据集
//
// 功能：
// - 继承 DetectDataset，直接复用其 [N,5] 目标输出（class,l,t,r,b）与
//   letterbox 坐标口径、图像加载与 LRU 缓存（R11：既有加载链零改动）
// - 消费 DSWY 的 images/annotations（含视频帧条目）、所属关键点与通识关键点
// - DSWY 分支按统一 v 口径 0=不存在/1=遮挡/2=准确（v=2 不降级，§9.3）
//
// 设计约束：
// - 全程 mylib::result，不抛异常穿透
// - 不改动 ndjson/coco 既有加载路径（R11）

#pragma once

#include <cstddef>
#include <filesystem>
#include <unordered_map>
#include <vector>

#include "mylib/result.hpp"
#include "AI/neural_network/data/detect_dataset.h"

namespace AI::neural_network::data {

// DSWY 可见性口径枚举（与协议 §6.3 一致）：0=不存在 1=遮挡 2=准确
enum class dswy_visibility : int {
    absent = 0,
    occluded = 1,
    visible = 2
};

// 单个关键点：图像像素坐标（归一化前的绝对值）+ 可见性 + 类型 id
struct DswyKeypoint {
    int type_id = 0;
    int instance_id = 0;
    bool has_instance_id = false;
    float x = 0.0f;
    float y = 0.0f;
    dswy_visibility v = dswy_visibility::absent;
    int image_index = 0;
    int annotation_index = -1;
    bool from_generic = false;
    // 所属关键点在 annotation.keypoints 三元组里的槽位（0..3K/3-1）；读入时对所有所属
    // 关键点赋 slot=k/3（legacy 文件同路径也赋槽位，保护类的全零占位同样带槽位）；
    // 仅通识关键点（generic_keypoints）保持 -1
    int slot = -1;
};

// 类别元数据（稠密 class_id 升序；下标即 class_id，与 DetectDataset 稠密化后口径一致）
struct DswyCategoryMeta {
    int id = 0;                              // 原始 category_id
    std::string name;
    bool protected_flag = false;             // categories[].protected（R4 类别级保护默认）
    std::vector<std::string> keypoints;      // 类别声明的所属关键点槽位名
    int keypoint_slot = -1;                  // 本类占用的关键点槽位；-1 = 无（保护/无点类）
};

// 数据集元数据：kpt_shape 与类别表（都由 DSWY JSON 原文派生，不硬编码）
struct DswyMeta {
    std::vector<DswyCategoryMeta> categories;  // 稠密 class_id 升序
    std::vector<int> kpt_shape;                // info.kpt_shape 原样（可空）
};

// DSWY 直读数据集：以 DetectDataset 为基类复用其 [N,5] 与图像加载
class DswyDataset : public DetectDataset {
public:
    // 从 DSWY JSON 文件构造（path 为 .dswy.json 或任意 DSWY 路径）
    // images_dir 为空时取 DSWY 文件所在目录
    static mylib::result<DswyDataset> load_file(
        const std::filesystem::path& dswy_path,
        const std::filesystem::path& images_dir,
        size_t img_size = 640,
        size_t cache_size = 32);

    // 关键点访问：返回指定图像对应的全部关键点（含所属点与通识点）
    std::vector<DswyKeypoint> keypoints_for_image(size_t image_index) const;

    // 全部关键点（按 images 顺序分组）
    const std::vector<std::vector<DswyKeypoint>>& keypoints_by_image() const {
        return keypoints_by_image_;
    }

    // 是否有视频帧条目（videos[] 参与解析但无解码器时不阻断）
    bool has_video_frames() const { return has_video_frames_; }

    // 读入时是否为 legacy（无 info.protocol）：legacy 分支不改 v 口径
    bool is_legacy() const { return is_legacy_; }

    // 数据集元数据（kpt_shape 与类别表；类别表按稠密 class_id 升序）
    const DswyMeta& meta() const { return meta_; }

    // 取第 index 张图的原始像素尺寸（index 与 Dataset::get 的样本下标同域）
    bool image_size(size_t index, int& width, int& height) const;

private:
    // 由 DSWY 解析结果直接构建（复用 DetectDataset 保护构造）
    DswyDataset(std::vector<ImageEntry> images,
                const std::filesystem::path& images_dir,
                size_t img_size,
                size_t cache_size,
                std::vector<std::vector<DswyKeypoint>> keypoints_by_image,
                bool has_video_frames,
                bool is_legacy,
                std::unordered_map<int, std::string> video_files,
                DswyMeta meta);

    std::vector<std::vector<DswyKeypoint>> keypoints_by_image_;
    bool has_video_frames_ = false;
    bool is_legacy_ = false;
    DswyMeta meta_;
};

} // namespace AI::neural_network::data
