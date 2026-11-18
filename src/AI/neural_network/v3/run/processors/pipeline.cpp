// pipeline.cpp - V3 T6 七步管线执行入口（注册化处理器链 + 结构化文档产出）
//
// 本文件**不含**任何「第 N 步是什么处理器」的分派 if-else：执行顺序完全来自
// ProcessorChain（由 registry 的 stage 在解析期定序）。新增处理器零代码改动（C6）。

#include "AI/neural_network/v3/run/processors/pipeline.h"

#include <algorithm>
#include <string>
#include <string_view>

namespace AI::neural_network::v3::run::processors {

namespace {

std::string join_keys(const std::vector<std::string>& keys) {
    std::string out;
    for (std::size_t i = 0; i < keys.size(); ++i) {
        if (i > 0) out += ",";
        out += keys[i];
    }
    return out;
}

}  // namespace

int grade_priority(const Record& rec, const PostprocessConfig& cfg) {
    int priority = 0;
    if (!rec.is_target) {
        // 保护区作物证据记录专用档（与 veto 的 -2 不混用）
        priority = -1;
    } else if (!rec.veto_reasons.empty()) {
        priority = -2;
    } else if (rec.risk_flag.has_value() &&
               *rec.risk_flag == kRiskFlagBelowMinTol) {
        // allowed_offset < min_tol 且处置为 high_risk：最高风险档
        priority = 0;
    } else {
        const int top = static_cast<int>(cfg.priority.offset_tiers_mm.size()) + 1;
        priority = top;
        if (rec.allowed_offset.has_value()) {
            for (std::size_t i = 0; i < cfg.priority.offset_tiers_mm.size(); ++i) {
                if (*rec.allowed_offset < cfg.priority.offset_tiers_mm[i]) {
                    priority = static_cast<int>(i) + 1;
                    break;
                }
            }
        }
        // 跨框降级（落在其他草种候选框内）：只降 priority，不 veto
        if (cfg.keypoint_gate.penalize_in_other_box &&
            rec.kp_in_other_box.value_or(false)) {
            priority += static_cast<int>(cfg.priority.in_other_box_penalty);
        }
    }
    // 第 6 步（时序）已实现：单帧/短序列走 exempt ⇒ frames_seen=1、写 temporal_single_frame_exempt、不产生 temporal_unstable；
    // 第 7 步 priority = max(p, 2)（p>-1 时，含 high_risk 0 档）；非豁免时连续帧不足才产生 temporal_unstable。
    for (const auto& e : rec.temporal_exemptions) {
        if (e == kTemporalSingleFrameExempt) {
            if (priority > -1) {  // -1（作物证据）/ -2（veto）不受影响
                priority = std::max(
                    priority,
                    static_cast<int>(cfg.temporal.single_frame_priority_floor));
            }
            break;
        }
    }
    priority = std::min(std::max(priority,
                                 static_cast<int>(cfg.priority.min_priority)),
                        static_cast<int>(cfg.priority.max_priority));
    return priority;
}

mylib::result<void> require_stateful_context(const ProcessorChain& chain,
                                             const StreamStateStore* store,
                                             std::string_view stream_id) {
    bool stateful = false;
    std::string stateful_key;
    for (const auto& e : chain.entries) {
        if (e.stateful) {
            stateful = true;
            stateful_key = e.key;
            break;
        }
    }
    if (!stateful) return mylib::result<void>::success();  // 无状态链：可并行、不需要 store
    if (store == nullptr) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "V3P1008 有状态处理器缺少 StreamStateStore（" + stateful_key +
                "）：状态必须由调用方持有并显式传入（不进算子缓存、不做全局单例）");
    }
    if (stream_id.empty()) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "V3P1009 有状态处理器缺少 stream 键（" + stateful_key +
                "）：stream 必须由调用方显式给定（不从线程 id 或全局推断）");
    }
    return mylib::result<void>::success();
}

mylib::result<FrameDocument> run_postprocess(const RawPrediction& raw,
                                             const FrameMeta& meta,
                                             const PostprocessConfig& cfg,
                                             const HeadBinding& head,
                                             const ProcessorChain& chain,
                                             StreamStateStore* store,
                                             std::string stream_id) {
    auto fail = [](const std::string& msg, mylib::error_code code) {
        return mylib::result<FrameDocument>::failure(code, msg);
    };

    const auto cfg_ok = validate_postprocess_config(cfg);
    if (!cfg_ok.ok()) {
        return mylib::result<FrameDocument>::failure(cfg_ok.error(), cfg_ok.message());
    }
    const auto raw_ok = check_raw_prediction(raw, head);
    if (!raw_ok.ok()) {
        return mylib::result<FrameDocument>::failure(raw_ok.error(), raw_ok.message());
    }
    if (chain.entries.empty()) {
        return fail("V3P1002 处理器链为空（run_postprocess 需要已解析的链）",
                    mylib::error_code::invalid_argument);
    }
    // ★ 有状态处理器的上下文门：缺 store / 缺 stream 键 ⇒ 确定性错误（无静默路径）
    const auto ctx_ok = require_stateful_context(chain, store, stream_id);
    if (!ctx_ok.ok()) {
        return mylib::result<FrameDocument>::failure(ctx_ok.error(), ctx_ok.message());
    }

    ProcessorContext ctx;
    ctx.config = &cfg;
    ctx.head = &head;
    ctx.raw = &raw;
    ctx.frame = &meta;
    ctx.store = store;
    ctx.stream_id = std::move(stream_id);
    ctx.diagnostics["pipeline.steps"] =
        "nms,class_conditioned_gather,keypoint_in_box_filter,asparagus_safety_zone,"
        "allowed_offset,temporal_consistency,risk_grading";

    int last_stage = 0;
    for (const auto& entry : chain.entries) {
        if (entry.desc == nullptr || !entry.desc->entry) {
            return fail("V3P1002 处理器链条目缺少契约或函数入口: " + entry.key,
                        mylib::error_code::invalid_argument);
        }
        if (entry.stage < last_stage) {
            // 运行期**不排序**：链必须已按 stage 升序解析好（解析期唯一排序点）
            return fail("V3P1002 处理器链未按 stage 升序（运行期不排序）: " + entry.key,
                        mylib::error_code::invalid_argument);
        }
        last_stage = entry.stage;
        ctx.trace.push_back(entry.key);
        auto r = entry.desc->entry(ctx);
        if (!r.ok()) {
            return mylib::result<FrameDocument>::failure(
                r.error(), r.message() + " [processor " + entry.key + "]");
        }
    }

    ctx.diagnostics["pipeline.trace"] = join_keys(ctx.trace);
    ctx.diagnostics["pipeline.temporal_participated"] =
        ctx.temporal.participated ? "true" : "false";
    ctx.diagnostics["pipeline.temporal_note"] = ctx.temporal.note;
    ctx.diagnostics["pipeline.temporal_stream_id"] = ctx.temporal.stream_id;
    ctx.diagnostics["pipeline.temporal_frame_index"] =
        std::to_string(ctx.temporal.frame_index);
    ctx.diagnostics["pipeline.temporal_single_frame_mode"] =
        ctx.temporal.single_frame_mode ? "true" : "false";
    ctx.diagnostics["safety_note"] =
        "识别侧只做第一层门控（候选生成）。vision_pass=True 不是放火许可；"
        "allowed_offset/priority 是给控制侧的输入，最终 fire_allowed 由控制侧独立"
        "判定（C4）。";
    ctx.diagnostics["noise_data_note"] = kDataNote;
    ctx.diagnostics["output.include_asparagus_records"] =
        cfg.output.include_asparagus_records ? "true" : "false";

    FrameDocument doc;
    doc.frame_id = meta.frame_id;
    doc.frame_index = meta.frame_index;
    doc.timestamp = meta.timestamp;
    doc.image_hw = raw.image_hw;
    doc.imgsz = meta.imgsz;
    doc.letterbox_ratio = raw.letterbox_ratio;
    doc.letterbox_pad = raw.letterbox_pad;

    // 输出过滤：是否保留保护区作物证据记录（Python postprocess 同口径）
    std::vector<Record>& src = ctx.records;
    doc.records.reserve(src.size());
    for (auto& r : src) {
        if (!cfg.output.include_asparagus_records && !r.is_target) continue;
        doc.records.push_back(r);
    }
    ctx.diagnostics["output.n_records_written"] =
        std::to_string(static_cast<std::int64_t>(doc.records.size()));
    doc.diagnostics = std::move(ctx.diagnostics);
    return mylib::result<FrameDocument>::success(std::move(doc));
}

}  // namespace AI::neural_network::v3::run::processors
