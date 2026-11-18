// stream_state.cpp - V3 T6 第二阶段：per-stream 时序状态存储的实现（关联/淘汰/乱序/丢帧/并发）
//
// 实现口径见 stream_state.h 顶部注释（语义真源 = Python temporal.py + postprocess.py）。
// 本文件只做三件事：状态生命周期、确定性关联与淘汰、计数与快照；
// **不做**任何安全判定（priority / vision_pass 归第 7 步，veto 只写 temporal_unstable）。

#include "AI/neural_network/v3/run/processors/stream_state.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <utility>

#include "AI/neural_network/v3/run/processors/decode.h"

namespace AI::neural_network::v3::run::processors {

namespace {

constexpr const char* kCodeMissingContext = "V3P1008";
constexpr const char* kCodeBadStreamKey = "V3P1009";
constexpr const char* kCodeBusy = "V3P1010";
constexpr const char* kCodeOutOfOrder = "V3P1011";
constexpr const char* kCodeSingleFrameError = "V3P1012";

std::string bad_stream_key(const std::string& why, std::string_view id) {
    return std::string(kCodeBadStreamKey) + " " + why + ": '" + std::string(id) + "'";
}

std::string busy_msg(std::string_view id) {
    return std::string(kCodeBusy) +
           " stream 正被别的线程推进（同 stream 不可并发进入）: '" +
           std::string(id) + "'";
}

// 单帧/短序列模式：序列总帧数 < window_frames（未声明 ⇒ 按 1 帧，对齐 Python
// `run_postprocess(tracker=None)` 的 `begin_sequence(1)`）。
bool is_single_frame_mode(std::int64_t sequence_length, std::int64_t window_frames) {
    const std::int64_t n = sequence_length < 0 ? 1 : sequence_length;
    return n < window_frames;
}

// 一条轨迹（关联的持久状态）
struct TrackState {
    std::int64_t track_id = 0;
    std::int64_t class_id = 0;
    std::array<double, 4> bbox{0.0, 0.0, 0.0, 0.0};
    std::optional<std::array<double, 2>> kp;
    std::int64_t frames_seen = 0;
    std::int64_t last_seen_frame = -1;
};

// 本帧的一条观测（= 一条草种候选记录）
struct Observation {
    std::size_t record_index = 0;
    std::int64_t class_id = 0;
    std::array<double, 4> bbox{0.0, 0.0, 0.0, 0.0};
    std::optional<std::array<double, 2>> kp;
    int raw_index = -1;
};

// 候选配对（全序：距离升序 → raw_index 升序 → track_id 升序）
struct Pair {
    double dist = 0.0;
    int raw_index = -1;
    std::int64_t track_id = 0;
    std::size_t obs = 0;
    std::size_t track = 0;
};

}  // namespace

// ── 状态槽（每个 stream 一份；mutex 保证同 stream 不可并发进入） ────────────
struct StreamSlot {
    mutable std::mutex mutex;  // per-stream 不可并发进入的唯一执行点
    std::string id;
    std::int64_t sequence_length = -1;  // -1 = 调用方未声明（单帧序列口径）
    std::int64_t window_frames = 2;     // 最近一次 advance 用的窗口（快照 single_frame_mode 用；
                                        // 2 = 阈值表 §1 的 temporal.window_frames 缺省值）
    std::int64_t last_frame_index = -1;
    std::int64_t next_track_id = 0;
    std::vector<TrackState> tracks;  // 顺序 = 创建序（track_id 升序），确定性
    TemporalCounters counters{};
    // enter_conflicts 可能在不持锁时自增（try_lock 失败分支），单列原子量
    std::atomic<std::int64_t> enter_conflicts{0};
};

namespace {

void clear_state(StreamSlot& slot) {
    slot.last_frame_index = -1;
    slot.next_track_id = 0;
    slot.tracks.clear();
    slot.counters = TemporalCounters{};
    slot.enter_conflicts.store(0);
}

TemporalCounters copy_counters(const StreamSlot& slot) {
    TemporalCounters c = slot.counters;
    c.enter_conflicts = slot.enter_conflicts.load();
    return c;
}

}  // namespace

double temporal_assoc_tolerance_px(const std::array<double, 4>& bbox,
                                   const TemporalConfig& cfg) noexcept {
    const double w = std::max(0.0, bbox[2] - bbox[0]);
    const double h = std::max(0.0, bbox[3] - bbox[1]);
    const double short_side = std::min(w, h);
    return std::max(cfg.assoc_tol_px_min, cfg.assoc_tol_ratio * short_side);
}

// ── StreamLease ───────────────────────────────────────────────────────────
StreamLease::StreamLease(StreamLease&& other) noexcept : slot_(std::move(other.slot_)) {}

StreamLease& StreamLease::operator=(StreamLease&& other) noexcept {
    if (this != &other) {
        release();
        slot_ = std::move(other.slot_);
    }
    return *this;
}

StreamLease::~StreamLease() { release(); }

void StreamLease::release() noexcept {
    if (!slot_) return;
    slot_->mutex.unlock();
    slot_.reset();
}

// ── PerStreamStateStore ───────────────────────────────────────────────────
PerStreamStateStore::~PerStreamStateStore() = default;

std::shared_ptr<StreamSlot> PerStreamStateStore::find(std::string_view stream_id) const {
    std::lock_guard<std::mutex> guard(map_mutex_);
    const auto it = slots_.find(std::string(stream_id));
    return it == slots_.end() ? nullptr : it->second;
}

std::shared_ptr<StreamSlot> PerStreamStateStore::find_or_create(
    std::string_view stream_id, std::int64_t sequence_length) {
    std::lock_guard<std::mutex> guard(map_mutex_);
    const std::string key(stream_id);
    const auto it = slots_.find(key);
    if (it != slots_.end()) return it->second;
    auto slot = std::make_shared<StreamSlot>();
    slot->id = key;
    slot->sequence_length = sequence_length;
    slots_.emplace(key, slot);
    ++streams_created_;
    return slot;
}

mylib::result<void> PerStreamStateStore::create(std::string_view stream_id,
                                                std::int64_t sequence_length) {
    if (stream_id.empty()) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            bad_stream_key("stream 键不得为空（必须由调用方显式给定）", stream_id));
    }
    if (sequence_length < -1) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            bad_stream_key("sequence_length 非法（只允许 -1 或 >= 0）", stream_id));
    }
    // 说明：single_frame_policy=error 的确定性拒绝发生在 advance（那里才有配置可读；
    // create 只负责生命周期，不持有配置）。
    std::shared_ptr<StreamSlot> slot = find(stream_id);
    const bool existed = slot != nullptr;
    if (slot == nullptr) {
        slot = find_or_create(stream_id, sequence_length);
    }
    if (!slot->mutex.try_lock()) {
        slot->enter_conflicts.fetch_add(1);
        return mylib::result<void>::failure(mylib::error_code::unavailable,
                                            busy_msg(stream_id));
    }
    clear_state(*slot);
    slot->sequence_length = sequence_length;
    if (existed) slot->counters.resets = 1;
    slot->mutex.unlock();
    return mylib::result<void>::success();
}

mylib::result<void> PerStreamStateStore::reset(std::string_view stream_id) {
    if (stream_id.empty()) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            bad_stream_key("stream 键不得为空（必须由调用方显式给定）", stream_id));
    }
    std::shared_ptr<StreamSlot> slot = find(stream_id);
    if (slot == nullptr) slot = find_or_create(stream_id, -1);
    if (!slot->mutex.try_lock()) {
        slot->enter_conflicts.fetch_add(1);
        return mylib::result<void>::failure(mylib::error_code::unavailable,
                                            busy_msg(stream_id));
    }
    clear_state(*slot);
    slot->counters.resets = 1;  // 该 stream 被 reset 的次数（reset 后从 1 起算）
    slot->mutex.unlock();
    return mylib::result<void>::success();
}

mylib::result<void> PerStreamStateStore::destroy(std::string_view stream_id) {
    if (stream_id.empty()) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            bad_stream_key("stream 键不得为空（必须由调用方显式给定）", stream_id));
    }
    std::lock_guard<std::mutex> guard(map_mutex_);
    const auto it = slots_.find(std::string(stream_id));
    if (it == slots_.end()) return mylib::result<void>::success();  // 幂等
    slots_.erase(it);
    ++streams_destroyed_;
    return mylib::result<void>::success();
}

void PerStreamStateStore::clear_all() {
    std::lock_guard<std::mutex> guard(map_mutex_);
    streams_destroyed_ += static_cast<std::int64_t>(slots_.size());
    slots_.clear();
}

mylib::result<StreamLease> PerStreamStateStore::try_lease(std::string_view stream_id) {
    if (stream_id.empty()) {
        return mylib::result<StreamLease>::failure(
            mylib::error_code::invalid_argument,
            bad_stream_key("stream 键不得为空（必须由调用方显式给定）", stream_id));
    }
    std::shared_ptr<StreamSlot> slot = find(stream_id);
    if (slot == nullptr) slot = find_or_create(stream_id, -1);
    if (!slot->mutex.try_lock()) {
        slot->enter_conflicts.fetch_add(1);
        return mylib::result<StreamLease>::failure(mylib::error_code::unavailable,
                                                   busy_msg(stream_id));
    }
    return mylib::result<StreamLease>::success(StreamLease(std::move(slot)));
}

mylib::result<void> PerStreamStateStore::advance(std::string_view stream_id,
                                                 ProcessorContext& ctx) {
    if (stream_id.empty()) {
        ctx.temporal = TemporalOutcome{};
        ctx.temporal.note = "temporal: stream 键为空（调用方未显式给定）";
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            bad_stream_key("stream 键不得为空（必须由调用方显式给定）", stream_id));
    }
    if (ctx.config == nullptr || ctx.frame == nullptr) {
        ctx.temporal = TemporalOutcome{};
        ctx.temporal.note = "temporal: 缺少配置或帧上下文";
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            std::string(kCodeMissingContext) +
                " 时序推进需要非空的 PostprocessConfig 与 FrameMeta");
    }
    std::shared_ptr<StreamSlot> slot = find_or_create(stream_id, -1);
    if (!slot->mutex.try_lock()) {
        // ★ 同 stream 不可并发进入：确定性 busy 拒绝（不阻塞、不死锁）
        slot->enter_conflicts.fetch_add(1);
        ctx.temporal = TemporalOutcome{};
        ctx.temporal.stream_id = std::string(stream_id);
        ctx.temporal.note = "temporal: 同 stream 并发进入被拒绝（busy）";
        return mylib::result<void>::failure(mylib::error_code::unavailable,
                                            busy_msg(stream_id));
    }
    // try_lock 成功后用 adopt_lock 接管，异常安全地释放
    std::unique_lock<std::mutex> guard(slot->mutex, std::adopt_lock);

    const TemporalConfig& tcfg = ctx.config->temporal;
    const std::int64_t window = tcfg.window_frames;
    slot->window_frames = window;
    const bool single = is_single_frame_mode(slot->sequence_length, window);

    // 单帧策略 error：宁可在这里失败，也不在产出半个序列结果之后再报错
    if (single && tcfg.single_frame_policy == SingleFramePolicy::error) {
        ctx.temporal = TemporalOutcome{};
        ctx.temporal.stream_id = slot->id;
        ctx.temporal.single_frame_mode = true;
        ctx.temporal.note =
            "temporal: single_frame_policy=error 且序列无法满足 window_frames";
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            std::string(kCodeSingleFrameError) +
                " 序列帧数 < window_frames(" + std::to_string(window) +
                ")，而 single_frame_policy=error：拒绝在无法满足时序要求时给出候选"
                "（stream '" + slot->id + "'）");
    }

    const std::int64_t frame_index = ctx.frame->frame_index;

    // ★ 乱序：只允许 frame_index 严格递增的帧推进轨迹（状态保持不变）
    if (frame_index <= slot->last_frame_index) {
        ++slot->counters.out_of_order_frames;
        ctx.temporal = TemporalOutcome{};
        ctx.temporal.stream_id = slot->id;
        ctx.temporal.frame_index = frame_index;
        ctx.temporal.single_frame_mode = single;
        ctx.temporal.note = "temporal: 乱序帧被拒绝推进（状态保持不变）";
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            std::string(kCodeOutOfOrder) + " 乱序帧被拒绝：frame_index=" +
                std::to_string(frame_index) + " <= last_frame_index=" +
                std::to_string(slot->last_frame_index) + "（stream '" + slot->id +
                "'）；多帧在途必须按 frame_index 递增顺序推进");
    }

    // ★ 丢帧：跳号 ⇒ 计数 + 轨迹连续性中断（既有轨迹全部清空）
    const bool discontinuity = slot->last_frame_index >= 0 &&
                               frame_index > slot->last_frame_index + 1;
    if (discontinuity) {
        const std::int64_t skipped = frame_index - slot->last_frame_index - 1;
        slot->counters.dropped_frames += skipped;
        ++slot->counters.drop_events;
        const std::int64_t dropped_tracks =
            static_cast<std::int64_t>(slot->tracks.size());
        slot->counters.tracks_cleared_on_discontinuity += dropped_tracks;
        slot->counters.tracks_evicted += dropped_tracks;
        slot->tracks.clear();
    }
    slot->last_frame_index = frame_index;
    ++slot->counters.frames_advanced;

    // ── 本帧观测：只有草种候选记录（is_target=true）进入时序 ────────────────
    std::vector<Observation> obs;
    obs.reserve(ctx.records.size());
    for (std::size_t i = 0; i < ctx.records.size(); ++i) {
        const Record& rec = ctx.records[i];
        if (!rec.is_target) continue;  // 作物证据记录恒不参与时序（Python 同口径）
        Observation o;
        o.record_index = i;
        o.class_id = rec.class_id;
        o.bbox = rec.bbox;
        o.kp = rec.kp;
        o.raw_index = rec.raw_index;
        obs.push_back(o);
    }

    // ── 候选配对：同类别 + IoU 门槛 + 关键点距离门槛（两条都要满足） ────────
    std::vector<Pair> pairs;
    for (std::size_t oi = 0; oi < obs.size(); ++oi) {
        const double tol = temporal_assoc_tolerance_px(obs[oi].bbox, tcfg);
        for (std::size_t ti = 0; ti < slot->tracks.size(); ++ti) {
            const TrackState& tr = slot->tracks[ti];
            if (tr.class_id != obs[oi].class_id) continue;
            if (box_iou_xyxy(tr.bbox, obs[oi].bbox) < tcfg.assoc_iou_min) continue;
            double dist = 0.0;
            if (tr.kp.has_value() && obs[oi].kp.has_value()) {
                const double dx = (*obs[oi].kp)[0] - (*tr.kp)[0];
                const double dy = (*obs[oi].kp)[1] - (*tr.kp)[1];
                dist = std::sqrt(dx * dx + dy * dy);
                if (dist > tol) continue;
            }
            Pair p;
            p.dist = dist;
            p.raw_index = obs[oi].raw_index;
            p.track_id = tr.track_id;
            p.obs = oi;
            p.track = ti;
            pairs.push_back(p);
        }
    }
    std::sort(pairs.begin(), pairs.end(), [](const Pair& a, const Pair& b) {
        if (a.dist != b.dist) return a.dist < b.dist;
        if (a.raw_index != b.raw_index) return a.raw_index < b.raw_index;
        if (a.track_id != b.track_id) return a.track_id < b.track_id;
        return a.obs < b.obs;  // 理论不可达（同一 obs+track 只产生一个 pair）
    });

    std::vector<char> obs_used(obs.size(), 0);
    std::vector<char> track_used(slot->tracks.size(), 0);
    std::vector<std::int64_t> obs_frames_seen(obs.size(), 0);
    for (const Pair& p : pairs) {
        if (obs_used[p.obs] != 0 || track_used[p.track] != 0) continue;
        obs_used[p.obs] = 1;
        track_used[p.track] = 1;
        TrackState& tr = slot->tracks[p.track];
        ++tr.frames_seen;
        tr.last_seen_frame = frame_index;
        tr.bbox = obs[p.obs].bbox;
        tr.kp = obs[p.obs].kp;
        obs_frames_seen[p.obs] = tr.frames_seen;
        ++slot->counters.tracks_matched;
    }

    // ── 轨迹淘汰（严格连续语义）：帧末淘汰本帧未被匹配到的轨迹 ──────────────
    const std::int64_t evicted =
        static_cast<std::int64_t>(std::count(track_used.begin(), track_used.end(), 0));
    if (evicted > 0) {
        std::vector<TrackState> kept;
        kept.reserve(slot->tracks.size() - static_cast<std::size_t>(evicted));
        for (std::size_t ti = 0; ti < slot->tracks.size(); ++ti) {
            if (track_used[ti] != 0) kept.push_back(std::move(slot->tracks[ti]));
        }
        slot->tracks = std::move(kept);
        slot->counters.tracks_evicted += evicted;
    }

    // ── 未匹配观测 ⇒ 新轨迹（frames_seen = 1，对应「轨迹连续性中断/闪光」语义） ──
    std::int64_t created = 0;
    for (std::size_t oi = 0; oi < obs.size(); ++oi) {
        if (obs_used[oi] != 0) continue;
        TrackState tr;
        tr.track_id = slot->next_track_id++;
        tr.class_id = obs[oi].class_id;
        tr.bbox = obs[oi].bbox;
        tr.kp = obs[oi].kp;
        tr.frames_seen = 1;
        tr.last_seen_frame = frame_index;
        slot->tracks.push_back(tr);
        obs_frames_seen[oi] = 1;
        ++created;
        ++slot->counters.tracks_created;
    }

    slot->counters.observations += static_cast<std::int64_t>(obs.size());
    slot->counters.tracks_active = static_cast<std::int64_t>(slot->tracks.size());
    slot->counters.max_tracks_active =
        std::max(slot->counters.max_tracks_active, slot->counters.tracks_active);

    // ── verdict 回写记录（exempt / veto 二选一） ───────────────────────────
    std::int64_t n_unstable = 0;
    std::int64_t n_exempted = 0;
    for (std::size_t oi = 0; oi < obs.size(); ++oi) {
        Record& rec = ctx.records[obs[oi].record_index];
        const std::int64_t seen = obs_frames_seen[oi];
        rec.temporal_frames_seen = static_cast<int>(seen);
        rec.temporal_exemptions.clear();
        if (single && tcfg.single_frame_policy == SingleFramePolicy::exempt) {
            // ★ 单帧显式豁免：不算通过时序验证，但也不 veto；priority 由第 7 步按
            //   single_frame_priority_floor 抬到「不得更危险」的下限。
            rec.temporal_exemptions.push_back(kTemporalSingleFrameExempt);
            ++n_exempted;
            ++slot->counters.exempted_single_frame;
        } else {
            // 非单帧模式，或单帧策略为 veto：帧数不足 ⇒ temporal_unstable
            if (seen < window) {
                rec.veto_reasons.push_back(VetoReason::temporal_unstable);
                ++n_unstable;
                ++slot->counters.temporal_unstable;
            }
        }
    }

    ctx.temporal = TemporalOutcome{};
    ctx.temporal.participated = true;
    ctx.temporal.single_frame_mode = single;
    ctx.temporal.stream_id = slot->id;
    ctx.temporal.frame_index = frame_index;
    ctx.temporal.observations = static_cast<std::int64_t>(obs.size());
    ctx.temporal.n_unstable = n_unstable;
    ctx.temporal.n_exempted = n_exempted;
    ctx.temporal.n_tracks_active = slot->counters.tracks_active;
    ctx.temporal.n_tracks_created = created;
    ctx.temporal.n_tracks_evicted = evicted;
    if (single && tcfg.single_frame_policy == SingleFramePolicy::exempt) {
        ctx.temporal.note =
            "temporal: 单帧/短序列模式 ⇒ 显式豁免（frames_seen=1 + 豁免标记 + priority "
            "floor 由第 7 步施加）";
    } else if (discontinuity) {
        ctx.temporal.note =
            "temporal: 丢帧 ⇒ 轨迹连续性中断（既有轨迹清空，本帧一律从 frames_seen=1 起算）";
    } else if (!single) {
        ctx.temporal.note = "temporal: 有序推进（连续 window_frames 帧稳定才入候选）";
    } else {
        ctx.temporal.note = "temporal: 单帧/短序列模式 ⇒ single_frame_policy=veto 全部按"
                            " temporal_unstable 处理";
    }
    return mylib::result<void>::success();
}

std::size_t PerStreamStateStore::stream_count() const noexcept {
    try {
        std::lock_guard<std::mutex> guard(map_mutex_);
        return slots_.size();
    } catch (...) {
        return 0;
    }
}

std::vector<std::string> PerStreamStateStore::stream_ids() const {
    std::lock_guard<std::mutex> guard(map_mutex_);
    std::vector<std::string> out;
    out.reserve(slots_.size());
    for (const auto& [key, _] : slots_) out.push_back(key);  // std::map 已按键升序
    return out;
}

mylib::result<TemporalCounters> PerStreamStateStore::stream_counters(
    std::string_view stream_id) const {
    std::shared_ptr<StreamSlot> slot = find(stream_id);
    if (slot == nullptr) {
        return mylib::result<TemporalCounters>::success(TemporalCounters{});  // 未创建 ⇒ 全零
    }
    if (!slot->mutex.try_lock()) {
        return mylib::result<TemporalCounters>::failure(mylib::error_code::unavailable,
                                                       busy_msg(stream_id));
    }
    const TemporalCounters c = copy_counters(*slot);
    slot->mutex.unlock();
    return mylib::result<TemporalCounters>::success(c);
}

mylib::result<TemporalCounters> PerStreamStateStore::total_counters() const {
    TemporalCounters total{};
    {
        std::lock_guard<std::mutex> guard(map_mutex_);
        total.streams_created = streams_created_;
        total.streams_destroyed = streams_destroyed_;
        for (const auto& [key, slot] : slots_) {
            if (!slot->mutex.try_lock()) {
                return mylib::result<TemporalCounters>::failure(
                    mylib::error_code::unavailable,
                    busy_msg(key) + "（total_counters 汇总时命中）");
            }
            const TemporalCounters c = copy_counters(*slot);
            slot->mutex.unlock();
            // 逐字段合计（max_tracks_active 取各流最大值）
            total.frames_advanced += c.frames_advanced;
            total.observations += c.observations;
            total.tracks_created += c.tracks_created;
            total.tracks_matched += c.tracks_matched;
            total.tracks_evicted += c.tracks_evicted;
            total.tracks_cleared_on_discontinuity += c.tracks_cleared_on_discontinuity;
            total.tracks_active += c.tracks_active;
            total.max_tracks_active = std::max(total.max_tracks_active,
                                               c.max_tracks_active);
            total.temporal_unstable += c.temporal_unstable;
            total.exempted_single_frame += c.exempted_single_frame;
            total.out_of_order_frames += c.out_of_order_frames;
            total.dropped_frames += c.dropped_frames;
            total.drop_events += c.drop_events;
            total.enter_conflicts += c.enter_conflicts;
            total.resets += c.resets;
        }
    }
    return mylib::result<TemporalCounters>::success(total);
}

mylib::result<TemporalStreamSnapshot> PerStreamStateStore::snapshot(
    std::string_view stream_id) const {
    std::shared_ptr<StreamSlot> slot = find(stream_id);
    if (slot == nullptr) {
        return mylib::result<TemporalStreamSnapshot>::failure(
            mylib::error_code::invalid_argument,
            bad_stream_key("stream 未创建（先 create/reset 再快照）", stream_id));
    }
    if (!slot->mutex.try_lock()) {
        return mylib::result<TemporalStreamSnapshot>::failure(
            mylib::error_code::unavailable, busy_msg(stream_id));
    }
    TemporalStreamSnapshot snap;
    snap.stream_id = slot->id;
    snap.sequence_length = slot->sequence_length;
    snap.last_frame_index = slot->last_frame_index;
    snap.single_frame_mode = is_single_frame_mode(slot->sequence_length,
                                                  slot->window_frames);
    snap.next_track_id = slot->next_track_id;
    snap.tracks.reserve(slot->tracks.size());
    for (const TrackState& tr : slot->tracks) {
        TemporalTrackSnapshot t;
        t.track_id = tr.track_id;
        t.class_id = tr.class_id;
        t.frames_seen = tr.frames_seen;
        t.last_seen_frame = tr.last_seen_frame;
        t.bbox = tr.bbox;
        t.kp = tr.kp;
        snap.tracks.push_back(t);
    }
    snap.counters = copy_counters(*slot);
    slot->mutex.unlock();
    return mylib::result<TemporalStreamSnapshot>::success(std::move(snap));
}

}  // namespace AI::neural_network::v3::run::processors
