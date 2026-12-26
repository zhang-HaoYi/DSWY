// dswy_dataset.cpp - DSWY_data_json 直读实现
//
// 复用 T1 dswy_codec 读入协议数据（auto_detect：有 protocol 走 DSWY、
// 无 protocol 走 legacy 且 v 不翻转），转换为 DetectDataset 的 ImageEntry
// 产出 [N,5]；所属关键点与通识关键点消费到 DswyKeypoint 列表。
// DSWY 分支按统一口径 0=不存在/1=遮挡/2=准确（v=2 不降级，§9.3）。

#include "AI/neural_network/data/dswy_dataset.h"

#include <algorithm>
#include <cstdlib>
#include <map>
#include <set>
#include <unordered_map>

#include "parser/dswy/dswy_codec.h"
#include "parser/dswy/dswy_data.h"

namespace AI::neural_network::data {

namespace {

// DSWY visibility（0/1/2 统一口径）→ 本库 DswyKeypoint 口径：逐值透传，不降级
dswy_visibility to_visibility(parser::dswy::visibility v) {
    switch (v) {
        case parser::dswy::visibility::occluded: return dswy_visibility::occluded;
        case parser::dswy::visibility::visible:  return dswy_visibility::visible;
        case parser::dswy::visibility::absent:
        default:                                 return dswy_visibility::absent;
    }
}

} // anonymous namespace

DswyDataset::DswyDataset(std::vector<ImageEntry> images,
                         const std::filesystem::path& images_dir,
                         size_t img_size,
                         size_t cache_size,
                         std::vector<std::vector<DswyKeypoint>> keypoints_by_image,
                         bool has_video_frames,
                         bool is_legacy,
                         std::unordered_map<int, std::string> video_files,
                         DswyMeta meta)
    : DetectDataset(std::move(images), images_dir, img_size, cache_size,
                    std::move(video_files))
    , keypoints_by_image_(std::move(keypoints_by_image))
    , has_video_frames_(has_video_frames)
    , is_legacy_(is_legacy)
    , meta_(std::move(meta)) {}

mylib::result<DswyDataset> DswyDataset::load_file(
    const std::filesystem::path& dswy_path,
    const std::filesystem::path& images_dir,
    size_t img_size,
    size_t cache_size) {
    auto load_res = parser::dswy::load_file(dswy_path,
                                            parser::dswy::read_mode::auto_detect);
    if (!load_res.ok()) {
        return mylib::result<DswyDataset>::failure(
            mylib::error_code::parse_error,
            "DswyDataset::load_file: " + load_res.error_string());
    }
    const auto& ds = load_res.value();
    if (ds.images.empty()) {
        return mylib::result<DswyDataset>::failure(
            mylib::error_code::parse_error,
            "DswyDataset::load_file: DSWY images 为空");
    }

    // videos[]：video_id → file_name / frame_count，供帧条目按 video_id 定位视频文件
    std::unordered_map<int, std::string> video_files;
    std::unordered_map<int, int> video_frame_counts;
    for (const auto& v : ds.videos) {
        if (v.file_name.empty()) continue;
        video_files[v.id] = v.file_name;
        video_frame_counts[v.id] = v.frame_count;
    }

    // 第一遍：images（含视频帧条目）→ ImageEntry，建立 COCO id → 内部索引映射
    std::vector<ImageEntry> images;
    std::map<int, size_t> id_to_index;
    bool has_video_frames = false;
    for (const auto& im : ds.images) {
        if (im.file_name.empty() || im.width <= 0 || im.height <= 0) continue;
        ImageEntry e;
        e.file_name = im.file_name;
        e.width = im.width;
        e.height = im.height;
        e.split = im.split;
        if (im.has_video_id) {
            has_video_frames = true;
            e.has_video_id = true;
            e.video_id = im.video_id;
            auto fc = video_frame_counts.find(im.video_id);
            if (fc != video_frame_counts.end()) e.frame_count = fc->second;
        }
        if (im.has_frame_index) {
            e.has_frame_index = true;
            e.frame_index = im.frame_index;
        }
        id_to_index[im.id] = images.size();
        images.push_back(std::move(e));
    }
    if (images.empty()) {
        return mylib::result<DswyDataset>::failure(
            mylib::error_code::parse_error,
            "DswyDataset::load_file: 无有效图像条目");
    }

    // 按内部分组初始化关键点容器
    std::vector<std::vector<DswyKeypoint>> keypoints_by_image(images.size());

    // 第二遍：annotations → Box（复用 DetectDataset::coco_bbox_to_canvas_ltrb）
    // 同槽位顺序收集所属关键点；v 逐值透传（DSWY 统一口径，v=2 不降级）
    std::map<int, size_t> ann_id_to_index;
    for (const auto& ann : ds.annotations) {
        auto it = id_to_index.find(ann.image_id);
        if (it == id_to_index.end()) continue;
        const size_t image_index = it->second;
        ImageEntry& e = images[image_index];
        if (ann.bbox.size() < 4) continue;
        const float x = static_cast<float>(ann.bbox[0]);
        const float y = static_cast<float>(ann.bbox[1]);
        const float w = static_cast<float>(ann.bbox[2]);
        const float h = static_cast<float>(ann.bbox[3]);
        if (w <= 0.0f || h <= 0.0f) continue;

        Box b = coco_bbox_to_canvas_ltrb(x, y, w, h, e.width, e.height,
                                         static_cast<float>(img_size));
        b.class_id = ann.category_id;
        const int annotation_index = static_cast<int>(e.boxes.size());
        e.boxes.push_back(b);
        ann_id_to_index[ann.id] = annotation_index;

        // 所属关键点（COCO-pose 三元组）：v 按 DSWY 统一口径逐值透传
        for (size_t k = 0; k + 2 < ann.keypoints.size(); k += 3) {
            const int v = static_cast<int>(ann.keypoints[k + 2]);
            if (v < 0 || v > 2) continue;
            DswyKeypoint kp;
            kp.type_id = -1;
            kp.x = static_cast<float>(ann.keypoints[k]);
            kp.y = static_cast<float>(ann.keypoints[k + 1]);
            kp.v = to_visibility(static_cast<parser::dswy::visibility>(v));
            kp.image_index = static_cast<int>(image_index);
            kp.annotation_index = annotation_index;
            kp.slot = static_cast<int>(k / 3);
            keypoints_by_image[image_index].push_back(kp);
        }
    }

    // 第三遍：generic_keypoints（两级挂载统一表）→ 通识关键点
    for (const auto& gk : ds.generic_keypoints) {
        auto it = id_to_index.find(gk.image_id);
        if (it == id_to_index.end()) continue;
        DswyKeypoint kp;
        kp.type_id = gk.type_id;
        kp.instance_id = gk.instance_id;
        kp.has_instance_id = gk.has_instance_id;
        kp.x = static_cast<float>(gk.x);
        kp.y = static_cast<float>(gk.y);
        kp.v = to_visibility(gk.v);
        kp.image_index = static_cast<int>(it->second);
        kp.from_generic = true;
        if (gk.has_annotation_id) {
            auto ann_it = ann_id_to_index.find(gk.annotation_id);
            if (ann_it != ann_id_to_index.end()) {
                kp.annotation_index = static_cast<int>(ann_it->second);
            }
        }
        keypoints_by_image[it->second].push_back(kp);
    }

    // ── 元数据（kpt_shape / keypoint_slot_by_category / categories.protected）──
    // 类别表按「稠密 class_id 升序」排：与 DetectDataset 的 densify 同源（同图 boxes 的
    // 原始 category_id 去重升序），下标即训练侧 class_id。未知/缺失字段保持缺省，
    // 由消费方做确定性拒绝，不猜值。
    DswyMeta meta;
    {
        std::set<int> ids;
        for (const auto& img : images) {
            for (const auto& b : img.boxes) {
                if (b.class_id >= 0) ids.insert(b.class_id);
            }
        }
        std::map<int, const parser::dswy::category*> cat_of;
        for (const auto& c : ds.categories) cat_of[c.id] = &c;
        std::map<int, int> slot_of_cat;
        const auto& info_extra = ds.info_data.extra;
        if (info_extra.is_object()) {
            const auto& obj = info_extra.as_object();
            auto shp = obj.find("kpt_shape");
            if (shp != obj.end() && shp->second.is_array()) {
                for (const auto& x : shp->second.as_array()) {
                    if (x.is_number()) meta.kpt_shape.push_back(static_cast<int>(x.as_number()));
                }
            }
            auto sl = obj.find("keypoint_slot_by_category");
            if (sl != obj.end() && sl->second.is_object()) {
                for (const auto& kv : sl->second.as_object()) {
                    if (!kv.second.is_number()) continue;
                    const int cid = std::atoi(kv.first.c_str());
                    slot_of_cat[cid] = static_cast<int>(kv.second.as_number());
                }
            }
        }
        for (int dense_id : ids) {
            DswyCategoryMeta m;
            m.id = dense_id;
            auto cit = cat_of.find(dense_id);
            if (cit != cat_of.end()) {
                m.name = cit->second->name;
                m.protected_flag = cit->second->protected_flag;
                m.keypoints = cit->second->keypoints;
            }
            auto sit = slot_of_cat.find(dense_id);
            if (!m.protected_flag && sit != slot_of_cat.end()) {
                m.keypoint_slot = sit->second;
            }
            meta.categories.push_back(std::move(m));
        }
    }

    DswyDataset result(std::move(images), images_dir, img_size, cache_size,
                       std::move(keypoints_by_image), has_video_frames,
                       ds.is_legacy, std::move(video_files), std::move(meta));
    // 类别名（稠密 id 升序；categories 缺失时保持空向量）
    // 所属点/通识点的 class_id 已由 category_id 稠密化到 [0,num_classes)，
    // class_names 仅作展示，缺失时调用方回退显示数值。
    return mylib::result<DswyDataset>::success(std::move(result));
}

std::vector<DswyKeypoint> DswyDataset::keypoints_for_image(size_t image_index) const {
    if (image_index >= keypoints_by_image_.size()) return {};
    return keypoints_by_image_[image_index];
}

bool DswyDataset::image_size(size_t index, int& width, int& height) const {
    if (index >= images_.size()) return false;
    width = images_[index].width;
    height = images_[index].height;
    return width > 0 && height > 0;
}

} // namespace AI::neural_network::data
