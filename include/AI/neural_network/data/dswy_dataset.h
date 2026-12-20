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

private:
    // 由 DSWY 解析结果直接构建（复用 DetectDataset 保护构造）
    DswyDataset(std::vector<ImageEntry> images,
                const std::filesystem::path& images_dir,
                size_t img_size,
                size_t cache_size,
                std::vector<std::vector<DswyKeypoint>> keypoints_by_image,
                bool has_video_frames,
                bool is_legacy,
                std::unordered_map<int, std::string> video_files);

    std::vector<std::vector<DswyKeypoint>> keypoints_by_image_;
    bool has_video_frames_ = false;
    bool is_legacy_ = false;
};

} // namespace AI::neural_network::data
