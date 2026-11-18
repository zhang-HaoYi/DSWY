// stream_state.h - V3 T6 第二阶段：per-stream 时序状态存储与并发契约的实现类
//
// 语义真源（逐条对齐，不得自创阈值）：
//   E:\...\python\除草机-框选-关键点模型\src\temporal.py（TemporalTracker / _find_match /
//     single_frame_mode / TEMPORAL_EXEMPTION_SINGLE_FRAME）
//   同工程 src\postprocess.py 第 6 步（tree 记录回填 + 第 7 步 floor）
//   同工程 docs\阈值表.md §1 的 temporal / priority 段
//   同工程 docs\控制接口文档.md §3.2（temporal_frames_seen / temporal_exemptions）、
//     §3.4（priority 定档与单帧 floor 方向）、§4（temporal_unstable 定义）、§6 第 6 条
//
// 与 Python 一致的部分（语义唯一依据）：
//   - 只有草种候选记录（is_target=true，即结构上有 keypoint 通道的类）进入时序统计；
//     作物证据记录（is_target=false）恒不参与（temporal_frames_seen 保持 0、豁免恒空）；
//   - 关联三条件：同类别 + 框 IoU >= assoc_iou_min + 关键点距离 <= 
//     max(assoc_tol_px_min, assoc_tol_ratio × **本帧记录**检测框短边)；
//   - frames_seen >= window_frames 才算通过；否则 veto temporal_unstable；
//   - 单帧/短序列模式 = 序列总帧数 < window_frames：
//       exempt ⇒ frames_seen=1 + temporal_exemptions=[temporal_single_frame_exempt]
//                + 不 veto + priority 抬到 floor（**由第 7 步读豁免标记施加**）；
//       veto   ⇒ 全部按 temporal_unstable 处理；
//       error  ⇒ 确定性失败 V3P1012（拒绝在无法满足时序要求时给出候选）；
//   - priority 方向：越小越危险 ⇒ floor 是「不得更危险」的下限（max(priority, floor)）。
//
// 第二阶段新增的确定性与工程契约（Python 未定义，本实现写死并记进手册 §9）：
//   - **有序推进**：store 记每 stream 的 last_frame_index；只有 frame_index 严格递增的帧
//     才推进轨迹（乱序 ⇒ V3P1011 + out_of_order_frames，状态不变）；
//   - **丢帧**：frame_index 跳号 > 1 ⇒ dropped_frames += (跳号 − 1)、drop_events += 1，
//     轨迹连续性**中断**（既有轨迹全部清空并计入 tracks_cleared_on_discontinuity），
//     本帧观测一律从 frames_seen = 1 起算；
//   - **关联贪心**：候选配对按 (距离升序, raw_index 升序, track_id 升序) 全序排序后贪心
//     取用，**不依赖容器迭代顺序、不依赖浮点并列的未定义顺序**
//     （Python 是「逐观测取最近未用轨迹」，两者在唯一最近匹配时等价；差异见手册 §9）；
//   - **轨迹淘汰**：严格连续语义 —— 每帧末淘汰「本帧没被匹配到」的轨迹（计入
//     tracks_evicted），因此活跃轨迹数不超过本帧观测数（内存有界，用例断言）；
//   - **同 stream 不可并发进入**：per-stream 互斥 + try_lock；冲突 ⇒ V3P1010（不阻塞、
//     不死锁）+ enter_conflicts 计数；不同 stream 可并行。
//
// 状态归属：由调用方（Session / 用例）持有 PerStreamStateStore 实例并显式传入
// ProcessorContext::store；**不做全局单例、不做线程局部、不进算子缓存**。

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "AI/neural_network/v3/run/processors/postprocess_config.h"
#include "AI/neural_network/v3/run/processors/processor.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3::run::processors {

// 关键点关联的距离门限（逐字对齐 Python temporal.assoc_tolerance_px）：
//   max(assoc_tol_px_min, assoc_tol_ratio × 框短边)，短边 = min(|x2-x1|, |y2-y1|)（钳到 >= 0）
double temporal_assoc_tolerance_px(const std::array<double, 4>& bbox,
                                   const TemporalConfig& cfg) noexcept;

// ── 内部状态槽（定义在 stream_state.cpp；StreamLease 只持有 shared_ptr 以保生命周期） ──
struct StreamSlot;

// 某 stream 的**独占进入凭证**（RAII）。
// 持有期间该 stream 的 advance / try_lease / snapshot / stream_counters 一律确定性 busy
// （V3P1010）—— 这正是「有状态处理器同一 stream 不可并发进入」的强制执行点。
// 用途：①调用方（Session）在需要「本帧独占该 stream」时显式持有；
//       ②用例用它**确定性**地观察 busy 拒绝（无需靠线程调度赌时间窗）。
class StreamLease {
public:
    StreamLease() = default;
    StreamLease(StreamLease&& other) noexcept;
    StreamLease& operator=(StreamLease&& other) noexcept;
    StreamLease(const StreamLease&) = delete;
    StreamLease& operator=(const StreamLease&) = delete;
    ~StreamLease();

    bool owns() const noexcept { return slot_ != nullptr; }
    // 主动释放（幂等）；析构时未释放也会释放
    void release() noexcept;

private:
    friend class PerStreamStateStore;
    explicit StreamLease(std::shared_ptr<StreamSlot> slot) noexcept
        : slot_(std::move(slot)) {}
    // 调用方（PerStreamStateStore）已在别的线程拿不到该锁的前提下完成 try_lock
    std::shared_ptr<StreamSlot> slot_;
};

// ── 实现类：per-stream 状态存储 ────────────────────────────────────────────
class PerStreamStateStore final : public StreamStateStore {
public:
    PerStreamStateStore() = default;
    ~PerStreamStateStore() override;

    PerStreamStateStore(const PerStreamStateStore&) = delete;
    PerStreamStateStore& operator=(const PerStreamStateStore&) = delete;

    // 基类的便利重载 advance(帧上下文)：stream 键取自 ctx.stream_id
    using StreamStateStore::advance;

    mylib::result<void> create(std::string_view stream_id,
                               std::int64_t sequence_length = -1) override;
    mylib::result<void> reset(std::string_view stream_id) override;
    mylib::result<void> destroy(std::string_view stream_id) override;
    void clear_all() override;
    mylib::result<void> advance(std::string_view stream_id,
                               ProcessorContext& ctx) override;

    std::size_t stream_count() const noexcept override;
    std::vector<std::string> stream_ids() const override;
    mylib::result<TemporalCounters> stream_counters(
        std::string_view stream_id) const override;
    mylib::result<TemporalCounters> total_counters() const override;
    mylib::result<TemporalStreamSnapshot> snapshot(
        std::string_view stream_id) const override;

    // 尝试独占进入某 stream（与 advance 用同一把 per-stream 互斥）：
    //   成功 ⇒ 返回凭证，持有期间同 stream 的 advance 一律 V3P1010；
    //   已被占用 ⇒ V3P1010 + enter_conflicts + 1（不阻塞）。
    // 未创建的 id 隐式创建（sequence_length = -1，单帧序列口径）。
    mylib::result<StreamLease> try_lease(std::string_view stream_id);

private:
    // 取/建槽位（map_mutex_ 保护）
    std::shared_ptr<StreamSlot> find_or_create(std::string_view stream_id,
                                               std::int64_t sequence_length);
    std::shared_ptr<StreamSlot> find(std::string_view stream_id) const;

    mutable std::mutex map_mutex_;
    std::map<std::string, std::shared_ptr<StreamSlot>> slots_;
    std::int64_t streams_created_ = 0;
    std::int64_t streams_destroyed_ = 0;
};

}  // namespace AI::neural_network::v3::run::processors
