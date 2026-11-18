// postprocess_config.cpp - V3 T6 配置：缺省值（== 阈值表 §1）/ 自检 / JSON 载入
//
// C5 阈值零硬编码：缺键 ⇒ 确定性失败（V3P1007），绝不用「差不多」的数字兜底。
// 唯一允许的缺省是 default_postprocess_config()，它逐项等于阈值表当前值，
// 并由 test_postprocess_safety.cpp 硬编码期望看守（防漂移）。

#include "AI/neural_network/v3/run/processors/postprocess_config.h"

#include <cmath>
#include <map>
#include <string>

#include <nlohmann/json.hpp>

namespace AI::neural_network::v3::run::processors {

namespace {

using json = nlohmann::json;

constexpr double kEps = 1e-9;

mylib::result<void> fail_code(const char* code, const std::string& msg) {
    return mylib::result<void>::failure(mylib::error_code::invalid_argument,
                                        std::string(code) + " " + msg);
}

}  // namespace

// ── 枚举 ⇄ 名字 ────────────────────────────────────────────────────────────
const char* zone_geometry_name(ZoneGeometry g) noexcept {
    return g == ZoneGeometry::ellipse ? "ellipse" : "rect";
}
bool zone_geometry_from_name(const std::string& s, ZoneGeometry& out) noexcept {
    if (s == "rect") { out = ZoneGeometry::rect; return true; }
    if (s == "ellipse") { out = ZoneGeometry::ellipse; return true; }
    return false;
}

const char* below_min_tol_action_name(BelowMinTolAction a) noexcept {
    return a == BelowMinTolAction::high_risk ? "high_risk" : "veto";
}
bool below_min_tol_action_from_name(const std::string& s, BelowMinTolAction& out) noexcept {
    if (s == "veto") { out = BelowMinTolAction::veto; return true; }
    if (s == "high_risk") { out = BelowMinTolAction::high_risk; return true; }
    return false;
}

const char* single_frame_policy_name(SingleFramePolicy p) noexcept {
    switch (p) {
        case SingleFramePolicy::exempt: return "exempt";
        case SingleFramePolicy::veto: return "veto";
        case SingleFramePolicy::error: return "error";
    }
    return "unknown";
}
bool single_frame_policy_from_name(const std::string& s, SingleFramePolicy& out) noexcept {
    if (s == "exempt") { out = SingleFramePolicy::exempt; return true; }
    if (s == "veto") { out = SingleFramePolicy::veto; return true; }
    if (s == "error") { out = SingleFramePolicy::error; return true; }
    return false;
}

// ── 缺省配置（逐项 == 阈值表.md §1 当前值） ────────────────────────────────
PostprocessConfig default_postprocess_config() { return PostprocessConfig{}; }

// ── 配置自检 ───────────────────────────────────────────────────────────────
mylib::result<void> validate_postprocess_config(const PostprocessConfig& cfg) {
    const auto& nms = cfg.nms;
    if (!(nms.conf_threshold >= 0.0 && nms.conf_threshold <= 1.0)) {
        return fail_code("V3P1004", "nms.conf_threshold 必须在 [0,1]");
    }
    if (!(nms.iou_threshold >= 0.0 && nms.iou_threshold <= 1.0)) {
        return fail_code("V3P1004", "nms.iou_threshold 必须在 [0,1]");
    }
    if (nms.max_det < 0) return fail_code("V3P1004", "nms.max_det 不得为负");
    const auto& gate = cfg.class_gate;
    if (!(gate.min_class_conf >= 0.0 && gate.min_class_conf <= 1.0)) {
        return fail_code("V3P1004", "class_gate.min_class_conf 必须在 [0,1]");
    }
    if (!(gate.min_margin >= 0.0 && gate.min_margin <= 1.0)) {
        return fail_code("V3P1004", "class_gate.min_margin 必须在 [0,1]");
    }
    const auto& kpg = cfg.keypoint_gate;
    if (kpg.box_tolerance_px < 0.0) {
        return fail_code("V3P1004", "keypoint_gate.box_tolerance_px 不得为负");
    }
    if (!(kpg.min_kp_conf >= 0.0 && kpg.min_kp_conf <= 1.0)) {
        return fail_code("V3P1004", "keypoint_gate.min_kp_conf 必须在 [0,1]");
    }
    const auto& zone = cfg.safety_zone;
    if (!(zone.ellipse_axis_ratio > 0.0 && zone.ellipse_axis_ratio <= 1.0)) {
        // >1 会把椭圆横向撑到比框还宽（在框+margin 之外凭空造出安全区）；
        // <=0 会让椭圆退化成一条线。
        return fail_code("V3P1004",
                         "safety_zone.ellipse_axis_ratio 必须在 (0,1]");
    }
    const auto& off = cfg.offset;
    if (!(off.mm_per_px > 0.0)) return fail_code("V3P1004", "offset.mm_per_px 必须 > 0");
    if (zone.margin_mm < 0.0 || off.r_spot_mm < 0.0 || off.min_tol_mm < 0.0 ||
        off.max_offset_mm < 0.0) {
        return fail_code("V3P1004", "margin_mm/r_spot_mm/min_tol_mm/max_offset_mm 不得为负");
    }
    if (!(off.min_tol_mm <= off.max_offset_mm)) {
        return fail_code("V3P1004",
                         "offset.min_tol_mm > offset.max_offset_mm（两个门槛互相矛盾）");
    }
    const auto& anchors = off.u_conf_anchors;
    const auto& us = off.u_mm_at_anchors;
    if (anchors.size() != us.size()) {
        return fail_code("V3P1004", "u_conf_anchors 与 u_mm_at_anchors 长度不等");
    }
    if (anchors.size() < 2) {
        return fail_code("V3P1004", "u 的映射至少需要 2 个锚点");
    }
    for (std::size_t i = 1; i < anchors.size(); ++i) {
        if (!(anchors[i] > anchors[i - 1])) {
            return fail_code("V3P1004", "u_conf_anchors 必须严格升序");
        }
        if (us[i] > us[i - 1] + kEps) {
            return fail_code("V3P1004", "u_mm_at_anchors 必须非递增");
        }
    }
    for (double u : us) {
        if (!(u > 0.0)) {
            return fail_code("V3P1004",
                             "u_mm_at_anchors 每项必须 > 0（u=0 等于宣称关键点无误差）");
        }
    }
    const auto& pri = cfg.priority;
    if (pri.offset_tiers_mm.empty()) {
        return fail_code("V3P1004", "priority.offset_tiers_mm 不得为空");
    }
    for (std::size_t i = 1; i < pri.offset_tiers_mm.size(); ++i) {
        if (!(pri.offset_tiers_mm[i] > pri.offset_tiers_mm[i - 1])) {
            return fail_code("V3P1004", "priority.offset_tiers_mm 必须严格升序");
        }
    }
    if (pri.min_priority > pri.max_priority) {
        return fail_code("V3P1004", "priority.min_priority > max_priority");
    }
    const auto& tmp = cfg.temporal;
    if (tmp.window_frames < 1) {
        return fail_code("V3P1004", "temporal.window_frames 必须 >= 1");
    }
    if (tmp.assoc_tol_px_min < 0.0 || tmp.assoc_tol_ratio < 0.0 ||
        !(tmp.assoc_iou_min >= 0.0 && tmp.assoc_iou_min <= 1.0)) {
        return fail_code("V3P1004", "temporal 关联阈值越界");
    }
    return mylib::result<void>::success();
}

// ── JSON 载入（键路径与 safety.yaml 同构） ─────────────────────────────────
namespace {

bool require_object(const json& parent, const char* key, json& out,
                    const std::string& where) {
    auto it = parent.find(key);
    if (it == parent.end() || !it->is_object()) {
        (void)where;
        return false;
    }
    out = *it;
    return true;
}

bool get_double(const json& sec, const char* key, double& out) {
    auto it = sec.find(key);
    if (it == sec.end() || !it->is_number()) return false;
    out = it->get<double>();
    return true;
}

bool get_int(const json& sec, const char* key, std::int64_t& out) {
    auto it = sec.find(key);
    if (it == sec.end() || !it->is_number()) return false;
    if (it->is_number_integer()) {
        out = it->get<std::int64_t>();
        return true;
    }
    const double d = it->get<double>();
    if (std::floor(d) != d) return false;  // 非整数 ⇒ 类型不符
    out = static_cast<std::int64_t>(d);
    return true;
}

bool get_bool(const json& sec, const char* key, bool& out) {
    auto it = sec.find(key);
    if (it == sec.end() || !it->is_boolean()) return false;
    out = it->get<bool>();
    return true;
}

bool get_string(const json& sec, const char* key, std::string& out) {
    auto it = sec.find(key);
    if (it == sec.end() || !it->is_string()) return false;
    out = it->get<std::string>();
    return true;
}

bool get_double_list(const json& sec, const char* key, std::vector<double>& out) {
    auto it = sec.find(key);
    if (it == sec.end() || !it->is_array()) return false;
    std::vector<double> vals;
    for (const auto& v : *it) {
        if (!v.is_number()) return false;
        vals.push_back(v.get<double>());
    }
    out = std::move(vals);
    return true;
}

}  // namespace

mylib::result<PostprocessConfig> postprocess_config_from_json(const std::string& text) {
    auto bad = [](const std::string& msg) {
        return mylib::result<PostprocessConfig>::failure(
            mylib::error_code::invalid_argument, "V3P1007 " + msg);
    };
    json root;
    try {
        root = json::parse(text);
    } catch (const std::exception& e) {
        return bad(std::string("JSON 解析失败: ") + e.what());
    }
    if (!root.is_object()) return bad("顶层必须是对象");
    // 允许 {"safety": {...}} 包裹（与 yaml 文件名前缀口径一致）或直接给 safety 段
    json body = root;
    if (root.contains("safety") && root["safety"].is_object()) body = root["safety"];

    PostprocessConfig cfg;

    json nms;
    if (!require_object(body, "nms", nms, "nms")) return bad("缺少配置段 nms");
    if (!get_double(nms, "conf_threshold", cfg.nms.conf_threshold) ||
        !get_double(nms, "iou_threshold", cfg.nms.iou_threshold) ||
        !get_int(nms, "max_det", cfg.nms.max_det) ||
        !get_bool(nms, "class_agnostic", cfg.nms.class_agnostic)) {
        return bad("nms 段缺键或类型不符");
    }

    json gate;
    if (!require_object(body, "class_gate", gate, "class_gate")) {
        return bad("缺少配置段 class_gate");
    }
    if (!get_double(gate, "min_class_conf", cfg.class_gate.min_class_conf) ||
        !get_double(gate, "min_margin", cfg.class_gate.min_margin) ||
        !get_bool(gate, "keep_as_evidence", cfg.class_gate.keep_as_evidence)) {
        return bad("class_gate 段缺键或类型不符");
    }

    json kpg;
    if (!require_object(body, "keypoint_gate", kpg, "keypoint_gate")) {
        return bad("缺少配置段 keypoint_gate");
    }
    if (!get_double(kpg, "box_tolerance_px", cfg.keypoint_gate.box_tolerance_px) ||
        !get_double(kpg, "min_kp_conf", cfg.keypoint_gate.min_kp_conf) ||
        !get_bool(kpg, "penalize_in_other_box",
                  cfg.keypoint_gate.penalize_in_other_box)) {
        return bad("keypoint_gate 段缺键或类型不符");
    }

    json zone;
    if (!require_object(body, "safety_zone", zone, "safety_zone")) {
        return bad("缺少配置段 safety_zone");
    }
    std::string geom;
    if (!get_string(zone, "geometry", geom)) return bad("safety_zone.geometry 缺失");
    if (!zone_geometry_from_name(geom, cfg.safety_zone.geometry)) {
        return bad("safety_zone.geometry 只允许 rect / ellipse");
    }
    if (!get_double(zone, "ellipse_axis_ratio", cfg.safety_zone.ellipse_axis_ratio) ||
        !get_double(zone, "margin_mm", cfg.safety_zone.margin_mm)) {
        return bad("safety_zone 段缺键或类型不符");
    }

    json off;
    if (!require_object(body, "offset", off, "offset")) {
        return bad("缺少配置段 offset");
    }
    std::string action;
    if (!get_double(off, "r_spot_mm", cfg.offset.r_spot_mm) ||
        !get_double(off, "min_tol_mm", cfg.offset.min_tol_mm) ||
        !get_double(off, "max_offset_mm", cfg.offset.max_offset_mm) ||
        !get_double_list(off, "u_conf_anchors", cfg.offset.u_conf_anchors) ||
        !get_double_list(off, "u_mm_at_anchors", cfg.offset.u_mm_at_anchors) ||
        !get_double(off, "mm_per_px", cfg.offset.mm_per_px) ||
        !get_string(off, "below_min_tol_action", action)) {
        return bad("offset 段缺键或类型不符");
    }
    if (!below_min_tol_action_from_name(action, cfg.offset.below_min_tol_action)) {
        return bad("offset.below_min_tol_action 只允许 veto / high_risk");
    }

    json tmp;
    if (!require_object(body, "temporal", tmp, "temporal")) {
        return bad("缺少配置段 temporal");
    }
    std::string policy;
    if (!get_int(tmp, "window_frames", cfg.temporal.window_frames) ||
        !get_double(tmp, "assoc_tol_px_min", cfg.temporal.assoc_tol_px_min) ||
        !get_double(tmp, "assoc_tol_ratio", cfg.temporal.assoc_tol_ratio) ||
        !get_double(tmp, "assoc_iou_min", cfg.temporal.assoc_iou_min) ||
        !get_string(tmp, "single_frame_policy", policy) ||
        !get_int(tmp, "single_frame_priority_floor",
                 cfg.temporal.single_frame_priority_floor)) {
        return bad("temporal 段缺键或类型不符");
    }
    if (!single_frame_policy_from_name(policy, cfg.temporal.single_frame_policy)) {
        return bad("temporal.single_frame_policy 只允许 exempt / veto / error");
    }

    json pri;
    if (!require_object(body, "priority", pri, "priority")) {
        return bad("缺少配置段 priority");
    }
    if (!get_double_list(pri, "offset_tiers_mm", cfg.priority.offset_tiers_mm) ||
        !get_int(pri, "in_other_box_penalty", cfg.priority.in_other_box_penalty) ||
        !get_int(pri, "min_priority", cfg.priority.min_priority) ||
        !get_int(pri, "max_priority", cfg.priority.max_priority)) {
        return bad("priority 段缺键或类型不符");
    }

    json out;
    if (!require_object(body, "output", out, "output")) {
        return bad("缺少配置段 output");
    }
    if (!get_bool(out, "write_summary", cfg.output.write_summary) ||
        !get_bool(out, "include_asparagus_records",
                  cfg.output.include_asparagus_records)) {
        return bad("output 段缺键或类型不符");
    }

    auto ok = validate_postprocess_config(cfg);
    if (!ok.ok()) {
        return mylib::result<PostprocessConfig>::failure(ok.error(), ok.message());
    }
    return mylib::result<PostprocessConfig>::success(std::move(cfg));
}

// ── 确定性 JSON 输出（取证/对账） ──────────────────────────────────────────
mylib::result<std::string> postprocess_config_to_json(const PostprocessConfig& cfg) {
    json body;
    body["nms"] = {
        {"class_agnostic", cfg.nms.class_agnostic},
        {"conf_threshold", cfg.nms.conf_threshold},
        {"iou_threshold", cfg.nms.iou_threshold},
        {"max_det", cfg.nms.max_det},
    };
    body["class_gate"] = {
        {"keep_as_evidence", cfg.class_gate.keep_as_evidence},
        {"min_class_conf", cfg.class_gate.min_class_conf},
        {"min_margin", cfg.class_gate.min_margin},
    };
    body["keypoint_gate"] = {
        {"box_tolerance_px", cfg.keypoint_gate.box_tolerance_px},
        {"min_kp_conf", cfg.keypoint_gate.min_kp_conf},
        {"penalize_in_other_box", cfg.keypoint_gate.penalize_in_other_box},
    };
    body["safety_zone"] = {
        {"ellipse_axis_ratio", cfg.safety_zone.ellipse_axis_ratio},
        {"geometry", zone_geometry_name(cfg.safety_zone.geometry)},
        {"margin_mm", cfg.safety_zone.margin_mm},
    };
    body["offset"] = {
        {"below_min_tol_action", below_min_tol_action_name(cfg.offset.below_min_tol_action)},
        {"max_offset_mm", cfg.offset.max_offset_mm},
        {"min_tol_mm", cfg.offset.min_tol_mm},
        {"mm_per_px", cfg.offset.mm_per_px},
        {"r_spot_mm", cfg.offset.r_spot_mm},
        {"u_conf_anchors", cfg.offset.u_conf_anchors},
        {"u_mm_at_anchors", cfg.offset.u_mm_at_anchors},
    };
    body["temporal"] = {
        {"assoc_iou_min", cfg.temporal.assoc_iou_min},
        {"assoc_tol_px_min", cfg.temporal.assoc_tol_px_min},
        {"assoc_tol_ratio", cfg.temporal.assoc_tol_ratio},
        {"single_frame_policy", single_frame_policy_name(cfg.temporal.single_frame_policy)},
        {"single_frame_priority_floor", cfg.temporal.single_frame_priority_floor},
        {"window_frames", cfg.temporal.window_frames},
    };
    body["priority"] = {
        {"in_other_box_penalty", cfg.priority.in_other_box_penalty},
        {"max_priority", cfg.priority.max_priority},
        {"min_priority", cfg.priority.min_priority},
        {"offset_tiers_mm", cfg.priority.offset_tiers_mm},
    };
    body["output"] = {
        {"include_asparagus_records", cfg.output.include_asparagus_records},
        {"write_summary", cfg.output.write_summary},
    };
    json root;
    root["safety"] = body;  // 与阈值表的 `safety.` 前缀口径一致
    return mylib::result<std::string>::success(root.dump());
}

}  // namespace AI::neural_network::v3::run::processors
