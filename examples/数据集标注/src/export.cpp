// ============================================================================
// @file export.cpp
// @brief 数据集标注 · 导出注册器与内置导出器实现
// ----------------------------------------------------------------------------

#include "export.h"
#include "dataset_io.h"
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

// YOLO：目录型，images/{split}/ + labels/{split}/ + classes.txt（根目录）
class yolo_exporter : public exporter {
public:
    std::string id() const override { return "yolo"; }
    std::string name() const override { return "YOLO 格式（images/labels 按 train val test 分目录）"; }
    std::string description() const override {
        return "按 split 分目录：images/{train,val,test}/ 与 labels/{train,val,test}/，"
               "每图一个 txt，归一化 cx cy w h；classes.txt 在根目录";
    }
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
    std::string description() const override {
        return "filename,label,xmin,ymin,xmax,ymax,width,height,split（末列 split 为真值）";
    }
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
// images[].file_name 平铺口径（写 im.file 本身，不注入子目录前缀），
// images[].split 写真实值（缺省 train），均由 build_instances_json 统一承载。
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
        using paths::to_fs;

        fsx::path root = to_fs(target);
        fsx::path img_dir = root / "images";
        auto mk = file::mkdir(img_dir, true);
        if (!mk.ok() && !fsx::is_directory(img_dir)) {
            if (err) *err = "创建 images/ 目录失败: " + mk.error_string();
            return false;
        }

        // 实例表序列化复用 dataset_io（与原地保存同一套逻辑，STANDARDS §8）。
        // 导出沿用导出对话框的 v 反转开关：用临时副本覆盖源 v 口径。
        project export_proj = proj;
        export_proj.source_v_accurate = proj.kpt_v_invert ? 2 : 1;
        std::string text;
        std::string build_err;
        if (!dsio::build_instances_json(export_proj, text, &build_err)) {
            if (err) *err = build_err;
            return false;
        }

        // 复制图片到 images/
        int skipped = 0, normal_pts = 0;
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
            for (const auto& b : im.boxes)
                for (const auto& p : b.points)
                    if (p.role == anno::point_role::normal) ++normal_pts;
        }

        file::write_options wopts;
        wopts.create_parents = true;
        auto wr = file::write_text(root / "annotations" / "instances.json", text, wopts);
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

// DSWY 完整目录：annotations/instances.json（info.protocol=DSWY_data_json）+ images/（复制图片）。
// 与 coco_pose_exporter 同为目录型；区别是实例表带 DSWY 标识、videos[]，文件名固定 instances.json。
// 序列化与图片复制统一委托 dsio::save_full_directory（STANDARDS §8 复用），与从头标注首次保存同一份实现。
class dswy_exporter : public exporter {
public:
    std::string id() const override { return "dswy"; }
    std::string name() const override { return "DSWY 完整目录（annotations/instances.json + images/）"; }
    std::string description() const override {
        return "带 info.protocol=DSWY_data_json 的 instances.json，图片复制到 images/，"
               "视频登记 videos[] 一并写出；model/CLI 可直接传此目录训练";
    }
    bool target_is_directory() const override { return true; }
    std::string default_target(const project& proj) const override {
        return (proj.name.empty() ? "dataset" : proj.name) + "_dswy";
    }
    bool export_to(const project& proj, const std::string& target, std::string* err) override {
        project export_proj = proj;
        // 导出沿用导出对话框的 v 反转开关：用临时副本覆盖源 v 口径（同 coco_pose_exporter）。
        export_proj.source_v_accurate = proj.kpt_v_invert ? 2 : 1;
        return dsio::save_full_directory(export_proj, target, err);
    }
};

void register_builtin_exporters() {
    auto& reg = registry::get();
    // 【扩展口】自定义数据集导出器在此追加 reg.add(std::make_unique<my_exporter>());
    reg.add(std::make_unique<yolo_exporter>());
    reg.add(std::make_unique<voc_exporter>());
    reg.add(std::make_unique<csv_exporter>());
    reg.add(std::make_unique<coco_pose_exporter>());
    reg.add(std::make_unique<dswy_exporter>());
}

} // namespace exp
} // namespace anno
