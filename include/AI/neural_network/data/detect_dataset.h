// detect_dataset.h - 检测图像数据集（流式加载 + LRU 缓存）
//
// 对齐旧分支 AI::network::api::streaming_dataset 的设计：
// - 构造时仅解析 COCO 元数据，get() 时按需加载图像 + letterbox 预处理
// - LRU 缓存避免重复磁盘 I/O，内存峰值与 cache_size 成正比
// - 图像加载使用 image_save_router（OpenCV 驱动），与旧分支一致
// - 支持按 split 字段（train/val/test）过滤加载
// - 图像缺失时生成确定性占位噪声，保证训练流程不中断
//
// 设计约束：
// - 全程 mylib::result，不抛异常
// - 支持 NCHW 布局（C 在最前）

#pragma once

#include <cstddef>
#include <filesystem>
#include <list>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#ifdef USE_OPENCV
#include <opencv2/videoio.hpp>
#else
namespace cv { class Mat; }
#endif

#include "mylib/result.hpp"
#include "AI/neural_network/data/dataset.h"
#include "AI/neural_network/data/ndjson_converter.h"
#include "AI/neural_network/core/aligned_allocator.h"

namespace AI::neural_network::data {

// 检测图像数据集（流式加载 + LRU 缓存）
class DetectDataset : public Dataset {
public:
    // 归一化边界框（ltrb，画布系 0~1；画布 = letterbox 后图像）
    // 坐标已含 letterbox 等比缩放 + padding 映射，与神经网络输入同坐标系
    struct Box {
        int class_id = -1;
        float l = 0.0f;   // 左
        float t = 0.0f;   // 上
        float r = 0.0f;   // 右
        float b = 0.0f;   // 下
    };

    // 构造：从 COCO annotations + 图像目录构建
    // @param coco_path    instances.json 路径
    // @param images_dir   图像文件目录
    // @param img_size     letterbox 目标尺寸（正方形，如 640）
    // @param cache_size   LRU 缓存容量（最大缓存图像数）
    DetectDataset(const std::filesystem::path& coco_path,
                  const std::filesystem::path& images_dir,
                  size_t img_size = 640,
                  size_t cache_size = 32);

    ~DetectDataset() override = default;

    // 便捷工厂：从 NDJSON 数据集路径构造
    static mylib::result<DetectDataset> create(
        const std::filesystem::path& ndjson_path,
        size_t img_size = 640,
        size_t cache_size = 32,
        bool download_images = true);

    size_t size() const override;
    mylib::result<Sample> get(size_t index) const override;

    // 按 split 过滤后获取图像索引列表（实现 Dataset 基类的统一划分接口）
    std::vector<size_t> indices_by_split(const std::string& split) const override;

    // 清空缓存
    void clear_cache() const;

    // 当前缓存大小
    size_t cached_count() const { return cache_list_.size(); }

    // 统计各 split 图像数量（如 {"train": 70, "val": 10, "test": 20}）
    // 供训练器判断是否存在 val/test 划分
    static std::map<std::string, size_t> count_splits(
        const std::filesystem::path& coco_path);

    // 从 COCO JSON 加载（按 split 过滤，split_filter 为空则不过滤）
    static mylib::result<DetectDataset> load_coco(
        const std::filesystem::path& coco_path,
        const std::filesystem::path& images_dir,
        const std::string& split_filter = "",
        size_t img_size = 640,
        size_t cache_size = 32);

    // 获取已加载数据中各 split 的图像数
    std::map<std::string, size_t> split_counts() const;

    // 数据集类别数（从 annotations 中 max(class_id) + 1）
    int num_classes() const { return num_classes_; }

    // 类别名列表（按稠密化后 class_id 0..N-1 升序，与 boxes.class_id / num_classes 语义一致）
    // 来源：COCO annotations 的 categories 元数据（NDJSON 转换时写入）；
    // 元数据缺失时为空向量（调用方回退显示 cls 数值）
    const std::vector<std::string>& class_names() const override { return class_names_; }

    // 只读访问器：实际生效的图像目录（供测试做「真图就绪」结构性断言，不改任何行为）
    const std::filesystem::path& images_dir() const { return images_dir_; }

    // 可视化支持
    bool supports_visualization() const override { return true; }

protected:
    // COCO 像素框 [x,y,w,h]（相对原图）→ 画布系归一化 ltrb（0~1）
    // 与 load_and_letterbox 的 letterbox 正映射一致：等比缩放后居中 padding 再归一化
    static Box coco_bbox_to_canvas_ltrb(
        float x, float y, float bw, float bh,
        int img_width, int img_height, float img_size);

    // 图像内部条目
    // 视频帧条目（has_video_id/has_frame_index 均为 true）以 video_id + frame_index
    // 定位真实帧；file_name 此时仅为视频文件名，不参与帧定位（协议 §5.4）
    struct ImageEntry {
        std::string file_name;
        int width = 0;
        int height = 0;
        std::string split;
        std::vector<Box> boxes;
        int video_id = 0;
        int frame_index = 0;
        int frame_count = 0;   // 协议 videos[].frame_count，<=0 表示未知，不做越界校验
        bool has_video_id = false;
        bool has_frame_index = false;
    };

    // LRU 缓存类型
    using cache_list_t = std::list<std::pair<size_t, core::aligned_vector<float>>>;
    using cache_map_t = std::unordered_map<size_t, cache_list_t::iterator>;

    // 私有构造：从已解析的图像条目直接构建（供 load_coco 使用）
    // video_files：video_id → videos[].file_name，供帧条目按 video_id 定位视频文件
    DetectDataset(std::vector<ImageEntry> images,
                  const std::filesystem::path& images_dir,
                  size_t img_size,
                  size_t cache_size,
                  std::unordered_map<int, std::string> video_files = {});

    // 解析 COCO annotations
    mylib::result<void> load_annotations_(const std::filesystem::path& coco_path);

    // 从 COCO categories 元数据填充 class_names_（在 densify_class_ids 之后调用，
    // 依赖 dense_orig_ids_ 还原「稠密 id → 原始 category_id → 名字」）
    // categories 缺失/无类别名时保持空向量（调用方回退显示 cls 数值）
    // 提升为保护成员，供 DSWY 直读分支复用同一类别名口径（R11：既有行为零改动）
    void fill_class_names(const parser::json::json_value& categories);

    // 加载图像并执行 YOLOv8 letterbox 预处理（对齐旧分支）
    core::aligned_vector<float> load_and_letterbox(size_t index) const;

    // 生成确定性占位噪声（图像缺失时使用）
    core::aligned_vector<float> generate_placeholder(size_t index) const;

    // 从缓存数据构建 Sample
    Sample build_sample(size_t index, const core::aligned_vector<float>& pixel_data) const;

    // 视频帧解码：按 video_id 找到视频文件，用视频取帧缓存定位 frame_index 解码 BGR 帧。
    // 成功返回非空 Mat；视频文件缺失、越界或解码失败返回空 Mat（调用方落占位噪声）。
    cv::Mat decode_video_frame(const ImageEntry& img_info) const;

    std::vector<ImageEntry> images_;

    // video_id → videos[].file_name（仅 DSWY 直读分支非空）
    std::unordered_map<int, std::string> video_files_;

    // 类别 id 稠密化：原始 category_id（可能非 0 起始/稀疏）按升序重映射为 0-based 连续 id。
    // loss 端以 cid 直接作为 cls 通道下标，id >= num_classes 会越界且正样本失去正类监督
    void densify_class_ids();
    std::filesystem::path images_dir_;
    size_t img_size_;
    size_t cache_size_;
    int num_classes_ = 0;
    std::vector<std::string> class_names_;  // 类别名（稠密化后 id 升序，可能为空）
    std::vector<int> dense_orig_ids_;       // 稠密 id i 对应的原始 category_id（densify 时填充）

    // LRU 缓存（mutable 允许 const get() 修改）
    mutable cache_list_t cache_list_;
    mutable cache_map_t cache_map_;

    // 视频取帧缓存：同一 video_id 复用已打开的 VideoCapture，避免每帧重复 open。
    // 按 video_id 缓存，切换视频时重开；生命周期随数据集，析构自动释放。
    struct VideoCaptureEntry {
#ifdef USE_OPENCV
        cv::VideoCapture cap;
#endif
        std::string path;
        int frame_count = 0;
        bool valid = false;
    };
    mutable std::unordered_map<int, VideoCaptureEntry> video_caps_;
};

} // namespace AI::neural_network::data
