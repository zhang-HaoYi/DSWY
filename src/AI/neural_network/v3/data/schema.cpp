// schema.cpp - V3 T8 数据层：声明式类别-槽位 schema / 错误码 / 类条件 mask（P1/P3）

#include "AI/neural_network/v3/data/schema.h"

#include <algorithm>
#include <cmath>

#include <nlohmann/json.hpp>

namespace AI::neural_network::v3::data {

namespace {

std::int64_t j_get_int(const nlohmann::json& j, const char* key, std::int64_t def,
                       bool& present) {
    auto it = j.find(key);
    present = it != j.end();
    if (!present) return def;
    if (it->is_number_integer()) return it->get<std::int64_t>();
    if (it->is_number_float()) return static_cast<std::int64_t>(it->get<double>());
    present = false;
    return def;
}

bool j_to_int_list(const nlohmann::json& j, const char* key, std::vector<std::int64_t>& out) {
    auto it = j.find(key);
    if (it == j.end()) return false;
    if (!it->is_array()) return false;
    out.clear();
    for (const auto& v : *it) {
        if (v.is_number_integer()) {
            out.push_back(v.get<std::int64_t>());
        } else if (v.is_number_float()) {
            out.push_back(static_cast<std::int64_t>(v.get<double>()));
        } else {
            return false;
        }
    }
    return true;
}

}  // namespace

std::string data_error_code(DataError e) {
    switch (e) {
        case DataError::success: return "V3D3000";
        case DataError::line_field_count: return "V3D3001";
        case DataError::class_id_out_of_range: return "V3D3002";
        case DataError::cross_species_channel: return "V3D3003";
        case DataError::vis_invalid: return "V3D3004";
        case DataError::crop_with_keypoints: return "V3D3005";
        case DataError::kpt_count_mismatch: return "V3D3006";
        case DataError::box_invalid: return "V3D3007";
        case DataError::coord_invalid: return "V3D3008";
        case DataError::config_invalid: return "V3D3009";
        case DataError::parse_error: return "V3D3010";
        case DataError::duplicate_slot: return "V3D3011";
        case DataError::geometry_invalid: return "V3D3012";
    }
    return "V3D3999";
}

std::string data_error_text(DataError e) {
    switch (e) {
        case DataError::success: return "成功";
        case DataError::line_field_count: return "行字段数不符（YOLO-Pose 需要 5 + num_keypoints*3 字段）";
        case DataError::class_id_out_of_range: return "class_id 越界";
        case DataError::cross_species_channel: return "跨种串通道（只能写本类 slot）";
        case DataError::vis_invalid: return "vis 非法（本项目只接受 0/1）";
        case DataError::crop_with_keypoints: return "作物类带关键点（结构性违规，芦笋出点即红线）";
        case DataError::kpt_count_mismatch: return "关键点数量 != KPT_SHAPE";
        case DataError::box_invalid: return "框非法（w/h 必须 > 0，框参数必须在 [0,1]）";
        case DataError::coord_invalid: return "坐标越界或 vis=0 但坐标未写 0";
        case DataError::config_invalid: return "声明式配置非法";
        case DataError::parse_error: return "JSON/IO 解析失败";
        case DataError::duplicate_slot: return "slot 被多个类别占用（配置级跨种串通道）";
        case DataError::geometry_invalid: return "几何参数非法（尺寸/缩放必须正且有限）";
    }
    return "未知错误";
}

std::string error_message(DataError e) {
    return data_error_code(e) + " " + data_error_text(e);
}

std::string DataDiagnostic::to_string() const {
    std::string s = data_error_code(code);
    if (line >= 0) s += " line=" + std::to_string(line);
    if (instance >= 0) s += " inst=" + std::to_string(instance);
    if (class_id >= 0) s += " class=" + std::to_string(class_id);
    if (!detail.empty()) s += ": " + detail;
    return s;
}

// ── KptSchemaConfig ────────────────────────────────────────────────────────

bool KptSchemaConfig::has_keypoints(std::int64_t cls) const {
    return slot_of(cls) >= 0;
}

std::int64_t KptSchemaConfig::slot_of(std::int64_t cls) const {
    if (cls < 0 || cls >= nc || static_cast<std::size_t>(cls) >= class_slot.size()) return -1;
    return class_slot[static_cast<std::size_t>(cls)];
}

std::int64_t KptSchemaConfig::class_for_slot(std::int64_t slot) const {
    if (slot < 0) return -1;
    for (std::int64_t c = 0; c < nc && static_cast<std::size_t>(c) < class_slot.size(); ++c) {
        if (class_slot[static_cast<std::size_t>(c)] == slot) return c;
    }
    return -1;
}

std::int64_t KptSchemaConfig::class_for_coco_category(std::int64_t category_id) const {
    if (coco_category_ids.empty()) {
        // 空 ⇒ COCO category_id 直接就是类别下标（映射表仍由配置决定，代码不猜草种表）
        return (category_id >= 0 && category_id < nc) ? category_id : -1;
    }
    for (std::int64_t c = 0;
         c < nc && static_cast<std::size_t>(c) < coco_category_ids.size(); ++c) {
        if (coco_category_ids[static_cast<std::size_t>(c)] == category_id) return c;
    }
    return -1;
}

std::vector<std::int64_t> KptSchemaConfig::class_kpt_channels() const {
    std::vector<std::int64_t> out(static_cast<std::size_t>(std::max<std::int64_t>(nc, 0)), 0);
    for (std::int64_t c = 0; c < nc; ++c) {
        if (has_keypoints(c)) out[static_cast<std::size_t>(c)] = keypoint_dim;
    }
    return out;
}

std::vector<std::int64_t> KptSchemaConfig::class_kpt_offset() const {
    std::vector<std::int64_t> out(static_cast<std::size_t>(std::max<std::int64_t>(nc, 0)), -1);
    for (std::int64_t c = 0; c < nc; ++c) {
        const std::int64_t slot = slot_of(c);
        if (slot < 0) continue;  // 作物/无槽位：结构上无通道
        out[static_cast<std::size_t>(c)] = slot * keypoint_dim;
    }
    return out;
}

std::int64_t KptSchemaConfig::kpt_channels() const {
    // 稀疏槽位口径：raw 关键点通道跨度覆盖全部槽位（含未被任何类别占用的 padding
    // slot）。不能对 class_kpt_channels 求和：那会把未占用 slot 挤掉、与图声明 3*K
    // 及 T5 HeadLayout::kpt_channels 不一致。
    if (num_keypoints <= 0) return 0;
    return keypoint_dim * num_keypoints;
}

std::vector<std::int64_t> KptSchemaConfig::loss_mask_shape() const {
    return {nc, keypoint_dim * num_keypoints};
}

mylib::result<void> KptSchemaConfig::validate() const {
    if (nc <= 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            data_error_code(DataError::config_invalid) + " nc 必须 >= 1，收到 " + std::to_string(nc));
    }
    if (keypoint_dim != 3) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            data_error_code(DataError::config_invalid) +
                " keypoint_dim 必须 == 3（(x,y,vis) 口径），收到 " +
                std::to_string(keypoint_dim));
    }
    if (num_keypoints < 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            data_error_code(DataError::config_invalid) + " num_keypoints 必须 >= 0");
    }
    if (static_cast<std::int64_t>(class_names.size()) != nc) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            data_error_code(DataError::config_invalid) + " class_names 长度 " +
                std::to_string(class_names.size()) + " != nc " + std::to_string(nc));
    }
    for (std::size_t i = 0; i < class_names.size(); ++i) {
        if (class_names[i].empty()) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                data_error_code(DataError::config_invalid) + " class_names[" +
                    std::to_string(i) + "] 为空");
        }
    }
    if (static_cast<std::int64_t>(class_slot.size()) != nc) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            data_error_code(DataError::config_invalid) + " class_kpt_slot 长度 " +
                std::to_string(class_slot.size()) + " != nc " + std::to_string(nc));
    }
    for (std::int64_t c = 0; c < nc; ++c) {
        const std::int64_t s = class_slot[static_cast<std::size_t>(c)];
        if (s < -1 || s >= num_keypoints) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                data_error_code(DataError::config_invalid) + " class_kpt_slot[" +
                    std::to_string(c) + "]=" + std::to_string(s) + " 越界：必须在 [-1, " +
                    std::to_string(num_keypoints) + ") 内");
        }
    }
    // slot 唯一性（配置级跨种串通道）
    for (std::int64_t c = 0; c < nc; ++c) {
        const std::int64_t s = class_slot[static_cast<std::size_t>(c)];
        if (s < 0) continue;
        for (std::int64_t d = c + 1; d < nc; ++d) {
            if (class_slot[static_cast<std::size_t>(d)] == s) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    data_error_code(DataError::duplicate_slot) + " slot " + std::to_string(s) +
                        " 同时被 class " + std::to_string(c) + "（" +
                        class_names[static_cast<std::size_t>(c)] + "）与 class " +
                        std::to_string(d) + "（" +
                        class_names[static_cast<std::size_t>(d)] +
                        "）占用：一个 slot 只能属一个类别，否则跨种串通道");
            }
        }
    }
    if (!coco_category_ids.empty()) {
        if (static_cast<std::int64_t>(coco_category_ids.size()) != nc) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                data_error_code(DataError::config_invalid) + " coco_category_ids 长度 " +
                    std::to_string(coco_category_ids.size()) + " != nc " + std::to_string(nc));
        }
        for (std::size_t i = 0; i < coco_category_ids.size(); ++i) {
            for (std::size_t k = i + 1; k < coco_category_ids.size(); ++k) {
                if (coco_category_ids[i] == coco_category_ids[k]) {
                    return mylib::result<void>::failure(
                        mylib::error_code::invalid_argument,
                        data_error_code(DataError::config_invalid) + " coco_category_ids 重复: " +
                            std::to_string(coco_category_ids[i]));
                }
            }
        }
    }
    if (vis_present == vis_absent) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            data_error_code(DataError::config_invalid) + " vis_present 必须 != vis_absent");
    }
    if (vis_absent != 0 || vis_present != 1) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            data_error_code(DataError::config_invalid) +
                " 本项目 vis 只接受 0/1（真源 §4.1），配置写成 absent=" +
                std::to_string(vis_absent) + " present=" + std::to_string(vis_present));
    }
    return mylib::result<void>::success();
}

mylib::result<KptSchemaConfig> kpt_schema_from_json(const std::string& json_text) {
    nlohmann::json j;
    try {
        j = nlohmann::json::parse(json_text);
    } catch (const std::exception& e) {
        return mylib::result<KptSchemaConfig>::failure(
            mylib::error_code::parse_error,
            data_error_code(DataError::parse_error) + " JSON 解析失败: " + e.what());
    }
    if (!j.is_object()) {
        return mylib::result<KptSchemaConfig>::failure(
            mylib::error_code::invalid_argument,
            data_error_code(DataError::config_invalid) + " 配置必须是 JSON 对象");
    }
    KptSchemaConfig cfg;
    bool present = false;
    cfg.nc = j_get_int(j, "nc", 0, present);
    if (!present) {
        return mylib::result<KptSchemaConfig>::failure(
            mylib::error_code::invalid_argument,
            data_error_code(DataError::config_invalid) + " 缺少 nc");
    }
    std::vector<std::int64_t> kpt_shape;
    if (!j_to_int_list(j, "kpt_shape", kpt_shape) || kpt_shape.size() != 2) {
        return mylib::result<KptSchemaConfig>::failure(
            mylib::error_code::invalid_argument,
            data_error_code(DataError::config_invalid) + " kpt_shape 必须是 [num_keypoints, 3]");
    }
    cfg.num_keypoints = kpt_shape[0];
    cfg.keypoint_dim = kpt_shape[1];

    // 类别名：class_names 数组或 names 对象（COCO/dataset.yaml 口径）
    auto names_it = j.find("class_names");
    if (names_it == j.end()) names_it = j.find("names");
    if (names_it != j.end()) {
        if (names_it->is_array()) {
            for (const auto& v : *names_it) {
                if (!v.is_string()) {
                    return mylib::result<KptSchemaConfig>::failure(
                        mylib::error_code::invalid_argument,
                        data_error_code(DataError::config_invalid) + " class_names 元素必须是字符串");
                }
                cfg.class_names.push_back(v.get<std::string>());
            }
        } else if (names_it->is_object()) {
            cfg.class_names.resize(static_cast<std::size_t>(std::max<std::int64_t>(cfg.nc, 0)));
            for (auto it = names_it->begin(); it != names_it->end(); ++it) {
                const int idx = std::stoi(it.key());
                if (idx < 0 || idx >= static_cast<int>(cfg.class_names.size())) {
                    return mylib::result<KptSchemaConfig>::failure(
                        mylib::error_code::invalid_argument,
                        data_error_code(DataError::config_invalid) + " names 下标 " +
                            it.key() + " 越界");
                }
                cfg.class_names[static_cast<std::size_t>(idx)] = it.value().get<std::string>();
            }
        } else {
            return mylib::result<KptSchemaConfig>::failure(
                mylib::error_code::invalid_argument,
                data_error_code(DataError::config_invalid) + " class_names 必须是数组或对象");
        }
    }
    if (cfg.class_names.empty()) {
        cfg.class_names.resize(static_cast<std::size_t>(std::max<std::int64_t>(cfg.nc, 0)));
        for (std::int64_t c = 0; c < cfg.nc; ++c) {
            cfg.class_names[static_cast<std::size_t>(c)] = "class_" + std::to_string(c);
        }
    }
    auto slot_it = j.find("class_kpt_slot");
    if (slot_it == j.end()) {
        return mylib::result<KptSchemaConfig>::failure(
            mylib::error_code::invalid_argument,
            data_error_code(DataError::config_invalid) +
                " 缺少 class_kpt_slot（-1 = 无关键点，其余 = 独占 slot）");
    }
    if (!j_to_int_list(j, "class_kpt_slot", cfg.class_slot)) {
        return mylib::result<KptSchemaConfig>::failure(
            mylib::error_code::invalid_argument,
            data_error_code(DataError::config_invalid) + " class_kpt_slot 必须是整数数组");
    }
    j_to_int_list(j, "coco_category_ids", cfg.coco_category_ids);
    cfg.vis_absent = j_get_int(j, "vis_absent", 0, present);
    cfg.vis_present = j_get_int(j, "vis_present", 1, present);

    auto v = cfg.validate();
    if (!v.ok()) return mylib::result<KptSchemaConfig>::failure(v.error(), v.message());
    return mylib::result<KptSchemaConfig>::success(std::move(cfg));
}

mylib::result<KptSchemaConfig> kpt_schema_from_head_spec(const HeadSpec& spec) {
    KptSchemaConfig cfg;
    cfg.nc = spec.num_classes;
    cfg.keypoint_dim = 3;
    if (spec.class_species.size() != static_cast<std::size_t>(spec.num_classes)) {
        return mylib::result<KptSchemaConfig>::failure(
            mylib::error_code::invalid_argument,
            data_error_code(DataError::config_invalid) + " class_species 长度 " +
                std::to_string(spec.class_species.size()) + " != num_classes " +
                std::to_string(spec.num_classes));
    }
    // 保留多关键点物种拒绝（硬约束：每个实例每类恰好 1 个 slot）。稀疏槽位由
    // SpeciesKpt::slot 表达（显式 slot 物种 keypoints 必须为 1，由 derive_head_layout
    // 把关），未占用 slot 保留为 padding，不压缩到前部。
    for (const auto& s : spec.species) {
        if (s.crop && s.keypoints != 0) {
            return mylib::result<KptSchemaConfig>::failure(
                mylib::error_code::invalid_argument,
                data_error_code(DataError::config_invalid) + " 作物物种 " + s.name +
                    " 声明了 " + std::to_string(s.keypoints) + " 个关键点（结构冲突）");
        }
        if (!s.crop && s.keypoints != 0 && s.keypoints != 1) {
            return mylib::result<KptSchemaConfig>::failure(
                mylib::error_code::invalid_argument,
                data_error_code(DataError::config_invalid) + " 物种 " + s.name + " 有 " +
                    std::to_string(s.keypoints) +
                    " 个关键点：数据层每个实例每类恰好 1 个 slot（新口径：保护作物"
                    "（无关键点）>=1、打击作物（有且只有一个关键点）每类恰好 1 点）；"
                    "多关键点物种属 T11 复核项");
        }
    }
    auto lay_r = derive_head_layout(spec);
    if (!lay_r.ok()) {
        return mylib::result<KptSchemaConfig>::failure(
            lay_r.error(), data_error_code(DataError::config_invalid) + " " + lay_r.message());
    }
    const HeadLayout& lay = lay_r.value();
    if (lay.kpt_channels % 3 != 0) {
        return mylib::result<KptSchemaConfig>::failure(
            mylib::error_code::invalid_argument,
            data_error_code(DataError::config_invalid) + " HeadLayout.kpt_channels " +
                std::to_string(lay.kpt_channels) + " 不是 keypoint_dim 的整数倍");
    }
    cfg.num_keypoints = lay.kpt_channels / 3;  // 全局槽位数（含 padding slot）
    cfg.class_slot.assign(static_cast<std::size_t>(std::max<std::int64_t>(spec.num_classes, 0)), -1);
    cfg.class_names.assign(static_cast<std::size_t>(std::max<std::int64_t>(spec.num_classes, 0)), "");
    for (std::size_t c = 0; c < spec.class_species.size(); ++c) {
        const std::int64_t sp = spec.class_species[c];
        // 无物种映射（-1，作物/无槽位）用占位类名，保证 validate 的类名非空约束；
        // 有映射取物种名。
        cfg.class_names[c] = "class_" + std::to_string(c);
        if (sp >= 0) {
            if (static_cast<std::size_t>(sp) >= spec.species.size()) {
                return mylib::result<KptSchemaConfig>::failure(
                    mylib::error_code::invalid_argument,
                    data_error_code(DataError::config_invalid) + " class_species[" +
                        std::to_string(c) + "]=" + std::to_string(sp) + " 越界");
            }
            cfg.class_names[c] = spec.species[static_cast<std::size_t>(sp)].name;
        }
        if (lay.class_kpt_channels[c] <= 0) {
            cfg.class_slot[c] = -1;  // 作物/无关键点：结构上无 slot
            continue;
        }
        const std::int64_t off = lay.class_kpt_offset[c];
        if (off < 0 || off % 3 != 0) {
            return mylib::result<KptSchemaConfig>::failure(
                mylib::error_code::invalid_argument,
                data_error_code(DataError::config_invalid) + " 类别 " + std::to_string(c) +
                    " 的 kpt 通道起点 " + std::to_string(off) + " 不是槽位边界");
        }
        const std::int64_t slot = off / 3;
        if (slot >= cfg.num_keypoints) {
            return mylib::result<KptSchemaConfig>::failure(
                mylib::error_code::invalid_argument,
                data_error_code(DataError::config_invalid) + " 类别 " + std::to_string(c) +
                    " 的槽位 " + std::to_string(slot) + " 超出槽位数 " +
                    std::to_string(cfg.num_keypoints));
        }
        cfg.class_slot[c] = slot;
    }
    auto v = cfg.validate();
    if (!v.ok()) return mylib::result<KptSchemaConfig>::failure(v.error(), v.message());
    return mylib::result<KptSchemaConfig>::success(std::move(cfg));
}

mylib::result<void> assert_layout_consistent(const KptSchemaConfig& cfg, const HeadLayout& lay) {
    const auto ch = cfg.class_kpt_channels();
    const auto off = cfg.class_kpt_offset();
    const auto shape = cfg.loss_mask_shape();
    if (lay.num_classes != cfg.nc) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            data_error_code(DataError::config_invalid) + " HeadLayout.num_classes " +
                std::to_string(lay.num_classes) + " != schema.nc " + std::to_string(cfg.nc));
    }
    if (lay.kpt_channels != cfg.kpt_channels()) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            data_error_code(DataError::config_invalid) + " HeadLayout.kpt_channels " +
                std::to_string(lay.kpt_channels) + " != schema.kpt_channels " +
                std::to_string(cfg.kpt_channels()));
    }
    if (lay.class_kpt_channels != ch) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            data_error_code(DataError::config_invalid) +
                " HeadLayout.class_kpt_channels 与 schema 派生不一致（跨种串通道风险）");
    }
    if (lay.class_kpt_offset != off) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            data_error_code(DataError::config_invalid) +
                " HeadLayout.class_kpt_offset 与 schema 派生不一致");
    }
    if (lay.loss_mask_shape[0] != cfg.nc) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            data_error_code(DataError::config_invalid) + " HeadLayout.loss_mask_shape[0] " +
                std::to_string(lay.loss_mask_shape.empty() ? -1 : lay.loss_mask_shape[0]) +
                " != schema.nc " + std::to_string(cfg.nc));
    }
    return mylib::result<void>::success();
}

// ── 类条件 mask ────────────────────────────────────────────────────────────

std::int64_t class_relative_index(const KptSchemaConfig& cfg, std::int64_t cls,
                                  std::int64_t slot) {
    if (slot < 0 || cfg.slot_of(cls) != slot) return -1;
    // 本模型每类恰好 1 个 slot ⇒ 类内点序号恒 0；T7 loss 按 j 索引目标（j = 0..ch/3-1）
    return 0;
}

std::vector<float> class_kpt_mask(const KptSchemaConfig& cfg, MaskIndex index) {
    const std::size_t width = static_cast<std::size_t>(
        std::max<std::int64_t>(cfg.keypoint_dim * cfg.num_keypoints, 0));
    std::vector<float> mask(static_cast<std::size_t>(std::max<std::int64_t>(cfg.nc, 0)) * width,
                            0.0f);
    for (std::int64_t c = 0; c < cfg.nc; ++c) {
        const std::int64_t slot = cfg.slot_of(c);
        if (slot < 0) continue;  // 作物类：结构上无关键点 ⇒ 整行 0
        std::int64_t j = 0;
        if (index == MaskIndex::class_relative) {
            j = class_relative_index(cfg, c, slot);
            if (j < 0) continue;
        } else {
            j = slot;
        }
        const std::size_t base = static_cast<std::size_t>(c) * width +
                                 static_cast<std::size_t>(j * cfg.keypoint_dim);
        for (std::int64_t k = 0; k < cfg.keypoint_dim && base + static_cast<std::size_t>(k) <
                                                          static_cast<std::size_t>(c) * width + width;
             ++k) {
            mask[base + static_cast<std::size_t>(k)] = 1.0f;
        }
    }
    return mask;
}

}  // namespace AI::neural_network::v3::data
