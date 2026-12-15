// ============================================================================
// @file export.cpp
// @brief 数据集标注 · 导出注册器与内置导出器实现
// ----------------------------------------------------------------------------

#include "export.h"
#include "paths.h"

#include <parser/json/json_value.h>

#include <filesystem>
#include <utility>

namespace anno {
namespace exp {

// ---- exporter 默认实现 ----
std::string exporter::default_target(const project& proj) const {
    std::string base = proj.name.empty() ? "dataset" : proj.name;
    return base + "_" + id();
}

// ---- 注册表 ----
registry& registry::get() {
    static registry inst;
    return inst;
}

void registry::add(std::unique_ptr<exporter> e) {
    if (!e) return;
    for (auto& old : exporters_) {
        if (old->id() == e->id()) {
            old = std::move(e);
            return;
        }
    }
    exporters_.push_back(std::move(e));
}

const std::vector<std::unique_ptr<exporter>>& registry::list() const {
    return exporters_;
}

exporter* registry::find(const std::string& id) const {
    for (const auto& e : exporters_)
        if (e->id() == id) return e.get();
    return nullptr;
}

// ---- 内置导出器（委托 project 的实现）----

// YOLO：目录型，labels/*.txt + classes.txt
class yolo_exporter : public exporter {
public:
    std::string id() const override { return "yolo"; }
    std::string name() const override { return "YOLO 格式（labels/*.txt + classes.txt）"; }
    std::string description() const override { return "每图一个 txt，归一化 cx cy w h"; }
    bool target_is_directory() const override { return true; }
    std::string default_target(const project& proj) const override {
        return (proj.name.empty() ? "dataset" : proj.name) + "_yolo";
    }
    bool export_to(const project& proj, const std::string& target, std::string* err) override {
        return proj.export_yolo(target, err);
    }
};

// VOC XML：目录型，Annotations/*.xml
class voc_exporter : public exporter {
public:
    std::string id() const override { return "voc"; }
    std::string name() const override { return "VOC XML 格式（Annotations/*.xml）"; }
    std::string description() const override { return "Pascal VOC 目标检测 XML"; }
    bool target_is_directory() const override { return true; }
    std::string default_target(const project& proj) const override {
        return (proj.name.empty() ? "dataset" : proj.name) + "_voc";
    }
    bool export_to(const project& proj, const std::string& target, std::string* err) override {
        return proj.export_voc(target, err);
    }
};

// CSV：单文件
class csv_exporter : public exporter {
public:
    std::string id() const override { return "csv"; }
    std::string name() const override { return "单一 CSV 文件"; }
    std::string description() const override { return "filename,label,xmin,ymin,xmax,ymax,width,height"; }
    bool target_is_directory() const override { return false; }
    std::string default_target(const project&) const override { return "annotations.csv"; }
    bool export_to(const project& proj, const std::string& target, std::string* err) override {
        return proj.export_csv(target, err);
    }
};

// COCO-Pose JSON：目录型，annotations/instances.json + images/（复制图片）
// schema 参考 除草机-框选-关键点模型/视觉识别数据集/2026-11数据集打标-新（魔改变体）：
// info/categories/images/annotations。关键点跟随框：杂草1→生长点1（slot 0）；
// v 映射默认 准确点=1/遮挡点=2（当前框架约定），可反转为 2/1；
// v==0 存 0、保护框恒 9 零占位（不参与关键点学习）是项目不变量。
class coco_pose_exporter : public exporter {
public:
    std::string id() const override { return "coco-pose-json"; }
    std::string name() const override { return "COCO-Pose JSON（annotations/instances.json + images/）"; }
    std::string description() const override {
        return "兼容除草机位姿训练流水线：跟随框关键点（杂草1→生长点1），train split";
    }
    bool target_is_directory() const override { return true; }
    std::string default_target(const project& proj) const override {
        return (proj.name.empty() ? "dataset" : proj.name) + "_coco_pose";
    }
    bool export_to(const project& proj, const std::string& target, std::string* err) override {
        namespace fsx = std::filesystem;
        using parser::json::json_value;
        using paths::to_fs;

        // 位姿 schema 与上游 keypoint_schema.py 对齐（3 类别槽 x 3 值）
        static const char* kKptNames[3] = {
            "grass_a_stem_base", "grass_b_stem_base", "grass_c_stem_base"};

        fsx::path root = to_fs(target);
        fsx::path img_dir = root / "images";
        auto mk = file::mkdir(img_dir, true);
        if (!mk.ok() && !fsx::is_directory(img_dir)) {
            if (err) *err = "创建 images/ 目录失败: " + mk.error_string();
            return false;
        }

        // ---- categories：按标签顺序 id 从 1 开始 ----
        // 受保护作物（asparagus/crop/作物）无关键点槽；其余按出现顺序取草类槽 0-2
        json_value::array_type cats;
        json_value::object_type slots;   // keypoint_slot_by_category
        std::vector<int> label_to_cat;
        std::vector<int> label_to_slot;  // 类别 → 关键点槽位（-1=无槽）
        int weed_slot = 0;
        for (int i = 0; i < (int)proj.labels.size(); ++i) {
            const auto& l = proj.labels[i];
            std::string lname = l.name;
            std::string low = lname;
            for (auto& c : low) c = (char)std::tolower((unsigned char)c);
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

        // v 映射：默认 准确点=1/遮挡点=2（当前框架约定）；反转后=准确2/遮挡1
        const int v_accurate = proj.kpt_v_invert ? 2 : 1;
        const int v_occluded = proj.kpt_v_invert ? 1 : 2;

        // ---- images / annotations ----
        json_value::array_type imgs, anns;
        int ann_id = 1, skipped = 0, normal_pts = 0;
        for (int i = 0; i < (int)proj.images.size(); ++i) {
            const auto& im = proj.images[i];
            json_value img;
            img["id"] = json_value(i + 1);
            img["file_name"] = json_value("train/" + im.file);
            img["width"] = json_value(im.width);
            img["height"] = json_value(im.height);
            img["split"] = json_value("train");
            imgs.push_back(img);

            // 复制图片到 images/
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
                // 关键点：3 槽 x (x,y,v)，v==0 坐标存 0（项目不变量）。
                // 保护框恒 9 零占位（不参与关键点学习）；普通框的跟随点写入
                // 自身类别的槽位（如杂草1→生长点1=slot 0），每框至多 1 个点。
                json_value::array_type kpts;
                for (int k = 0; k < 9; ++k) kpts.push_back(json_value(0.0));
                int nk = 0;
                bool prot = (b.kind == anno::box_kind::protected_box);
                // coco-pose-json 只认附属关键点（每框至多 1 个）；
                // 普通关键点（YOLO 语义）不进 coco，导出时计数提醒
                for (const auto& p : b.points)
                    if (p.role == anno::point_role::normal) ++normal_pts;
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

        // ---- info ----
        json_value info;
        info["description"] = json_value("Dataset exported by 数据集标注工具 (coco-pose-json)");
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
        flip_idx.push_back(json_value(0));
        flip_idx.push_back(json_value(1));
        flip_idx.push_back(json_value(2));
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
            "keypoints are absolute pixels and follow their box's category slot (weed1 -> growth "
            "point 1); keypoint_v_mapping states the v code for accurate/occluded points "
            "(default accurate=1/occluded=2 per project framework, invertible to 2/1); "
            "v==0 always stores coordinates 0 (project invariant); protected boxes always export "
            "a 9-zeros structural placeholder to survive ultralytics convert_coco(use_keypoints=True), "
            "NOT ground truth and NOT keypoint-learned; images[].split records the ultralytics split");

        json_value root_val;
        root_val["info"] = info;
        root_val["categories"] = json_value(cats);
        root_val["images"] = json_value(imgs);
        root_val["annotations"] = json_value(anns);

        file::write_options wopts;
        wopts.create_parents = true;
        auto wr = file::write_text(root / "annotations" / "instances.json",
                                   root_val.serialize(), wopts);
        if (!wr.ok()) {
            if (err) *err = "写 instances.json 失败: " + wr.error_string();
            return false;
        }
        if ((skipped > 0 || normal_pts > 0) && err) {
            std::string note = "已导出";
            if (skipped > 0)
                note += "，" + std::to_string(skipped) + " 张图片复制失败（源文件缺失或无权限）";
            if (normal_pts > 0)
                note += "，" + std::to_string(normal_pts) +
                        " 个普通关键点未参与 coco-pose 导出（该格式只用附属点）";
            *err = note;
        }
        return true;
    }
};

void register_builtin_exporters() {
    auto& reg = registry::get();
    // 【扩展口】自定义数据集导出器在此追加 reg.add(std::make_unique<my_exporter>());
    reg.add(std::make_unique<yolo_exporter>());
    reg.add(std::make_unique<voc_exporter>());
    reg.add(std::make_unique<csv_exporter>());
    reg.add(std::make_unique<coco_pose_exporter>());
}

} // namespace exp
} // namespace anno
