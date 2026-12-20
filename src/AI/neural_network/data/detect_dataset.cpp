// detect_dataset.cpp - 检测图像数据集实现（流式加载 + LRU 缓存）
//
// 对齐旧分支 AI::network::api::streaming_dataset 的设计：
// - get() 按需加载 + LRU 缓存（避免重复磁盘 I/O）
// - load_and_letterbox 执行 YOLOv8 风格 letterbox 预处理（BGR→RGB + 灰色 padding）
// - 图像加载使用 image_save_router（OpenCV 驱动），与旧分支一致
// - 图像缺失时生成确定性占位噪声，保证训练流程不中断
// - 支持按 split 字段（train/val/test）过滤加载

#include "AI/neural_network/data/detect_dataset.h"
#include "AI/neural_network/data/letterbox.h"

#include "message/print.hpp"
#include "parser/json/json_value.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <numeric>
#include <random>
#include <set>

#ifdef USE_OPENCV
#include <opencv2/imgcodecs.hpp>
#include <opencv2/videoio.hpp>
#endif

namespace AI::neural_network::data {

// ========== 坐标映射辅助 ==========

// COCO 像素框 [x,y,w,h]（相对原图）→ 画布系归一化 ltrb（0~1）
// 施加与 load_and_letterbox 完全一致的 letterbox 正映射：
//   等比缩放（scale = img_size / max(w,h)）后居中 padding，再归一化到 [0,img_size]
// 这是「内部统一 ltrb + 画布系」的关键：保证 GT 盒与神经网络输入（letterbox 后）同坐标系
// 提升为保护成员，供 DSWY 直读分支复用同一映射口径（R11：既有行为零改动）
DetectDataset::Box DetectDataset::coco_bbox_to_canvas_ltrb(
    float x, float y, float bw, float bh,
    int img_width, int img_height, float img_size) {
    Box b;
    if (img_width <= 0 || img_height <= 0 || img_size <= 0.0f) {
        b.l = x; b.t = y; b.r = x + bw; b.b = y + bh;
        return b;
    }
    const float scale = img_size / static_cast<float>(std::max(img_width, img_height));
    const float new_w = static_cast<float>(img_width) * scale;
    const float new_h = static_cast<float>(img_height) * scale;
    const float pad_x = (img_size - new_w) * 0.5f;
    const float pad_y = (img_size - new_h) * 0.5f;
    b.l = (x * scale + pad_x) / img_size;
    b.t = (y * scale + pad_y) / img_size;
    b.r = ((x + bw) * scale + pad_x) / img_size;
    b.b = ((y + bh) * scale + pad_y) / img_size;
    return b;
}

// ========== 构造 / 工厂 ==========

DetectDataset::DetectDataset(const std::filesystem::path& coco_path,
                             const std::filesystem::path& images_dir,
                             size_t img_size,
                             size_t cache_size)
    : images_dir_(images_dir)
    , img_size_(img_size)
    , cache_size_(cache_size) {
    auto lr = load_annotations_(coco_path);
    if (!lr.ok()) {
        images_.clear();
    }
}

mylib::result<DetectDataset> DetectDataset::create(
    const std::filesystem::path& ndjson_path,
    size_t img_size,
    size_t cache_size,
    bool download_images) {
    auto coco_res = ndjson_converter::load_or_convert(ndjson_path, download_images);
    if (!coco_res.ok()) {
        return mylib::result<DetectDataset>::failure(
            mylib::error_code::io_error,
            "DetectDataset::create: " + coco_res.error_string());
    }

    const std::string dataset_name = ndjson_converter::extract_dataset_name(ndjson_path);
    DetectDataset ds(coco_res.value(), ndjson_converter::get_images_dir(dataset_name),
                     img_size, cache_size);
    if (ds.size() == 0) {
        return mylib::result<DetectDataset>::failure(
            mylib::error_code::parse_error,
            "DetectDataset::create: COCO annotations 解析为空/失败");
    }
    return mylib::result<DetectDataset>::success(std::move(ds));
}

// 类别 id 稠密化：把原始 category_id（可能非 0 起始/稀疏，如 COCO 1..80）按升序
// 重映射为 0-based 连续 id，num_classes = unique 数量。
// 必要性：loss 端以 cid 直接作为 cls 通道下标（BCE 的 c==cls_t、target_classes 索引），
// 原始 id >= num_classes 时索引越界（读堆垃圾），且正样本永远失去正类监督
//（表现为置信度持续阴跌至全灭——已由 top_boost 日志 logit>clsmax 实证）。
void DetectDataset::densify_class_ids() {
    std::set<int> ids;
    for (const auto& img : images_)
        for (const auto& b : img.boxes)
            if (b.class_id >= 0) ids.insert(b.class_id);
    std::unordered_map<int, int> remap;
    int next = 0;
    for (int id : ids) remap[id] = next++;
    dense_orig_ids_.clear();
    dense_orig_ids_.resize(remap.size(), -1);
    for (const auto& [orig, dense] : remap) dense_orig_ids_[dense] = orig;
    for (auto& img : images_) {
        for (auto& b : img.boxes) {
            if (b.class_id < 0) continue;
            auto it = remap.find(b.class_id);
            b.class_id = (it != remap.end()) ? it->second : -1;
        }
    }
}

// 从 COCO categories 元数据填充 class_names_（在 densify_class_ids 之后调用）：
// 稠密 id i → dense_orig_ids_[i]（原始 category_id）→ categories 中 name 字段。
// categories 缺失/无类别名时保持空向量（调用方回退显示 cls 数值）。
void DetectDataset::fill_class_names(const parser::json::json_value& categories) {
    class_names_.clear();
    if (!categories.is_array()) return;

    // 原始 category_id → 类别名
    std::unordered_map<int, std::string> id2name;
    for (const auto& cat : categories.as_array()) {
        if (!cat.is_object()) continue;
        if (!cat["id"].is_number() || !cat["name"].is_string()) continue;
        id2name[static_cast<int>(cat["id"].as_number())] = cat["name"].as_string();
    }
    if (id2name.empty()) return;

    // 按稠密 id 升序展开（与 boxes.class_id / num_classes 对齐）
    class_names_.resize(dense_orig_ids_.size());
    for (size_t dense = 0; dense < dense_orig_ids_.size(); ++dense) {
        auto it = id2name.find(dense_orig_ids_[dense]);
        class_names_[dense] = (it != id2name.end()) ? it->second : "";
    }
}

// 私有构造：从已解析的图像条目直接构建（供 load_coco / DswyDataset 使用）
DetectDataset::DetectDataset(std::vector<ImageEntry> images,
                             const std::filesystem::path& images_dir,
                             size_t img_size,
                             size_t cache_size,
                             std::unordered_map<int, std::string> video_files)
    : images_(std::move(images))
    , images_dir_(images_dir)
    , img_size_(img_size)
    , cache_size_(cache_size)
    , video_files_(std::move(video_files))
    , num_classes_(0) {
    // 类别数 = 稠密化后的 unique 数量（原始 id 可能非 0 起始/稀疏）
    densify_class_ids();
    std::set<int> class_ids;
    for (const auto& img : images_) {
        for (const auto& box : img.boxes) {
            if (box.class_id >= 0) class_ids.insert(box.class_id);
        }
    }
    num_classes_ = static_cast<int>(class_ids.size());
}

// ========== 静态工具方法 ==========

// 统计 COCO JSON 中各 split 的图像数量
// 键为 split 值（如 "train"/"val"/"test"/""），值为对应图像数
// 供训练器判断数据集是否包含 val / test 划分
std::map<std::string, size_t> DetectDataset::count_splits(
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

// 从 COCO JSON 加载（按 split 过滤，split_filter 为空则不过滤）
// 解析 JSON → 按 split 过滤图像 → 仅保留过滤后图像的标注 → 转归一化中心框 → 构建 DetectDataset
mylib::result<DetectDataset> DetectDataset::load_coco(
    const std::filesystem::path& coco_path,
    const std::filesystem::path& images_dir,
    const std::string& split_filter,
    size_t img_size,
    size_t cache_size) {
    if (!std::filesystem::exists(coco_path)) {
        return mylib::result<DetectDataset>::failure(
            mylib::error_code::io_error,
            "DetectDataset::load_coco: COCO 文件不存在: " + coco_path.string());
    }

    std::ifstream ifs(coco_path, std::ios::binary);
    if (!ifs.is_open()) {
        return mylib::result<DetectDataset>::failure(
            mylib::error_code::io_error,
            "DetectDataset::load_coco: 无法打开 COCO 文件: " + coco_path.string());
    }
    std::string content((std::istreambuf_iterator<char>(ifs)),
                        std::istreambuf_iterator<char>());

    auto root = parser::json::json_value::parse(content);
    if (root.is_null() || !root.is_object()) {
        return mylib::result<DetectDataset>::failure(
            mylib::error_code::parse_error,
            "DetectDataset::load_coco: COCO JSON 解析失败");
    }

    const auto& images_arr = root["images"];
    if (!images_arr.is_array()) {
        return mylib::result<DetectDataset>::failure(
            mylib::error_code::parse_error,
            "DetectDataset::load_coco: COCO 缺少 images 数组");
    }

    // 第一遍：解析 images，按 split_filter 过滤
    std::unordered_map<int, size_t> id_to_index;
    std::vector<ImageEntry> images;
    for (const auto& im : images_arr.as_array()) {
        if (!im.is_object()) continue;

        // 解析 split 字段
        std::string split = im["split"].is_string() ? im["split"].as_string() : "";

        // split 过滤：split_filter 非空时，仅保留匹配的图像
        if (!split_filter.empty() && split != split_filter) continue;

        ImageEntry e;
        e.file_name = im["file_name"].is_string() ? im["file_name"].as_string() : "";
        e.width = im["width"].is_number() ? static_cast<int>(im["width"].as_number()) : 0;
        e.height = im["height"].is_number() ? static_cast<int>(im["height"].as_number()) : 0;
        e.split = std::move(split);
        if (e.file_name.empty() || e.width <= 0 || e.height <= 0) continue;

        int id = im["id"].is_number() ? static_cast<int>(im["id"].as_number()) : 0;
        id_to_index[id] = images.size();
        images.push_back(std::move(e));
    }

    if (images.empty()) {
        return mylib::result<DetectDataset>::failure(
            mylib::error_code::parse_error,
            "DetectDataset::load_coco: 过滤后无图像（split_filter=\"" + split_filter + "\")");
    }

    // 第二遍：解析 annotations，仅保留过滤后图像的标注
    const auto& anns = root["annotations"];
    if (anns.is_array()) {
        for (const auto& ann : anns.as_array()) {
            if (!ann.is_object()) continue;
            int image_id = ann["image_id"].is_number()
                ? static_cast<int>(ann["image_id"].as_number()) : -1;

            auto it = id_to_index.find(image_id);
            if (it == id_to_index.end()) continue;

            ImageEntry& e = images[it->second];
            if (!ann["bbox"].is_array() || ann["bbox"].size() < 4) continue;

            float x = static_cast<float>(ann["bbox"][0].as_number());
            float y = static_cast<float>(ann["bbox"][1].as_number());
            float w = static_cast<float>(ann["bbox"][2].as_number());
            float h = static_cast<float>(ann["bbox"][3].as_number());
            if (w <= 0.0f || h <= 0.0f) continue;

            Box b;
            // COCO 像素框 [x,y,w,h] → 画布系归一化 ltrb（含 letterbox 映射，与 load_annotations_ 一致）
            b = coco_bbox_to_canvas_ltrb(x, y, w, h, e.width, e.height,
                                         static_cast<float>(img_size));
            b.class_id = ann["category_id"].is_number()
                ? static_cast<int>(ann["category_id"].as_number()) : -1;
            e.boxes.push_back(b);
        }
    }

    // 统计 split 分布
    size_t n_train = 0, n_val = 0, n_test = 0;
    for (const auto& img : images) {
        if (img.split == "train") ++n_train;
        else if (img.split == "val") ++n_val;
        else if (img.split == "test") ++n_test;
    }
    print(MES::_inf, "DetectDataset::load_coco 加载完成: {} 张图像，{}张train，{}张val，{}张test",
          images.size(), n_train, n_val, n_test);

    // 使用私有构造函数直接构建（避免重复解析 JSON）
    DetectDataset ds(std::move(images), images_dir, img_size, cache_size);
    // 填充类别名（稠密 id 升序；categories 缺失时保持空向量）
    ds.fill_class_names(root["categories"]);
    return mylib::result<DetectDataset>::success(std::move(ds));
}

// 获取已加载数据中各 split 的图像数
std::map<std::string, size_t> DetectDataset::split_counts() const {
    std::map<std::string, size_t> result;
    for (const auto& img : images_) {
        ++result[img.split];
    }
    return result;
}

// ========== 基础接口 ==========

size_t DetectDataset::size() const {
    return images_.size();
}

// ========== 核心：按需加载 + LRU 缓存 ==========

mylib::result<Sample> DetectDataset::get(size_t index) const {
    if (index >= images_.size()) {
        return mylib::result<Sample>::failure(
            mylib::error_code::out_of_range, "DetectDataset: 索引越界");
    }

    // 1. 查 LRU 缓存
    auto it = cache_map_.find(index);
    if (it != cache_map_.end()) {
        // 缓存命中：移到链表头部（最近使用）
        cache_list_.splice(cache_list_.begin(), cache_list_, it->second);
        return mylib::result<Sample>::success(
            build_sample(index, it->second->second));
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

    return mylib::result<Sample>::success(
        build_sample(index, cache_list_.front().second));
}

// ========== split 过滤 ==========

std::vector<size_t> DetectDataset::indices_by_split(const std::string& split) const {
    std::vector<size_t> result;
    for (size_t i = 0; i < images_.size(); ++i) {
        if (images_[i].split == split) {
            result.push_back(i);
        }
    }
    return result;
}

// ========== 缓存管理 ==========

void DetectDataset::clear_cache() const {
    cache_list_.clear();
    cache_map_.clear();
}

// ========== 图像加载 + letterbox 预处理 ==========
// 对齐旧分支 streaming_dataset::load_and_letterbox：
// - YOLOv8 标准 letterbox：保持宽高比缩放 + 灰色 padding（114/255）
// - OpenCV BGR → RGB 通道交换
// - 返回 NCHW 布局 float [0,1]
// - 图像缺失或加载失败时生成确定性占位噪声

core::aligned_vector<float> DetectDataset::load_and_letterbox(size_t index) const {
    const auto& img_info = images_[index];

    // 帧条目：以 video_id + frame_index 为准解码真实帧（协议 §5.4），
    // 不走 imread（帧条目的 file_name 是视频名，不是图片）。
    if (img_info.has_video_id && img_info.has_frame_index) {
        cv::Mat frame = decode_video_frame(img_info);
        if (!frame.empty()) {
            letterbox_meta meta;
            auto lb = letterbox_bgr_to_nchw(frame.data, frame.cols, frame.rows,
                                            img_size_, meta);
            if (lb.ok()) {
                return std::move(lb.value());
            }
            print(MES::_war, "视频帧 letterbox 变换失败: {}", lb.message());
        }
        // 视频缺失/解码失败：明确警告后落回确定性占位噪声（不中断训练）
        print(MES::_war, "视频帧解码失败，使用占位图像（样本 {}/{}，video_id={}，frame_index={}）",
              index + 1, images_.size(), img_info.video_id, img_info.frame_index);
        return generate_placeholder(index);
    }

    if (!img_info.file_name.empty()) {
        auto ip = images_dir_ / img_info.file_name;
        // basename 回退：file_name 带子目录前缀（历史 ndjson 转义遗留，如 train/xxx.jpg）
        // 而磁盘 images/ 平铺时，按文件名兜底定位（用户裁定：DSWY 系列不读子目录前缀，
        // 仅按 basename 读图）；原样路径存在（合法嵌套布局）仍按原样优先，不回归。
        bool found = std::filesystem::exists(ip);
        if (!found) {
            const size_t sep = img_info.file_name.find_last_of("/\\");
            if (sep != std::string::npos && sep + 1 < img_info.file_name.size()) {
                const std::string base = img_info.file_name.substr(sep + 1);
                auto bp = images_dir_ / base;
                if (std::filesystem::exists(bp)) {
                    //print(MES::_inf, "图像路径回退 basename 命中: {} -> {}",img_info.file_name, base); 啰嗦。
                    ip = bp;
                    found = true;
                }
            }
        }
        if (found) {
#ifdef USE_OPENCV
            cv::Mat img = cv::imread(ip.string(), cv::IMREAD_COLOR);
            if (!img.empty()) {
                // 委托公共 letterbox 实现（训练/推理同源，语义与原实现逐位一致）
                // 输入为 HWC uint8 BGR（OpenCV 默认布局），输出 NCHW float [0,1] RGB
                letterbox_meta meta;
                auto lb = letterbox_bgr_to_nchw(img.data, img.cols, img.rows,
                                                img_size_, meta);
                if (lb.ok()) {
                    return std::move(lb.value());
                }
                // 公共实现异常输入时落回占位噪声（理论不可达：imread 成功则宽高 > 0）
                print(MES::_war, "letterbox 变换失败: {}", lb.message());
            }
#else
            print(MES::_war, "OpenCV 未启用，无法加载图像: {}", ip.string());
#endif
        }
    }

    // 图像加载失败：生成确定性占位噪声（依赖 index，保证可复现）
    return generate_placeholder(index);
}

// ========== 视频帧解码（video_id → file_name + frame_index）==========

// 按 video_id 在视频取帧缓存中复用已打开的 VideoCapture：
// - 首次访问或视频文件变化时 open(images_dir / video_file_name)
// - set(CAP_PROP_POS_FRAMES, frame_index) 定位后 read 取真实帧（与 T3 标注侧同语义）
// - frame_count > 0 时做越界校验，越界直接返回空 Mat
// - 解码失败返回空 Mat，由调用方落占位噪声；缓存随数据集生命周期自动释放
cv::Mat DetectDataset::decode_video_frame(const ImageEntry& img_info) const {
#ifdef USE_OPENCV
    auto vit = video_files_.find(img_info.video_id);
    if (vit == video_files_.end() || vit->second.empty()) {
        print(MES::_war, "视频帧未找到 video_id={} 对应的视频文件", img_info.video_id);
        return {};
    }

    auto& entry = video_caps_[img_info.video_id];
    const std::string video_path = (images_dir_ / vit->second).string();

    if (!entry.valid || entry.path != video_path) {
        cv::VideoCapture cap;
        if (!cap.open(video_path)) {
            print(MES::_war, "视频打开失败: {}", video_path);
            entry.valid = false;
            return {};
        }
        entry.cap = std::move(cap);
        entry.path = video_path;
        entry.frame_count = static_cast<int>(entry.cap.get(cv::CAP_PROP_FRAME_COUNT));
        entry.valid = true;
    }

    // frame_count 优先取协议 videos[].frame_count（可能更准），否则用 VideoCapture 探测值
    const int count = img_info.frame_count > 0 ? img_info.frame_count : entry.frame_count;
    if (count > 0 && (img_info.frame_index < 0 || img_info.frame_index >= count)) {
        print(MES::_war, "视频帧索引越界: video_id={} frame_index={} frame_count={}",
              img_info.video_id, img_info.frame_index, count);
        return {};
    }

    if (!entry.cap.set(cv::CAP_PROP_POS_FRAMES, img_info.frame_index)) {
        print(MES::_war, "视频帧定位失败: video_id={} frame_index={}",
              img_info.video_id, img_info.frame_index);
        return {};
    }
    cv::Mat frame;
    if (!entry.cap.read(frame) || frame.empty()) {
        print(MES::_war, "视频帧解码失败: video_id={} frame_index={}",
              img_info.video_id, img_info.frame_index);
        return {};
    }
    return frame;
#else
    (void)img_info;
    print(MES::_war, "OpenCV 未启用，无法解码视频帧");
    return {};
#endif
}

// ========== 确定性占位噪声 ==========

core::aligned_vector<float> DetectDataset::generate_placeholder(size_t index) const {
    size_t flat_size = 3u * img_size_ * img_size_;
    core::aligned_vector<float> placeholder(flat_size, 0.0f);
    for (size_t c = 0; c < 3; ++c) {
        for (size_t th = 0; th < img_size_; ++th) {
            for (size_t tw = 0; tw < img_size_; ++tw) {
                size_t idx = c * img_size_ * img_size_ + th * img_size_ + tw;
                placeholder[idx] = static_cast<float>(
                    ((index * 31 + c * 17 + th * 7 + tw * 3) % 256)) / 255.0f;
            }
        }
    }
    print(MES::_war, "使用占位图像（样本 {}/{}，源图像缺失）",
          index + 1, images_.size());
    return placeholder;
}

// ========== 从缓存数据构建 Sample ==========

Sample DetectDataset::build_sample(size_t index, const core::aligned_vector<float>& pixel_data) const {
    Sample sample;
    sample.input = Tensor({3, img_size_, img_size_}, pixel_data);

    const auto& img = images_[index];
    core::aligned_vector<float> tgt;
    if (!img.boxes.empty()) {
        tgt.reserve(img.boxes.size() * 5);
        for (const auto& b : img.boxes) {
            tgt.push_back(static_cast<float>(b.class_id));
            tgt.push_back(b.l);
            tgt.push_back(b.t);
            tgt.push_back(b.r);
            tgt.push_back(b.b);
        }
    }
    size_t num_boxes = img.boxes.size();
    sample.target = Tensor({num_boxes, 5}, std::move(tgt));
    return sample;
}

// ========== COCO annotations 解析 ==========

mylib::result<void> DetectDataset::load_annotations_(
    const std::filesystem::path& coco_path) {
    images_.clear();

    if (!std::filesystem::exists(coco_path)) {
        return mylib::result<void>::failure(
            mylib::error_code::io_error,
            "DetectDataset: COCO 文件不存在: " + coco_path.string());
    }

    // 读取整个文件
    std::ifstream ifs(coco_path, std::ios::binary);
    if (!ifs.is_open()) {
        return mylib::result<void>::failure(
            mylib::error_code::io_error,
            "DetectDataset: 无法打开 COCO 文件: " + coco_path.string());
    }
    std::string content((std::istreambuf_iterator<char>(ifs)),
                         std::istreambuf_iterator<char>());

    // 使用项目自研 JSON 解析器（与旧分支一致）
    auto root = parser::json::json_value::parse(content);
    if (root.is_null() || !root.is_object()) {
        return mylib::result<void>::failure(
            mylib::error_code::parse_error,
            "DetectDataset: COCO JSON 解析失败");
    }

    // 解析 images 数组
    const auto& images_arr = root["images"];
    if (!images_arr.is_array()) {
        return mylib::result<void>::failure(
            mylib::error_code::parse_error,
            "DetectDataset: COCO 缺少 images 数组");
    }

    // 建立 id -> index 映射
    std::unordered_map<int, size_t> id_to_index;
    for (const auto& im : images_arr.as_array()) {
        if (!im.is_object()) continue;
        ImageEntry e;
        e.file_name = im["file_name"].is_string() ? im["file_name"].as_string() : "";
        e.width = im["width"].is_number() ? static_cast<int>(im["width"].as_number()) : 0;
        e.height = im["height"].is_number() ? static_cast<int>(im["height"].as_number()) : 0;
        e.split = im["split"].is_string() ? im["split"].as_string() : "";
        if (e.file_name.empty() || e.width <= 0 || e.height <= 0) continue;

        int id = im["id"].is_number() ? static_cast<int>(im["id"].as_number()) : 0;
        id_to_index[id] = images_.size();
        images_.push_back(std::move(e));
    }

    // 解析 annotations，像素框转归一化中心框
    const auto& anns = root["annotations"];
    if (anns.is_array()) {
        for (const auto& ann : anns.as_array()) {
            if (!ann.is_object()) continue;
            int image_id = ann["image_id"].is_number()
                ? static_cast<int>(ann["image_id"].as_number()) : -1;

            auto it = id_to_index.find(image_id);
            if (it == id_to_index.end()) continue;

            ImageEntry& e = images_[it->second];
            if (!ann["bbox"].is_array() || ann["bbox"].size() < 4) continue;

            float x = static_cast<float>(ann["bbox"][0].as_number());
            float y = static_cast<float>(ann["bbox"][1].as_number());
            float w = static_cast<float>(ann["bbox"][2].as_number());
            float h = static_cast<float>(ann["bbox"][3].as_number());
            if (w <= 0.0f || h <= 0.0f) continue;

            Box b;
            // 像素框转画布系归一化 ltrb（含 letterbox 等比缩放 + padding 映射）
            b = coco_bbox_to_canvas_ltrb(x, y, w, h, e.width, e.height,
                                         static_cast<float>(img_size_));
            b.class_id = ann["category_id"].is_number()
                ? static_cast<int>(ann["category_id"].as_number()) : -1;
            e.boxes.push_back(b);
        }
    }

    // 类别 id 稠密化（升序映射为 0-based 连续 id，兼容稀疏 category_id，
    // 并保证 id < num_classes，防止 loss 端通道索引越界），然后计算类别数
    densify_class_ids();
    std::set<int> class_ids;
    for (const auto& img : images_) {
        for (const auto& box : img.boxes) {
            if (box.class_id >= 0) class_ids.insert(box.class_id);
        }
    }
    num_classes_ = static_cast<int>(class_ids.size());

    // 填充类别名（稠密 id 升序；categories 缺失时保持空向量）
    fill_class_names(root["categories"]);

    // 统计 split 分布
    size_t n_train = 0, n_val = 0, n_test = 0;
    for (const auto& img : images_) {
        if (img.split == "train") ++n_train;
        else if (img.split == "val") ++n_val;
        else if (img.split == "test") ++n_test;
    }
    print(MES::_inf, "DetectDataset 加载完成: {} 张图像，{}张train，{}张val，{}张test，num_classes={}",
          images_.size(), n_train, n_val, n_test, num_classes_);

    return mylib::result<void>::success();
}

} // namespace AI::neural_network::data
