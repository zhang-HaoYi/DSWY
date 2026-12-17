// ============================================================================
// @file import.cpp
// @brief 数据集标注 · 导入注册器与内置导入器实现
// ----------------------------------------------------------------------------

#include "import.h"
#include "paths.h"

#include <parser/json/json_value.h>

#include <cctype>
#include <filesystem>
#include <map>
#include <utility>

namespace anno {
namespace imp {

// ---- importer 默认实现 ----
bool importer::can_import(const std::string&) const {
    return false;
}

// ---- 注册表 ----
registry& registry::get() {
    static registry inst;
    return inst;
}

void registry::add(std::unique_ptr<importer> imp) {
    if (!imp) return;
    for (auto& old : importers_) {
        if (old->id() == imp->id()) {
            old = std::move(imp);
            return;
        }
    }
    importers_.push_back(std::move(imp));
}

const std::vector<std::unique_ptr<importer>>& registry::list() const {
    return importers_;
}

importer* registry::find(const std::string& id) const {
    for (const auto& e : importers_)
        if (e->id() == id) return e.get();
    return nullptr;
}

importer* registry::sniff(const std::string& source) const {
    for (const auto& e : importers_)
        if (e->can_import(source)) return e.get();
    return nullptr;
}

namespace {

using parser::json::json_value;
namespace fsx = std::filesystem;

std::string lower_ascii(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

bool read_json_file(const std::string& source, json_value& out, std::string* err) {
    auto rd = file::read_text(paths::to_fs(source));
    if (!rd.ok()) {
        if (err) *err = "读取失败: " + rd.error_string();
        return false;
    }
    try {
        out = json_value::parse(rd.value());
    } catch (const std::exception& e) {
        if (err) *err = std::string("JSON 解析失败: ") + e.what();
        return false;
    }
    return true;
}

// COCO-Pose JSON（魔改变体）导入器：
// schema 与 export.cpp 的 coco_pose_exporter 对齐——info/categories/images/annotations；
// categories[].supercategory=="crop" → 保护框（导出恒 9 零占位），"weed" → 普通框；
// 关键点跟随框（杂草1→生长点1）：annotation.keypoints 按 keypoint_slot_by_category
// 取所属类别槽位，v 非 0 即建点（v 映射见 info.keypoint_v_mapping，默认准确1/遮挡2）。
class coco_pose_importer : public importer {
public:
    std::string id() const override { return "coco-pose-json"; }
    std::string name() const override { return "COCO-Pose JSON（annotations/instances.json）"; }
    std::string description() const override {
        return "除草机位姿训练流水线数据集：跟随框关键点（杂草1→生长点1），导入后可继续标注并回导";
    }

    bool can_import(const std::string& source) const override {
        json_value root;
        if (!read_json_file(source, root, nullptr)) return false;
        if (!root.is_object()) return false;
        const json_value& info = root["info"];
        if (info.is_object() && info["task"].is_string()) {
            std::string task = lower_ascii(info["task"].as_string());
            // 兼容 detect 任务集（如 face-dataset2）：按 A2 legacy 可读，无关键点时仍可打开。
            if (task == "pose" || task == "detect") return true;
            if (task.find("pose") != std::string::npos ||
                task.find("detect") != std::string::npos) return true;
        }
        // 兜底嗅探：coco 骨架（images/annotations/categories 三表齐全）即认领。
        // detect 集（face-dataset2）类别无 supercategory/keypoints，原兜底会失败，
        // 这里放宽到 coco 三表结构，保证 legacy 可读。
        const json_value& cats = root["categories"];
        if (root["images"].is_array() && root["annotations"].is_array() &&
            cats.is_array() && !cats.as_array().empty()) {
            return true;
        }
        return false;
    }

    bool import_from(const std::string& source, project& out, std::string* err) override {
        json_value root;
        if (!read_json_file(source, root, err)) return false;
        if (!root.is_object()) {
            if (err) *err = "JSON 根节点不是对象";
            return false;
        }

        // ---- 数据集根目录与图片目录定位 ----
        // 标注文件通常位于 <数据集>/annotations/instances.json，图片在 <数据集>/images/；
        // 兼容标注文件与图片同级的布局。
        fsx::path src_path = paths::to_fs(source);
        fsx::path base_dir = src_path.parent_path();
        fsx::path img_dir = base_dir / "images";
        if (!fsx::is_directory(img_dir) && base_dir.parent_path().has_parent_path()) {
            fsx::path up = base_dir.parent_path() / "images";
            if (fsx::is_directory(up)) {
                base_dir = base_dir.parent_path();
                img_dir = up;
            }
        }

        project proj;
        proj.name = paths::from_fs(base_dir.filename());
        if (proj.name.empty()) proj.name = "导入数据集";
        proj.image_dir = paths::from_fs(img_dir);

        const json_value& info = root["info"];

        // ---- v 映射（默认 准确1/遮挡2，与当前框架约定一致）----
        int v_accurate = 1, v_occluded = 2;
        if (info.is_object() && info["keypoint_v_mapping"].is_object()) {
            const auto& vm = info["keypoint_v_mapping"].as_object();
            auto a = vm.find("accurate");
            if (a != vm.end() && a->second.is_number()) v_accurate = a->second.as_int();
            auto o = vm.find("occluded");
            if (o != vm.end() && o->second.is_number()) v_occluded = o->second.as_int();
        }
        proj.kpt_v_invert = (v_accurate == 2 && v_occluded == 1);

        // ---- 源路径回填（R8：打开即修改现有数据集）----
        proj.source_path = source;
        // DSWY 文件 info.protocol 存在且合法时为 DSWY 口径；否则 legacy。
        const bool has_protocol = info.is_object() && info["protocol"].is_string();
        proj.source_is_legacy = !has_protocol;
        proj.source_v_accurate = v_accurate;

        // ---- videos[]（协议字段落地；帧即图片，解码不作阻断）----
        const json_value& vids_v = root["videos"];
        if (vids_v.is_array()) {
            for (const auto& vv : vids_v.as_array()) {
                video_record vr;
                vr.id = vv["id"].is_number() ? vv["id"].as_int() : 0;
                vr.file = vv["file_name"].is_string() ? vv["file_name"].as_string() : "";
                vr.width = vv["width"].is_number() ? vv["width"].as_int() : 0;
                vr.height = vv["height"].is_number() ? vv["height"].as_int() : 0;
                vr.fps = vv["fps"].is_number() ? vv["fps"].as_number() : 0.0;
                vr.frame_count = vv["frame_count"].is_number() ? vv["frame_count"].as_int() : 0;
                vr.split = vv["split"].is_string() ? vv["split"].as_string() : "";
                proj.videos.push_back(vr);
            }
        }

        // ---- 槽位表：info.keypoint_slot_by_category（{"1":null,"2":0,...}）----
        bool have_slot_map = false;
        json_value::object_type slot_map;
        if (info.is_object() && info["keypoint_slot_by_category"].is_object()) {
            slot_map = info["keypoint_slot_by_category"].as_object();
            have_slot_map = true;
        }

        // ---- categories → 标签表（顺序 = 槽位序，id 按顺序重编 1..n）----
        struct cat_info {
            bool protected_box = false;
            int slot = -1;
        };
        const json_value& cats_v = root["categories"];
        if (!cats_v.is_array() || cats_v.as_array().empty()) {
            if (err) *err = "缺少 categories，无法生成标签表";
            return false;
        }
        std::vector<cat_info> cats;
        std::map<int, size_t> cat_id_to_idx;
        int weed_slot_auto = 0;
        for (size_t i = 0; i < cats_v.as_array().size(); ++i) {
            const auto& c = cats_v.as_array()[i];
            cat_info ci;
            std::string name = c["name"].is_string()
                                   ? c["name"].as_string()
                                   : ("class_" + std::to_string(i + 1));
            std::string super =
                c["supercategory"].is_string() ? lower_ascii(c["supercategory"].as_string()) : "";
            ci.protected_box = (super == "crop");
            int cid = c["id"].is_number() ? c["id"].as_int() : (int)i + 1;
            if (have_slot_map) {
                auto it = slot_map.find(std::to_string(cid));
                if (it != slot_map.end() && it->second.is_number()) ci.slot = it->second.as_int();
            } else if (!ci.protected_box && c["keypoints"].is_array() &&
                       !c["keypoints"].as_array().empty() && weed_slot_auto < 3) {
                // 兜底：无槽位表时，草类按顺序占槽 0-2
                ci.slot = weed_slot_auto++;
            }

            label_def l;
            l.id = (int)i + 1;
            l.name = name;
            l.color = palette_color((int)i);
            proj.labels.push_back(l);
            cat_id_to_idx[cid] = i;
            cats.push_back(ci);
        }

        // ---- images ----
        const json_value& imgs_v = root["images"];
        if (!imgs_v.is_array() || imgs_v.as_array().empty()) {
            if (err) *err = "缺少 images";
            return false;
        }
        std::map<int, size_t> img_id_to_idx;
        int missing_imgs = 0;
        for (size_t i = 0; i < imgs_v.as_array().size(); ++i) {
            const auto& iv = imgs_v.as_array()[i];
            image_record rec;
            std::string fname = iv["file_name"].is_string() ? iv["file_name"].as_string() : "";
            // "train/xxx.jpg" → 取 basename 在 images/ 下定位；找不到再保留子目录路径
            std::string base = fname;
            size_t slash = base.find_last_of("/\\");
            if (slash != std::string::npos) base = base.substr(slash + 1);
            std::error_code ec;
            if (!base.empty() && fsx::is_regular_file(img_dir / paths::to_fs(base), ec)) {
                rec.file = base;
            } else if (!fname.empty() &&
                       fsx::is_regular_file(img_dir / paths::to_fs(fname), ec)) {
                rec.file = fname;
            } else {
                rec.file = base.empty() ? fname : base;
                if (rec.file.empty() || !fsx::is_regular_file(img_dir / paths::to_fs(rec.file), ec))
                    ++missing_imgs;
            }
            rec.width = iv["width"].is_number() ? iv["width"].as_int() : 0;
            rec.height = iv["height"].is_number() ? iv["height"].as_int() : 0;
            // 源 images[].split 真实保留（保存/导出写回原值；缺失回退 image_record 缺省）
            if (iv["split"].is_string()) rec.split = iv["split"].as_string();
            if (iv["video_id"].is_number()) {
                rec.is_frame = true;
                rec.video_id = iv["video_id"].as_int();
                rec.frame_index = iv["frame_index"].is_number() ? iv["frame_index"].as_int() : 0;
            }
            int iid = iv["id"].is_number() ? iv["id"].as_int() : (int)i + 1;
            img_id_to_idx[iid] = proj.images.size();
            proj.images.push_back(std::move(rec));
        }

        // ---- annotations ----
        const json_value& anns_v = root["annotations"];
        int skipped_anns = 0;
        int next_pt_id = 0;   // 点 id 全局顺序重新编号（与 canvas_view::next_point_id 语义一致）
        if (anns_v.is_array()) {
            for (const auto& av : anns_v.as_array()) {
                int iid = av["image_id"].is_number() ? av["image_id"].as_int() : -1;
                auto iit = img_id_to_idx.find(iid);
                int cid = av["category_id"].is_number() ? av["category_id"].as_int() : -1;
                auto cit = cat_id_to_idx.find(cid);
                const json_value& bj = av["bbox"];
                if (iit == img_id_to_idx.end() || cit == cat_id_to_idx.end() ||
                    !bj.is_array() || bj.as_array().size() < 4) {
                    ++skipped_anns;
                    continue;
                }
                const auto& ba = bj.as_array();
                const cat_info& ci = cats[cit->second];

                bbox b;
                b.label_id = proj.labels[cit->second].id;
                b.x = ba[0].as_number();
                b.y = ba[1].as_number();
                b.w = ba[2].as_number();
                b.h = ba[3].as_number();
                b.kind = ci.protected_box ? box_kind::protected_box : box_kind::normal;

                // 关键点：仅普通框可携带（保护框恒无点，维持“禁止打点/9 零占位”不变量）；
                // 槽位 v 非 0 → 建点，v 映射回语义类型
                const json_value& kp_v = av["keypoints"];
                if (!ci.protected_box && kp_v.is_array()) {
                    const auto& ka = kp_v.as_array();
                    auto take_slot = [&](int slot) -> bool {
                        if (slot < 0 || slot * 3 + 2 >= (int)ka.size()) return false;
                        const json_value& vv = ka[slot * 3 + 2];
                        if (!vv.is_number() || vv.as_number() == 0.0) return false;
                        keypoint p;
                        p.id = ++next_pt_id;
                        const json_value& vx = ka[slot * 3];
                        const json_value& vy = ka[slot * 3 + 1];
                        p.x = vx.is_number() ? vx.as_number() : 0.0;
                        p.y = vy.is_number() ? vy.as_number() : 0.0;
                        p.kind = (vv.as_int() == v_occluded) ? point_kind::occluded
                                                            : point_kind::accurate;
                        // coco-pose 的跟随点即附属关键点（每框至多 1 个）
                        p.role = point_role::attached;
                        b.points.push_back(p);
                        return true;
                    };
                    bool got = take_slot(ci.slot);
                    // 兜底：槽位缺失/全零时扫描全部 3 槽取首个非零点
                    for (int s = 0; s < 3 && !got; ++s)
                        if (s != ci.slot) got = take_slot(s);
                }
                proj.images[iit->second].boxes.push_back(std::move(b));
            }
        }

        out = std::move(proj);
        if (err && (missing_imgs > 0 || skipped_anns > 0)) {
            std::string hint;
            if (missing_imgs > 0)
                hint += std::to_string(missing_imgs) + " 张图片文件未在 images/ 下找到；";
            if (skipped_anns > 0)
                hint += std::to_string(skipped_anns) + " 条标注因图片/类别/框缺失被跳过；";
            *err = "导入完成（" + hint + "其余数据完整）";
        }
        return true;
    }
};

} // namespace

void register_builtin_importers() {
    auto& reg = registry::get();
    // 【扩展口】自定义数据集导入器在此追加 reg.add(std::make_unique<my_importer>());
    reg.add(std::make_unique<coco_pose_importer>());
}

} // namespace imp
} // namespace anno
