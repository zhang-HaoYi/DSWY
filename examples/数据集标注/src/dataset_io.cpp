// ============================================================================
// @file dataset_io.cpp
// @brief 数据集标注 · 数据集写盘适配层实现
// ----------------------------------------------------------------------------
// coco-pose 实例表序列化从 export.cpp 的 coco_pose_exporter 抽出，供导出与原地
// 保存共用（STANDARDS §8 复用）。DSWY 标识经 parser::dswy::mark_dswy/to_string
// 落地，不另写一套 JSON 序列化。
// ============================================================================

#include "dataset_io.h"

#include "paths.h"

#include <parser/dswy/dswy_codec.h>
#include <parser/json/json_value.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>

namespace anno {
namespace dsio {

using parser::json::json_value;
using paths::to_fs;

namespace {

std::string lower_ascii(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

// 从项目构造 DSWY 数据集：复用 build_instances_json 的实例表文本，经
// load_string(legacy) 重解析后打 DSWY 标识并追加 videos[]。导出与原地保存共用。
bool make_dswy_data(const project& proj, parser::dswy::dataset& out, std::string* err) {
    std::string instances_text;
    std::string build_err;
    if (!build_instances_json(proj, instances_text, &build_err)) {
        if (err) *err = build_err;
        return false;
    }
    auto parsed = parser::dswy::load_string(instances_text,
                                            parser::dswy::read_mode::legacy);
    if (!parsed.ok()) {
        if (err) *err = "实例表重解析失败: " + parsed.error_string();
        return false;
    }
    out = std::move(parsed.value());
    parser::dswy::mark_dswy(out);
    for (const auto& v : proj.videos) {
        parser::dswy::video d;
        d.id = v.id;
        d.file_name = v.file;
        d.width = v.width;
        d.height = v.height;
        d.fps = v.fps;
        d.frame_count = v.frame_count;
        d.split = v.split;
        out.videos.push_back(d);
    }
    out.has_videos = !proj.videos.empty();
    return true;
}

} // namespace

std::string external_name_for(const std::string& source_path, bool is_legacy) {
    (void)is_legacy;
    // 裁定 A：改名仅指协议/称呼命名，落盘仍是原 instances.json。
    // 对外名与源路径恒等，不追加 .dswy 后缀、不新建文件。
    return source_path;
}

bool is_dswy_requested(const project& proj) {
    return !proj.source_is_legacy;
}

bool build_instances_json(const project& proj, std::string& out_text, std::string* err) {
    (void)err;
    static const char* kKptNames[3] = {
        "grass_a_stem_base", "grass_b_stem_base", "grass_c_stem_base"};

    json_value::array_type cats;
    json_value::object_type slots;
    std::vector<int> label_to_cat;
    std::vector<int> label_to_slot;
    int weed_slot = 0;
    for (int i = 0; i < (int)proj.labels.size(); ++i) {
        const auto& l = proj.labels[i];
        std::string lname = l.name;
        std::string low = lower_ascii(lname);
        bool is_crop = low.find("asparagus") != std::string::npos ||
                       low.find("crop") != std::string::npos ||
                       lname.find("作物") != std::string::npos;

        json_value cat;
        cat["id"] = json_value(i + 1);
        cat["name"] = json_value(l.name);
        cat["supercategory"] = json_value(is_crop ? "crop" : "weed");
        json_value::array_type kp, sk;
        int nk = 0;
        int slot = -1;
        if (!is_crop && weed_slot < 3) {
            slot = weed_slot++;
            for (int k = 0; k < 3; ++k) kp.push_back(json_value(kKptNames[k]));
            nk = 3;
        }
        cat["keypoints"] = json_value(kp);
        cat["skeleton"] = json_value(sk);
        cat["num_keypoints"] = json_value(nk);
        slots[std::to_string(i + 1)] = slot >= 0 ? json_value(slot) : json_value();
        cats.push_back(cat);
        label_to_cat.push_back(i + 1);
        label_to_slot.push_back(slot);
    }

    // 写回源文件的 v 口径：source_v_accurate 决定数值翻转，0 恒不变。
    // legacy 魔改文件（准确=2/遮挡=1）写回 2/1；标准 COCO 与 DSWY（准确=2/遮挡=1，
    // 此处由源口径决定）按源值写回，不在保存阶段强制翻转。
    const int v_accurate = proj.source_v_accurate;
    const int v_occluded = (proj.source_v_accurate == 1) ? 2 : 1;

    json_value::array_type imgs, anns;
    int ann_id = 1;
    for (int i = 0; i < (int)proj.images.size(); ++i) {
        const auto& im = proj.images[i];
        json_value img;
        img["id"] = json_value(i + 1);
        // 平铺口径：file_name 写回 im.file 本身（导入侧已按 basename 在 images/ 下定位），
        // 不再注入 train/ 等子目录前缀（前缀是历史 ndjson 转义遗留 bug，用户裁定一并修）；
        // 帧条目的 file 语义按协议为所属视频 file_name，保持原样不动。
        img["file_name"] = json_value(im.file);
        img["width"] = json_value(im.width);
        img["height"] = json_value(im.height);
        // split 写真实值：优先用源文件 images[].split（导入期保留），缺失时回退既有的
        // train 缺省口径，保证旧链路（indices_by_split("train") 等）行为不回归。
        img["split"] = json_value(im.split.empty() ? "train" : im.split);
        // 帧即图片：video_id + frame_index 成对写出，标注照常挂 image_id。
        if (im.is_frame) {
            img["video_id"] = json_value(im.video_id);
            img["frame_index"] = json_value(im.frame_index);
        }
        imgs.push_back(img);

        int cat_idx = 0;
        for (const auto& b : im.boxes) {
            for (int k = 0; k < (int)proj.labels.size(); ++k)
                if (proj.labels[k].id == b.label_id) { cat_idx = k; break; }
            int slot = label_to_slot.empty() ? -1 : label_to_slot[cat_idx];
            json_value ann;
            ann["id"] = json_value(ann_id++);
            ann["image_id"] = json_value(i + 1);
            ann["category_id"] = json_value(label_to_cat.empty() ? 1 : label_to_cat[cat_idx]);
            json_value::array_type bbox;
            bbox.push_back(json_value(b.x));
            bbox.push_back(json_value(b.y));
            bbox.push_back(json_value(b.w));
            bbox.push_back(json_value(b.h));
            ann["bbox"] = json_value(bbox);
            ann["area"] = json_value(b.w * b.h);
            ann["iscrowd"] = json_value(0);

            json_value::array_type kpts;
            for (int k = 0; k < 9; ++k) kpts.push_back(json_value(0.0));
            int nk = 0;
            bool prot = (b.kind == anno::box_kind::protected_box);
            const anno::keypoint* ap = prot ? nullptr : b.attached_point();
            if (ap && slot >= 0) {
                kpts[slot * 3 + 0] = json_value(ap->x);
                kpts[slot * 3 + 1] = json_value(ap->y);
                kpts[slot * 3 + 2] = json_value(
                    (ap->kind == anno::point_kind::accurate) ? v_accurate : v_occluded);
                nk = 1;
            }
            ann["keypoints"] = json_value(kpts);
            ann["num_keypoints"] = json_value(nk);
            anns.push_back(ann);
        }
    }

    json_value info;
    info["description"] = json_value("Dataset saved by 数据集标注工具 (结构保真写回)");
    info["task"] = json_value("pose");
    info["schema_source"] = json_value("src/keypoint_schema.py");
    info["num_classes"] = json_value((int)proj.labels.size());
    json_value::array_type class_names;
    for (const auto& l : proj.labels) class_names.push_back(json_value(l.name));
    info["class_names"] = json_value(class_names);
    json_value::array_type kpt_shape;
    kpt_shape.push_back(json_value(3));
    kpt_shape.push_back(json_value(3));
    info["kpt_shape"] = json_value(kpt_shape);
    json_value::array_type flip_idx;
    for (int i = 0; i < 3; ++i) flip_idx.push_back(json_value(i));
    info["flip_idx"] = json_value(flip_idx);
    info["keypoint_slot_by_category"] = json_value(slots);
    json_value::object_type vmap;
    vmap["accurate"] = json_value(v_accurate);
    vmap["occluded"] = json_value(v_occluded);
    info["keypoint_v_mapping"] = json_value(vmap);
    info["keypoint_meaning_ascii"] = json_value(
        "stem base / growth point (laser-effective destruction point), NOT leaf center");
    info["zero_coord_when_absent"] = json_value(true);
    info["protected_crop_keypoint_placeholder"] = json_value(true);
    info["note"] = json_value(
        "keypoints are absolute pixels and follow their box's category slot; "
        "keypoint_v_mapping states the v code for accurate/occluded points; "
        "v==0 always stores coordinates 0; protected boxes always export a 9-zeros "
        "structural placeholder; frame entries reuse image_id annotation logic.");

    json_value root;
    root["info"] = info;
    root["categories"] = json_value(cats);
    root["images"] = json_value(imgs);
    root["annotations"] = json_value(anns);
    out_text = root.serialize();
    return true;
}

bool save_in_place(const project& proj, std::string* err) {
    if (proj.source_path.empty()) {
        if (err) *err = "没有源数据集路径，无法原地保存";
        return false;
    }
    std::string instances_text;
    std::string build_err;
    if (!build_instances_json(proj, instances_text, &build_err)) {
        if (err) *err = build_err;
        return false;
    }

    auto parsed = parser::dswy::load_string(instances_text,
                                            parser::dswy::read_mode::legacy);
    if (!parsed.ok()) {
        if (err) *err = "实例表重解析失败: " + parsed.error_string();
        return false;
    }
    parser::dswy::dataset& data = parsed.value();

    if (!proj.source_is_legacy) {
        // DSWY：写 info.protocol/protocol_version；视频与通识点字段由数据集登记承载。
        parser::dswy::mark_dswy(data);
        for (const auto& v : proj.videos) {
            parser::dswy::video d;
            d.id = v.id;
            d.file_name = v.file;
            d.width = v.width;
            d.height = v.height;
            d.fps = v.fps;
            d.frame_count = v.frame_count;
            d.split = v.split;
            data.videos.push_back(d);
        }
        data.has_videos = !proj.videos.empty();
    }

    auto wr = parser::dswy::save_file(to_fs(proj.source_path), data);
    if (!wr.ok()) {
        if (err) *err = "写回失败: " + wr.error_string();
        return false;
    }
    return true;
}

bool save_full_directory(const project& proj, const std::string& root, std::string* err) {
    if (root.empty()) {
        if (err) *err = "导出目录为空";
        return false;
    }
    namespace fsx = std::filesystem;
    fsx::path root_path = to_fs(root);
    fsx::path img_dir = root_path / "images";
    auto mk = file::mkdir(img_dir, true);
    if (!mk.ok() && !fsx::is_directory(img_dir)) {
        if (err) *err = "创建 images/ 目录失败: " + mk.error_string();
        return false;
    }

    // 构造 DSWY 数据集（带 protocol/protocol_version 与 videos[]），复用原地保存同一套
    // 实例表序列化 + DSWY 标识逻辑（STANDARDS §8），不另写一套 JSON 序列化。
    parser::dswy::dataset data;
    std::string build_err;
    if (!make_dswy_data(proj, data, &build_err)) {
        if (err) *err = build_err;
        return false;
    }

    // 复制图片到 images/：文件名固定取 im.file 的 basename，与原 coco_pose_exporter 同口径。
    int skipped = 0;
    for (const auto& im : proj.images) {
        fsx::path src = to_fs(im.file);
        if (!src.is_absolute()) src = to_fs(proj.image_dir) / src;
        fsx::path dst = img_dir / to_fs(im.file).filename();
        std::error_code ec;
        if (fsx::exists(src)) {
            fsx::copy_file(src, dst, fsx::copy_options::overwrite_existing, ec);
            if (ec) ++skipped;
        } else {
            ++skipped;
        }
    }

    auto wr = parser::dswy::save_file(root_path / "annotations" / "instances.json", data);
    if (!wr.ok()) {
        if (err) *err = "写 instances.json 失败: " + wr.error_string();
        return false;
    }
    if (skipped > 0 && err) {
        *err = "已导出，" + std::to_string(skipped) +
               " 张图片复制失败（源文件缺失或无权限）";
    }
    return true;
}

} // namespace dsio
} // namespace anno
