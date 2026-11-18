// builtin_processors.cpp - V3 T6 七个内置处理器（stage 1-7）的登记与实现
//
// 实现口径逐条对齐 E:\...\python\除草机-框选-关键点模型\src\postprocess.py：
//   第 1 步 NMS / 第 2 步 类别条件 gather（含类别门 + 作物结构性零关键点）/
//   第 3 步 框滤关键点（三布尔 + low_kp_conf）/ 第 4 步 安全区（d / in_zone + overlap_crop）/
//   第 5 步 allowed_offset（u + too_close/high_risk）/ 第 6 步 时序（按 stream 隔离的
//   状态处理器，状态在 StreamStateStore 中）/ 第 7 步 风险分级（priority / vision_pass / veto_reason）。
//
// 管线不做分派决策：本文件只是「注册表里的七个 ProcessorDesc」，管线按链序调用 entry。

#include "AI/neural_network/v3/run/processors/builtin_processors.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/run/processors/pipeline.h"
#include "AI/neural_network/v3/run/processors/processor.h"
#include "AI/neural_network/v3/run/processors/safety_zone.h"

namespace AI::neural_network::v3::run::processors {

namespace {

constexpr double kEps = 1e-9;

std::string fmt(double v) {
    std::ostringstream oss;
    oss << std::setprecision(17) << v;
    return oss.str();
}
std::string fmt_int(std::int64_t v) { return std::to_string(v); }
std::string fmt_bool(bool v) { return v ? "true" : "false"; }

const char* class_name_of(const HeadBinding& head, std::int64_t class_id) {
    const ClassKptBinding* b = head.class_of(class_id);
    return b == nullptr ? "unknown" : b->name.c_str();
}

// ── 第 1 步：NMS ───────────────────────────────────────────────────────────
mylib::result<void> run_step_nms(ProcessorContext& ctx) {
    const auto& cfg = *ctx.config;
    ctx.detections = decode_detections(*ctx.raw, *ctx.head, cfg.nms);
    auto& d = ctx.diagnostics;
    d["step1_nms.n_survivors"] = fmt_int(static_cast<std::int64_t>(ctx.detections.size()));
    d["step1_nms.conf_threshold"] = fmt(cfg.nms.conf_threshold);
    d["step1_nms.iou_threshold"] = fmt(cfg.nms.iou_threshold);
    d["step1_nms.class_agnostic"] = fmt_bool(cfg.nms.class_agnostic);
    d["step1_nms.max_det"] = fmt_int(cfg.nms.max_det);
    return mylib::result<void>::success();
}

// ── 第 2 步：类别条件 gather（含类别门 + 作物结构性零关键点） ───────────────
mylib::result<void> run_step_class_gather(ProcessorContext& ctx) {
    const auto& cfg = *ctx.config;
    const auto& head = *ctx.head;
    const auto& raw = *ctx.raw;
    std::int64_t n_ambiguous = 0;
    std::int64_t n_crop = 0;
    std::int64_t n_grass = 0;

    for (const auto& det : ctx.detections) {
        const ClassKptBinding* b = head.class_of(det.class_id);
        const bool has_kp = (b != nullptr) && b->has_keypoints;
        const std::string name = b == nullptr
                                     ? (std::string("class_") + std::to_string(det.class_id))
                                     : b->name;

        // 类别混淆：本类置信度低，或与次优类别概率几乎打平
        double runner_up = 0.0;
        bool any_other = false;
        for (std::size_t i = 0; i < det.class_scores.size(); ++i) {
            if (static_cast<std::int64_t>(i) == det.class_id) continue;
            if (!any_other || det.class_scores[i] > runner_up) {
                runner_up = det.class_scores[i];
            }
            any_other = true;
        }
        const double margin = det.class_conf - runner_up;
        const bool ambiguous = det.class_conf < cfg.class_gate.min_class_conf ||
                               margin < cfg.class_gate.min_margin;
        if (ambiguous) {
            ++n_ambiguous;
            // keep_as_evidence=false ⇒ 静默丢弃（不产证据记录）；缺省 true 保留为证据 + veto
            if (!cfg.class_gate.keep_as_evidence) continue;
        }

        Record rec;
        rec.frame_id = ctx.frame->frame_id;
        rec.timestamp = ctx.frame->timestamp;
        rec.class_id = det.class_id;
        rec.class_name = name;
        rec.class_conf = det.class_conf;
        rec.bbox = det.bbox;
        rec.class_margin = margin;
        rec.class_runner_up_conf = runner_up;
        rec.raw_index = static_cast<int>(det.anchor_index);
        rec.is_target = has_kp;
        if (ambiguous) rec.veto_reasons.push_back(VetoReason::class_ambiguous);

        if (!has_kp) {
            // ★★ 一级作物硬门控：按 class 的结构性置零 ★★
            // 只看「本类有没有关键点通道」，不看任何 vis / 阈值 / 置信度数值。
            // kp / kp_conf / kp_uncertainty / kp_slot 保持空缺（运行期不变量）。
            ++n_crop;
        } else {
            rec.kp_slot = static_cast<int>(b->slot);
            const auto kp = gather_keypoint(raw, head, det.class_id, det.anchor_index);
            if (!kp.has_value()) {
                return mylib::result<void>::failure(
                    mylib::error_code::internal_error,
                    std::string("V3P1001 gather 失败：类别 ") + name +
                        " 声明了关键点通道但没有可取的点");
            }
            rec.kp = std::array<double, 2>{kp->x, kp->y};
            rec.kp_conf = kp->conf;
            rec.kp_uncertainty =
                uncertainty_from_conf(kp->conf, cfg.offset.u_conf_anchors,
                                      cfg.offset.u_mm_at_anchors);
            ++n_grass;
        }
        ctx.records.push_back(std::move(rec));
    }

    bool asparagus_kp_all_none = true;
    bool asparagus_slots_all_none = true;
    for (const auto& r : ctx.records) {
        if (r.is_target) continue;
        if (r.kp.has_value()) asparagus_kp_all_none = false;
        if (r.kp_slot.has_value()) asparagus_slots_all_none = false;
    }
    auto& d = ctx.diagnostics;
    d["step2_class_conditioned_gather.n_detections"] =
        fmt_int(static_cast<std::int64_t>(ctx.detections.size()));
    d["step2_class_conditioned_gather.n_crop_records"] = fmt_int(n_crop);
    d["step2_class_conditioned_gather.n_grass_records"] = fmt_int(n_grass);
    d["step2_class_conditioned_gather.n_class_ambiguous"] = fmt_int(n_ambiguous);
    d["step2_class_conditioned_gather.min_class_conf"] = fmt(cfg.class_gate.min_class_conf);
    d["step2_class_conditioned_gather.min_margin"] = fmt(cfg.class_gate.min_margin);
    d["step2_class_conditioned_gather.asparagus_kp_all_none"] =
        fmt_bool(asparagus_kp_all_none);
    d["step2_class_conditioned_gather.asparagus_slots_all_none"] =
        fmt_bool(asparagus_slots_all_none);
    return mylib::result<void>::success();
}

// ── 第 3 步：框滤关键点（三布尔分开记 + low_kp_conf 只作用于草种本 slot） ────
mylib::result<void> run_step_box_gate(ProcessorContext& ctx) {
    const auto& cfg = *ctx.config;
    const double tol = cfg.keypoint_gate.box_tolerance_px;
    std::int64_t n_out_of_box = 0;
    std::int64_t n_low_kp_conf = 0;
    std::int64_t n_in_other_box = 0;
    std::int64_t n_in_protected_box = 0;

    for (std::size_t i = 0; i < ctx.records.size(); ++i) {
        Record& rec = ctx.records[i];
        if (!rec.kp.has_value()) continue;  // 保护区作物：没有关键点可滤（结构性）
        const double kx = (*rec.kp)[0];
        const double ky = (*rec.kp)[1];
        const bool in_own = point_in_box(kx, ky, rec.bbox, tol);
        rec.kp_in_box = in_own;

        // ★ D3 修复语义：两个独立信号各扫各的（不再跳过 is_target=false 的框）
        bool in_other = false;
        bool in_protected = false;
        for (std::size_t j = 0; j < ctx.records.size(); ++j) {
            if (j == i) continue;
            const auto& other = ctx.records[j];
            if (!point_in_box(kx, ky, other.bbox, 0.0)) continue;
            if (other.is_target) {
                in_other = true;
            } else {
                in_protected = true;
            }
        }
        rec.kp_in_other_box = in_other;
        rec.kp_in_protected_box = in_protected;

        if (!in_own) {
            rec.veto_reasons.push_back(VetoReason::kp_out_of_box);
            ++n_out_of_box;
        }
        // low_kp_conf 只作用于**草种本 slot**（kp_conf 存在即已保证是草种本 slot）
        if (rec.kp_conf.has_value() &&
            *rec.kp_conf < cfg.keypoint_gate.min_kp_conf) {
            rec.veto_reasons.push_back(VetoReason::low_kp_conf);
            ++n_low_kp_conf;
        }
        if (in_other) ++n_in_other_box;
        if (in_protected) ++n_in_protected_box;
    }

    auto& d = ctx.diagnostics;
    d["step3_keypoint_in_box_filter.n_out_of_box"] = fmt_int(n_out_of_box);
    d["step3_keypoint_in_box_filter.n_low_kp_conf"] = fmt_int(n_low_kp_conf);
    d["step3_keypoint_in_box_filter.n_in_other_box"] = fmt_int(n_in_other_box);
    d["step3_keypoint_in_box_filter.n_in_protected_box"] = fmt_int(n_in_protected_box);
    d["step3_keypoint_in_box_filter.box_tolerance_px"] = fmt(tol);
    d["step3_keypoint_in_box_filter.min_kp_conf"] =
        fmt(cfg.keypoint_gate.min_kp_conf);
    return mylib::result<void>::success();
}

// ── 第 4 步：保护区作物安全区（d / in_zone 各取全局最小 + overlap_crop 类别） ──
mylib::result<void> run_step_safety_zone(ProcessorContext& ctx) {
    const auto& cfg = *ctx.config;
    const auto& head = *ctx.head;
    // 安全区来源：**第 1 步 NMS 后全部保护区作物框**，不看它们是否被判 class_ambiguous
    // （宁可多算，不能因为「这个作物框拿不准」就把保护面积去掉）。
    std::vector<std::array<double, 4>> boxes;
    std::vector<std::int64_t> box_class;
    for (const auto& det : ctx.detections) {
        const ClassKptBinding* b = head.class_of(det.class_id);
        if (b != nullptr && b->crop) {
            boxes.push_back(det.bbox);
            box_class.push_back(det.class_id);
        }
    }

    std::int64_t n_overlap = 0;
    std::int64_t n_index_differs = 0;
    for (auto& rec : ctx.records) {
        if (!rec.kp.has_value()) continue;
        const NearestProtected near = nearest_protected(*rec.kp, boxes, cfg);
        rec.nearest_asparagus_index = near.index;
        rec.nearest_asparagus_zone_index = near.zone_index;
        if (near.d_box_px.has_value()) {
            rec.d_to_asparagus = *near.d_box_px * cfg.offset.mm_per_px;
        } else {
            rec.d_to_asparagus.reset();
        }
        rec.safety_geometry = zone_geometry_name(cfg.safety_zone.geometry);
        if (near.index_differs()) ++n_index_differs;

        if (near.in_zone) {
            // 命中的全部作物类别（去重升序）：多作物场景下携带完整信息
            std::vector<std::int64_t> hits;
            for (std::size_t k = 0; k < near.zone_distances.size(); ++k) {
                if (near.zone_distances[k] <= kEps) {
                    const std::int64_t cid = box_class[k];
                    if (std::find(hits.begin(), hits.end(), cid) == hits.end()) {
                        hits.push_back(cid);
                    }
                }
            }
            std::sort(hits.begin(), hits.end());
            rec.overlap_crop_classes = hits;
            if (near.zone_index >= 0 &&
                static_cast<std::size_t>(near.zone_index) < box_class.size()) {
                rec.overlap_crop_class_id = box_class[static_cast<std::size_t>(
                    near.zone_index)];
                rec.overlap_crop_class_name = class_name_of(head,
                                                            rec.overlap_crop_class_id);
            }
            rec.overlap_crop_is_asparagus =
                hits.size() == 1 && hits[0] == kAsparagusClassId;
            // 六类封闭枚举的线上字符串仍渲染 overlap_asparagus（见 veto_reason_wire_name）
            rec.veto_reasons.push_back(VetoReason::overlap_crop);
            ++n_overlap;
        }
    }

    auto& d = ctx.diagnostics;
    d["step4_asparagus_safety_zone.n_asparagus_boxes"] =
        fmt_int(static_cast<std::int64_t>(boxes.size()));
    d["step4_asparagus_safety_zone.geometry"] =
        zone_geometry_name(cfg.safety_zone.geometry);
    d["step4_asparagus_safety_zone.margin_mm"] = fmt(cfg.safety_zone.margin_mm);
    d["step4_asparagus_safety_zone.margin_px"] = fmt(margin_px(cfg));
    d["step4_asparagus_safety_zone.ellipse_axis_ratio"] =
        fmt(cfg.safety_zone.ellipse_axis_ratio);
    d["step4_asparagus_safety_zone.n_overlap"] = fmt_int(n_overlap);
    d["step4_asparagus_safety_zone.n_index_differs"] = fmt_int(n_index_differs);
    d["step4_asparagus_safety_zone.d_semantics"] =
        "min over boxes of d_box（到最近保护区作物框的距离，毫米）";
    d["step4_asparagus_safety_zone.in_zone_semantics"] =
        "min over boxes of d_zone == 0（任一保护区安全区被踩中）";
    return mylib::result<void>::success();
}

// ── 第 5 步：allowed_offset（u 分段线性 + veto / high_risk 两分支） ──────────
mylib::result<void> run_step_allowed_offset(ProcessorContext& ctx) {
    const auto& cfg = *ctx.config;
    std::int64_t n_too_close = 0;
    std::int64_t n_high_risk = 0;
    for (auto& rec : ctx.records) {
        if (!rec.kp.has_value() || !rec.kp_conf.has_value()) continue;
        const OffsetResult off = allowed_offset_from_distance(
            rec.d_to_asparagus, *rec.kp_conf, cfg);
        // 用同一份 u 覆写，保证公式与字段自洽（控制接口文档 §3.1）
        rec.kp_uncertainty = off.u_mm;
        rec.allowed_offset = off.allowed_offset;
        if (off.below_min_tol) {
            if (off.action == BelowMinTolAction::veto) {
                rec.veto_reasons.push_back(VetoReason::too_close);
                ++n_too_close;
            } else {
                rec.risk_flag = kRiskFlagBelowMinTol;
                ++n_high_risk;
            }
        }
    }
    auto& d = ctx.diagnostics;
    d["step5_allowed_offset.formula"] =
        "min(max_offset_mm, d_mm - r_spot_mm - margin_mm - u_mm)";
    d["step5_allowed_offset.r_spot_mm"] = fmt(cfg.offset.r_spot_mm);
    d["step5_allowed_offset.margin_mm"] = fmt(cfg.safety_zone.margin_mm);
    d["step5_allowed_offset.min_tol_mm"] = fmt(cfg.offset.min_tol_mm);
    d["step5_allowed_offset.max_offset_mm"] = fmt(cfg.offset.max_offset_mm);
    d["step5_allowed_offset.below_min_tol_action"] =
        below_min_tol_action_name(cfg.offset.below_min_tol_action);
    d["step5_allowed_offset.n_too_close_veto"] = fmt_int(n_too_close);
    d["step5_allowed_offset.n_high_risk_flagged"] = fmt_int(n_high_risk);
    return mylib::result<void>::success();
}

// ── 第 6 步：时序一致性（T6 第二阶段实现；状态在调用方持有的 StreamStateStore 中） ──
// 语义（Python temporal.py + postprocess.py 第 6 步等价）：
//   - 只有草种候选记录进入时序；作物证据记录恒不参与（frames_seen 保持 0）；
//   - 连续 window_frames 帧稳定才入候选，否则 veto temporal_unstable；
//   - 单帧/短序列模式 + single_frame_policy=exempt ⇒ frames_seen=1 + 豁免标记
//     （temporal_single_frame_exempt），不 veto；priority floor 由第 7 步按豁免标记施加；
//   - veto / error 两档策略同在第一阶段配置里可配可走（error ⇒ V3P1012 确定性失败）。
// 状态推进（关联/淘汰/乱序/丢帧/并发）全部在 StreamStateStore 里；本入口只做
// 「上下文校验 + 调用 advance + 把计数写进诊断」，不做任何时序判定（C9 不决策）。
mylib::result<void> run_step_temporal(ProcessorContext& ctx) {
    const auto& tcfg = ctx.config->temporal;
    auto& d = ctx.diagnostics;
    if (ctx.store == nullptr) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "V3P1008 有状态处理器 v3.pp.temporal 缺少 StreamStateStore：状态必须由调用方"
            "持有并显式传入（不进算子缓存、不做全局单例/线程局部）");
    }
    if (ctx.stream_id.empty()) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "V3P1009 有状态处理器 v3.pp.temporal 缺少 stream 键：必须由调用方显式给定"
            "（不从线程 id 或全局推断）");
    }
    if (ctx.frame == nullptr) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "V3P1008 时序推进缺少帧上下文 FrameMeta");
    }

    const auto adv = ctx.store->advance(ctx.stream_id, ctx);
    if (!adv.ok()) {
        // 乱序 / busy / single_frame_policy=error：确定性拒绝推进（状态不变）
        d["step6_temporal_consistency.participated"] = "false";
        d["step6_temporal_consistency.stream_id"] = ctx.stream_id;
        d["step6_temporal_consistency.implementation"] = "T6-phase2";
        d["step6_temporal_consistency.error"] = adv.message();
        d["step6_temporal_consistency.note"] = ctx.temporal.note;
        return mylib::result<void>::failure(adv.error(), adv.message());
    }

    TemporalCounters counters{};
    auto counters_r = ctx.store->stream_counters(ctx.stream_id);
    if (counters_r.ok()) counters = counters_r.value();

    d["step6_temporal_consistency.participated"] = "true";
    d["step6_temporal_consistency.implementation"] = "T6-phase2";
    d["step6_temporal_consistency.stream_id"] = ctx.stream_id;
    d["step6_temporal_consistency.frame_index"] =
        fmt_int(ctx.temporal.frame_index);
    d["step6_temporal_consistency.window_frames"] = fmt_int(tcfg.window_frames);
    d["step6_temporal_consistency.assoc_tol_px_min"] = fmt(tcfg.assoc_tol_px_min);
    d["step6_temporal_consistency.assoc_tol_ratio"] = fmt(tcfg.assoc_tol_ratio);
    d["step6_temporal_consistency.assoc_iou_min"] = fmt(tcfg.assoc_iou_min);
    d["step6_temporal_consistency.single_frame_policy"] =
        single_frame_policy_name(tcfg.single_frame_policy);
    d["step6_temporal_consistency.single_frame_priority_floor"] =
        fmt_int(tcfg.single_frame_priority_floor);
    d["step6_temporal_consistency.single_frame_mode"] =
        fmt_bool(ctx.temporal.single_frame_mode);
    d["step6_temporal_consistency.n_observations"] =
        fmt_int(ctx.temporal.observations);
    d["step6_temporal_consistency.n_temporal_unstable"] =
        fmt_int(ctx.temporal.n_unstable);
    d["step6_temporal_consistency.n_exempted_single_frame"] =
        fmt_int(ctx.temporal.n_exempted);
    d["step6_temporal_consistency.n_tracks_active"] =
        fmt_int(ctx.temporal.n_tracks_active);
    d["step6_temporal_consistency.n_tracks_created"] =
        fmt_int(ctx.temporal.n_tracks_created);
    d["step6_temporal_consistency.n_tracks_evicted"] =
        fmt_int(ctx.temporal.n_tracks_evicted);
    // 累计计数（字段名固定：T11 Session::stats 直接读）
    d["step6_temporal_consistency.frames_advanced"] = fmt_int(counters.frames_advanced);
    d["step6_temporal_consistency.observations"] = fmt_int(counters.observations);
    d["step6_temporal_consistency.tracks_created"] = fmt_int(counters.tracks_created);
    d["step6_temporal_consistency.tracks_matched"] = fmt_int(counters.tracks_matched);
    d["step6_temporal_consistency.tracks_evicted"] = fmt_int(counters.tracks_evicted);
    d["step6_temporal_consistency.tracks_active"] = fmt_int(counters.tracks_active);
    d["step6_temporal_consistency.max_tracks_active"] =
        fmt_int(counters.max_tracks_active);
    d["step6_temporal_consistency.out_of_order_frames"] =
        fmt_int(counters.out_of_order_frames);
    d["step6_temporal_consistency.dropped_frames"] = fmt_int(counters.dropped_frames);
    d["step6_temporal_consistency.drop_events"] = fmt_int(counters.drop_events);
    d["step6_temporal_consistency.enter_conflicts"] = fmt_int(counters.enter_conflicts);
    d["step6_temporal_consistency.note"] = ctx.temporal.note;
    return mylib::result<void>::success();
}

// ── 第 7 步：风险分级（priority / vision_pass / veto_reason） ───────────────
mylib::result<void> run_step_risk_grading(ProcessorContext& ctx) {
    const auto& cfg = *ctx.config;
    std::map<std::string, std::int64_t> veto_counts;
    std::map<std::string, std::int64_t> priority_counts;
    std::int64_t n_vision_pass = 0;
    std::int64_t n_non_target = 0;

    for (auto& rec : ctx.records) {
        rec.veto_reason = select_primary_veto(rec.veto_reasons);
        rec.vision_pass = rec.is_target && rec.veto_reasons.empty();
        rec.priority = grade_priority(rec, cfg);
        const auto check = validate_record(rec);
        if (!check.ok()) {
            return mylib::result<void>::failure(check.error(), check.message());
        }
        for (auto r : rec.veto_reasons) {
            ++veto_counts[veto_reason_wire_name(r)];
        }
        ++priority_counts[std::to_string(rec.priority)];
        if (rec.vision_pass) ++n_vision_pass;
        if (!rec.is_target) ++n_non_target;
    }

    auto& d = ctx.diagnostics;
    d["step7_risk_grading.n_records"] = fmt_int(static_cast<std::int64_t>(ctx.records.size()));
    d["step7_risk_grading.n_vision_pass"] = fmt_int(n_vision_pass);
    d["step7_risk_grading.n_vetoed"] =
        fmt_int(static_cast<std::int64_t>(ctx.records.size()) - n_vision_pass);
    d["step7_risk_grading.n_non_target"] = fmt_int(n_non_target);
    for (const auto& [name, count] : veto_counts) {
        d["step7_risk_grading.veto_reason_counts." + name] = fmt_int(count);
    }
    for (const auto& [name, count] : priority_counts) {
        d["step7_risk_grading.priority_counts." + name] = fmt_int(count);
    }
    std::string tiers;
    for (std::size_t i = 0; i < cfg.priority.offset_tiers_mm.size(); ++i) {
        if (i > 0) tiers += ",";
        tiers += fmt(cfg.priority.offset_tiers_mm[i]);
    }
    d["step7_risk_grading.offset_tiers_mm"] = tiers;
    return mylib::result<void>::success();
}

// ── 登记 ───────────────────────────────────────────────────────────────────
registry::ProcessorDesc make_desc(const char* key, int stage, bool stateful,
                                  std::vector<std::string> consumes,
                                  std::vector<std::string> produces,
                                  std::vector<registry::ParamSpec> params,
                                  registry::ProcessorFn entry, std::string desc) {
    registry::ProcessorDesc d;
    d.key = key;
    d.stage = stage;
    d.stateful = stateful;
    d.consumes = std::move(consumes);
    d.produces = std::move(produces);
    d.params_schema = std::move(params);
    d.entry = std::move(entry);
    d.description = std::move(desc);
    return d;
}

}  // namespace

void ensure_builtin_processors(registry::Registry& reg) {
    using PS = registry::ParamSpec;
    auto add = [&reg](registry::ProcessorDesc d) {
        if (!reg.find_processor(d.key)) {
            (void)reg.register_processor(std::move(d));
        }
    };

    add(make_desc("v3.pp.nms", 1, false, {"Predictions"}, {"Detections"},
                  {{"conf_threshold", registry::ParamType::float64, true},
                   {"iou_threshold", registry::ParamType::float64, true},
                   {"max_det", registry::ParamType::int64, true},
                   {"class_agnostic", registry::ParamType::boolean, true}},
                  &run_step_nms,
                  "第 1 步 NMS：conf 0.25 / iou 0.7 / max_det 100 / class_agnostic=false"
                  "（按类独立抑制；安全距离不走 IoU）"));

    add(make_desc("v3.pp.class_gather", 2, false, {"Detections"}, {"Records"},
                  {{"min_class_conf", registry::ParamType::float64, true},
                   {"min_margin", registry::ParamType::float64, true},
                   {"keep_as_evidence", registry::ParamType::boolean, true}},
                  &run_step_class_gather,
                  "第 2 步 类别条件 gather：按检测类别取本类那一个 slot；类别门判"
                  "class_ambiguous；作物类 class_kpt_channels==0 ⇒ 结构上永不产出 kp"));

    add(make_desc("v3.pp.box_gate", 3, false, {"Records"}, {"Records"},
                  {{"box_tolerance_px", registry::ParamType::float64, true},
                   {"min_kp_conf", registry::ParamType::float64, true}},
                  &run_step_box_gate,
                  "第 3 步 框滤关键点：kp_in_box / kp_in_other_box / "
                  "kp_in_protected_box 三布尔分开记；low_kp_conf 只作用于草种本 slot"));

    add(make_desc("v3.pp.safety_zone", 4, false, {"Records", "Detections"},
                  {"Records"},
                  {{"geometry", registry::ParamType::string, true},
                   {"ellipse_axis_ratio", registry::ParamType::float64, true},
                   {"margin_mm", registry::ParamType::float64, true}},
                  &run_step_safety_zone,
                  "第 4 步 保护区作物安全区：d=min(d_box)、in_zone=(min(d_zone)==0)，"
                  "两个 argmin 分开记；overlap_crop 携带作物类别"));

    add(make_desc("v3.pp.allowed_offset", 5, false, {"Records"}, {"Records"},
                  {{"r_spot_mm", registry::ParamType::float64, true},
                   {"min_tol_mm", registry::ParamType::float64, true},
                   {"max_offset_mm", registry::ParamType::float64, true},
                   {"u_conf_anchors", registry::ParamType::float64_list, true},
                   {"u_mm_at_anchors", registry::ParamType::float64_list, true},
                   {"below_min_tol_action", registry::ParamType::string, true},
                   {"mm_per_px", registry::ParamType::float64, true}},
                  &run_step_allowed_offset,
                  "第 5 步 allowed_offset = min(max_offset, d-r_spot-margin-u)（下限不"
                  "截断）；too_close（veto）与 high_risk 两分支"));

    add(make_desc("v3.pp.temporal", 6, /*stateful=*/true, {"Records"}, {"Records"},
                  {{"window_frames", registry::ParamType::int64, true},
                   {"assoc_tol_px_min", registry::ParamType::float64, true},
                   {"assoc_tol_ratio", registry::ParamType::float64, true},
                   {"assoc_iou_min", registry::ParamType::float64, true},
                   {"single_frame_policy", registry::ParamType::string, false},
                   {"single_frame_priority_floor", registry::ParamType::int64, false}},
                  &run_step_temporal,
                  "第 6 步 时序一致性（T6 第二阶段已实现）：按 stream 隔离（状态由调用方"
                  "持有的 StreamStateStore 承载）、连续 window_frames 帧稳定才入候选、"
                  "单帧 exempt/veto/error 三档、乱序帧确定性拒绝、丢帧记数并中断连续性"));

    add(make_desc("v3.pp.risk_grading", 7, false, {"Records"}, {"FrameDocument"},
                  {{"offset_tiers_mm", registry::ParamType::float64_list, true},
                   {"in_other_box_penalty", registry::ParamType::int64, true},
                   {"min_priority", registry::ParamType::int64, true},
                   {"max_priority", registry::ParamType::int64, true},
                   {"penalize_in_other_box", registry::ParamType::boolean, true}},
                  &run_step_risk_grading,
                  "第 7 步 风险分级：veto_reason 取管线最早一条、vision_pass = "
                  "is_target && 无 veto、priority 定档 + 跨框降级 + 钳制"));
}

registry::Registry& global_registry_with_builtin_processors() {
    registry::Registry& reg = registry::Registry::global();
    compile::ensure_builtin_registered(reg);
    ensure_builtin_processors(reg);
    return reg;
}

std::string builtin_processor_chain_spec() {
    return "v3.pp.nms,v3.pp.class_gather,v3.pp.box_gate,v3.pp.safety_zone,"
           "v3.pp.allowed_offset,v3.pp.temporal,v3.pp.risk_grading";
}

}  // namespace AI::neural_network::v3::run::processors
