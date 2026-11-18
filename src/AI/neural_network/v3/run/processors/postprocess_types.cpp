// postprocess_types.cpp - V3 T6 结构化候选输出实现（枚举 / 不变量 / 确定性 JSON）

#include "AI/neural_network/v3/run/processors/postprocess_types.h"

#include <cmath>
#include <utility>

#include <nlohmann/json.hpp>

namespace AI::neural_network::v3::run::processors {

namespace {

using json = nlohmann::json;

// 有限性检查：非有限浮点不可序列化成合法 JSON（与 Python _f() 同口径）
bool finite_or_none(const std::optional<double>& v) {
    return !v.has_value() || std::isfinite(*v);
}
bool finite(double v) { return std::isfinite(v); }

std::optional<double> as_double(const std::optional<double>& v) { return v; }

json json_null_opt(const std::optional<double>& v) {
    return v.has_value() ? json(*v) : json(nullptr);
}

}  // namespace

// ── 管线步名 ───────────────────────────────────────────────────────────────
const char* pipeline_stage_name(PipelineStage s) noexcept {
    switch (s) {
        case PipelineStage::nms: return "nms";
        case PipelineStage::class_conditioned_gather: return "class_conditioned_gather";
        case PipelineStage::keypoint_box_filter: return "keypoint_in_box_filter";
        case PipelineStage::safety_zone: return "asparagus_safety_zone";
        case PipelineStage::allowed_offset: return "allowed_offset";
        case PipelineStage::temporal_consistency: return "temporal_consistency";
        case PipelineStage::risk_grading: return "risk_grading";
    }
    return "unknown";
}

// ── 六类 veto ──────────────────────────────────────────────────────────────
const char* veto_reason_category_name(VetoReason r) noexcept {
    switch (r) {
        case VetoReason::class_ambiguous: return "class_ambiguous";
        case VetoReason::kp_out_of_box: return "kp_out_of_box";
        case VetoReason::low_kp_conf: return "low_kp_conf";
        case VetoReason::overlap_crop: return "overlap_crop";
        case VetoReason::too_close: return "too_close";
        case VetoReason::temporal_unstable: return "temporal_unstable";
    }
    return "unknown";
}

const char* veto_reason_wire_name(VetoReason r) noexcept {
    switch (r) {
        case VetoReason::class_ambiguous: return "class_ambiguous";
        case VetoReason::kp_out_of_box: return "kp_out_of_box";
        case VetoReason::low_kp_conf: return "low_kp_conf";
        // overlap_crop 是内部类别名；六类封闭枚举里第 4 步的成员是 overlap_asparagus
        // （控制接口文档.md §4；新增第七类属接口变更，禁止）。
        case VetoReason::overlap_crop: return "overlap_asparagus";
        case VetoReason::too_close: return "too_close";
        case VetoReason::temporal_unstable: return "temporal_unstable";
    }
    return "unknown";
}

std::string render_veto_reason(VetoReason r, std::int64_t overlap_crop_class_id) {
    // 第 4 步 overlap：**唯一命中的作物类是 asparagus（class 0）**时主串渲染为
    // overlap_asparagus（与线上枚举一致）。其余（多作物 / 非芦笋作物）仍渲染
    // overlap_asparagus，因为六类封闭枚举只有这一个第 4 步成员；命中的作物类别
    // 由 Record::overlap_crop_class_id / overlap_crop_class_name /
    // overlap_crop_classes 携带（不做字符串猜谜）。
    (void)overlap_crop_class_id;
    return veto_reason_wire_name(r);
}

int veto_reason_step(VetoReason r) noexcept {
    switch (r) {
        case VetoReason::class_ambiguous: return 2;
        case VetoReason::kp_out_of_box: return 3;
        case VetoReason::low_kp_conf: return 3;
        case VetoReason::overlap_crop: return 4;
        case VetoReason::too_close: return 5;
        case VetoReason::temporal_unstable: return 6;
    }
    return 7;
}

bool veto_reason_from_wire_name(const std::string& name, VetoReason& out) noexcept {
    if (name == "class_ambiguous") { out = VetoReason::class_ambiguous; return true; }
    if (name == "kp_out_of_box") { out = VetoReason::kp_out_of_box; return true; }
    if (name == "low_kp_conf") { out = VetoReason::low_kp_conf; return true; }
    // 线上只有 overlap_asparagus；内部类别名 overlap_crop 也接受（往返友好）
    if (name == "overlap_asparagus" || name == "overlap_crop") {
        out = VetoReason::overlap_crop;
        return true;
    }
    if (name == "too_close") { out = VetoReason::too_close; return true; }
    if (name == "temporal_unstable") { out = VetoReason::temporal_unstable; return true; }
    return false;
}

std::optional<VetoReason> select_primary_veto(const std::vector<VetoReason>& reasons) {
    std::optional<VetoReason> best;
    int best_step = 0;
    std::string best_name;
    for (auto r : reasons) {
        const int step = veto_reason_step(r);
        const std::string name = veto_reason_wire_name(r);
        if (!best.has_value() || step < best_step ||
            (step == best_step && name < best_name)) {
            best = r;
            best_step = step;
            best_name = name;
        }
    }
    return best;
}

// ── 责任边界常量（C4） ─────────────────────────────────────────────────────
const char* const kFireAllowedNote =
    "fire_allowed 属控制侧：本模块不产出、不推断；恒为 null。"
    "最终触发许可 = vision_pass && control_safety_check && hardware_interlock，"
    "由控制侧独立判定。识别侧只提供可被独立否决的证据（哲学文档第 66-88 行）。";
const char* const kVisionLayerNote =
    "识别侧第一层门控（候选生成），不是最终安全门槛";
const char* const kDataNote =
    "本文件由噪声数据（随机噪声图 + 随机框/关键点）训练出的权重产生，"
    "仅用于验证推理—后处理链路是否打通；任何数值都不代表模型性能、"
    "危险假阳性率或安全结论（C7，哲学文档第 26/33 行）。";

// ── Record 视图 ────────────────────────────────────────────────────────────
std::vector<std::string> Record::veto_reason_strings() const {
    std::vector<std::string> out;
    out.reserve(veto_reasons.size());
    for (auto r : veto_reasons) out.push_back(veto_reason_wire_name(r));
    return out;
}

std::string Record::veto_reason_string() const {
    if (!veto_reason.has_value()) return std::string();
    return veto_reason_wire_name(*veto_reason);
}

std::vector<std::string> Record::veto_category_strings() const {
    std::vector<std::string> out;
    out.reserve(veto_reasons.size());
    for (auto r : veto_reasons) out.push_back(veto_reason_category_name(r));
    return out;
}

// ── 记录不变量（运行期强制） ───────────────────────────────────────────────
mylib::result<void> validate_record(const Record& rec) {
    auto fail = [](const std::string& msg) {
        return mylib::result<void>::failure(mylib::error_code::invalid_argument,
                                            "V3P1006 " + msg);
    };
    if (rec.class_id < 0) return fail("class_id 不得为负");
    for (double v : rec.bbox) {
        if (!finite(v)) return fail("bbox 必须是有限浮点数");
    }
    // 一级作物（保护区作物）记录：结构上不可能有关键点（红线，控制接口文档 §3.3）
    if (!rec.is_target) {
        if (rec.kp.has_value() || rec.kp_conf.has_value() ||
            rec.kp_uncertainty.has_value()) {
            return fail("保护区作物记录 kp/kp_conf/kp_uncertainty 必须全为空");
        }
        if (rec.kp_slot.has_value()) return fail("保护区作物记录 kp_slot 必须为空");
        if (rec.priority != -1) return fail("保护区作物记录 priority 必须是 -1");
        if (rec.vision_pass) return fail("保护区作物记录 vision_pass 必须为 false");
        if (rec.kp_in_box.has_value() || rec.kp_in_other_box.has_value() ||
            rec.kp_in_protected_box.has_value()) {
            return fail("保护区作物记录 kp_in_* 必须为空");
        }
    } else {
        if (rec.kp.has_value() != rec.kp_conf.has_value()) {
            return fail("候选记录的 kp 与 kp_conf 必须同时存在（低置信度要 veto 而不是丢点）");
        }
        if (rec.kp.has_value() && !rec.kp_slot.has_value()) {
            return fail("候选记录有关键点就必须有 kp_slot（类别 ↔ 通道自洽）");
        }
        for (const auto& kv : rec.veto_reasons) {
            (void)veto_reason_wire_name(kv);
        }
    }
    if (rec.vision_pass && (!rec.is_target || !rec.veto_reasons.empty())) {
        return fail("vision_pass=true 与 is_target/veto_reasons 冲突");
    }
    if (!finite(rec.class_conf) || !finite(rec.class_margin) ||
        !finite(rec.timestamp)) {
        return fail("class_conf/class_margin/timestamp 必须是有限浮点数");
    }
    if (!finite_or_none(rec.kp_conf) || !finite_or_none(rec.kp_uncertainty) ||
        !finite_or_none(rec.d_to_asparagus) || !finite_or_none(rec.allowed_offset)) {
        return fail("kp_conf/kp_uncertainty/d_to_asparagus/allowed_offset 必须是有限浮点数");
    }
    // T6 第二阶段：时序字段不变量（第 6 步写；作物记录恒不参与时序）
    if (rec.temporal_frames_seen < 0) {
        return fail("temporal_frames_seen 不得为负（0 = 未参与时序）");
    }
    if (!rec.is_target &&
        (rec.temporal_frames_seen != 0 || !rec.temporal_exemptions.empty())) {
        return fail("保护区作物记录不得携带时序状态（temporal_frames_seen 必须 0、"
                    "temporal_exemptions 必须为空）");
    }
    if (rec.kp.has_value()) {
        if (!finite((*rec.kp)[0]) || !finite((*rec.kp)[1])) {
            return fail("kp 必须是有限浮点数");
        }
    }
    return mylib::result<void>::success();
}

FrameCounts count_records(const std::vector<Record>& records) {
    FrameCounts c;
    c.n_records = static_cast<std::int64_t>(records.size());
    for (const auto& r : records) {
        if (r.is_target) {
            ++c.n_targets;
        } else {
            ++c.n_crop_records;
        }
        if (r.vision_pass) ++c.n_vision_pass;
        else ++c.n_vetoed;
    }
    return c;
}

// ── 确定性 JSON ────────────────────────────────────────────────────────────
mylib::result<std::string> record_to_json(const Record& rec) {
    json o;
    o["frame_id"] = rec.frame_id;
    o["timestamp"] = rec.timestamp;
    o["class_id"] = rec.class_id;
    o["class_name"] = rec.class_name;
    o["class_conf"] = rec.class_conf;
    o["class_margin"] = rec.class_margin;
    o["class_runner_up_conf"] = rec.class_runner_up_conf;
    o["bbox"] = json::array({rec.bbox[0], rec.bbox[1], rec.bbox[2], rec.bbox[3]});
    if (rec.kp.has_value()) {
        o["kp"] = json::array({(*rec.kp)[0], (*rec.kp)[1]});
    } else {
        o["kp"] = nullptr;
    }
    o["kp_conf"] = json_null_opt(rec.kp_conf);
    o["kp_uncertainty"] = json_null_opt(rec.kp_uncertainty);
    if (rec.kp_slot.has_value()) {
        o["kp_slot"] = *rec.kp_slot;
    } else {
        o["kp_slot"] = nullptr;
    }
    auto tri = [](const std::optional<bool>& v) {
        return v.has_value() ? json(*v) : json(nullptr);
    };
    o["kp_in_box"] = tri(rec.kp_in_box);
    o["kp_in_other_box"] = tri(rec.kp_in_other_box);
    o["kp_in_protected_box"] = tri(rec.kp_in_protected_box);
    o["d_to_asparagus"] = json_null_opt(rec.d_to_asparagus);
    o["nearest_asparagus_index"] = rec.nearest_asparagus_index;
    o["nearest_asparagus_zone_index"] = rec.nearest_asparagus_zone_index;
    o["allowed_offset"] = json_null_opt(rec.allowed_offset);
    o["priority"] = rec.priority;
    o["is_target"] = rec.is_target;
    o["vision_pass"] = rec.vision_pass;
    o["veto_reason"] = rec.veto_reason.has_value()
                           ? json(rec.veto_reason_string())
                           : json(nullptr);
    o["veto_reasons"] = rec.veto_reason_strings();
    o["veto_categories"] = rec.veto_category_strings();  // T6 扩展（overlap_crop 类别名）
    o["risk_flag"] = rec.risk_flag.has_value() ? json(*rec.risk_flag) : json(nullptr);
    o["safety_geometry"] =
        rec.safety_geometry.has_value() ? json(*rec.safety_geometry) : json(nullptr);
    o["temporal_frames_seen"] = rec.temporal_frames_seen;
    o["temporal_exemptions"] = rec.temporal_exemptions;
    o["raw_index"] = rec.raw_index;
    // T6 扩展：overlap_crop 携带作物类别
    o["overlap_crop_class_id"] = rec.overlap_crop_class_id;
    o["overlap_crop_class_name"] = rec.overlap_crop_class_name;
    o["overlap_crop_is_asparagus"] = rec.overlap_crop_is_asparagus;
    o["overlap_crop_classes"] = rec.overlap_crop_classes;
    // json 对象按键有序 ⇒ dump 确定性
    return mylib::result<std::string>::success(o.dump());
}

mylib::result<std::string> frame_document_to_json(const FrameDocument& doc) {
    json o;
    o["frame_id"] = doc.frame_id;
    o["timestamp"] = doc.timestamp;
    o["frame_index"] = doc.frame_index;
    o["image_hw"] = json::array({doc.image_hw[0], doc.image_hw[1]});
    o["imgsz"] = doc.imgsz;
    json pre;
    pre["letterbox_ratio"] = doc.letterbox_ratio;
    pre["letterbox_pad"] =
        json::array({doc.letterbox_pad[0], doc.letterbox_pad[1]});
    pre["coordinate_space"] = kCoordinateSpaceNote;
    o["preprocess"] = pre;

    // 派生计数（按 records 现算 ⇒ 不会与记录列表打架）
    const FrameCounts counts = count_records(doc.records);
    o["n_records"] = counts.n_records;
    o["n_targets"] = counts.n_targets;
    o["n_vision_pass"] = counts.n_vision_pass;

    json recs = json::array();
    for (const auto& r : doc.records) {
        auto rj = record_to_json(r);
        if (!rj.ok()) {
            return mylib::result<std::string>::failure(rj.error(), rj.message());
        }
        recs.push_back(json::parse(rj.value()));
    }
    o["records"] = recs;

    json diag = json::object();
    for (const auto& [k, v] : doc.diagnostics) diag[k] = v;  // std::map 有序
    o["diagnostics"] = diag;

    // ★ 责任边界：三个控制侧字段显式写 null（不给下游 doc.get(k, true) 的机会）
    o["fire_allowed"] = nullptr;
    o["fire_allowed_owner"] = kFireAllowedOwner;
    o["fire_allowed_note"] = kFireAllowedNote;
    o["control_safety_check"] = nullptr;
    o["hardware_interlock"] = nullptr;
    o["vision_layer"] = kVisionLayerNote;
    o["data_note"] = kDataNote;
    return mylib::result<std::string>::success(o.dump());
}

}  // namespace AI::neural_network::v3::run::processors
