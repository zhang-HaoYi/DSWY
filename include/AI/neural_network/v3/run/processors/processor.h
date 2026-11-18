// processor.h - V3 T6 后处理处理器契约 / 执行上下文 / 处理器链解析
//
// 方案 §6 T6 / §4 决策「状态后处理」：
// - 处理器是**注册表契约**（registry::ProcessorDesc），新增处理器不需要改执行器/管线代码（C6）；
// - 处理器链由 IR `Task.post_processor` 声明（include/AI/neural_network/v3/ir/ir.h:84），
//   解析时按 stage 升序定序（同 stage 按 key 字典序），**运行期不排序、不决策**；
// - 无状态处理器（stage 1-5/7）可并行；有状态处理器（stage 6 时序）按 stream 隔离、
//   同一 stream 不可并发进入、显式 reset/advance。
//
// ★ T6 第二阶段已实现第 6 步时序（本文件冻结**契约**，实现在 stream_state.h/.cpp）：
//   - StreamStateStore：per-stream 状态存储的抽象基类（create / reset / destroy / clear_all /
//     advance / 计数与快照查询）；状态**不进算子缓存、不做全局单例、不做线程局部**，
//     由调用方（Session / 用例）持有并显式传入 ProcessorContext::store；
//   - stream 键由调用方显式给定（ProcessorContext::stream_id），**不从线程 id 或全局推断**；
//   - 有状态处理器缺 store / 缺 stream 键 ⇒ 确定性错误（V3P1008 / V3P1009）；
//   - 同 stream 并发进入 ⇒ 确定性 busy（V3P1010，try_lock 不阻塞、无死锁）；
//   - 乱序帧 ⇒ 确定性拒绝推进（V3P1011）+ 计数；丢帧 ⇒ 计 dropped_frames / drop_events
//     且轨迹连续性中断（连续计数重置 1）。
//
// 错误码（确定性前缀 V3P）：
//   V3P1002 处理器链解析失败（空 spec / 未登记 key / stage 非法 / 入口缺失 / 重复 key）
//   V3P1006 记录不变量被破坏（作物记录带关键点 / vision_pass 与 veto 冲突）
//   V3P1008 有状态处理器缺少必需上下文（store / config / frame 为空）
//   V3P1009 stream 键非法（空 id / sequence_length 非法 / stream 未创建却要快照）
//   V3P1010 stream 正被别的线程推进（同 stream 并发进入被检测到，确定性 busy 拒绝）
//   V3P1011 乱序帧（frame_index <= last_frame_index）确定性拒绝推进
//   V3P1012 single_frame_policy=error 且序列无法满足时序窗口（拒绝给出候选）

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "AI/neural_network/v3/run/processors/decode.h"
#include "AI/neural_network/v3/run/processors/postprocess_config.h"
#include "AI/neural_network/v3/run/processors/postprocess_types.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3::run::processors {

// 前置声明：StreamStateStore 的 advance 形参只用到引用（定义见本文件后半）
struct ProcessorContext;

// ── 时序（第 6 步）计数合同（★ 字段名固定：T11 的 Session::stats() 直接消费） ──
// 全部是单调累加计数（除 tracks_active / max_tracks_active 是快照值）；
// reset(stream) 会把该 stream 的**全部**字段清零（含 enter_conflicts），
// create(stream, …) 等价「reset + 设定序列长度」。
struct TemporalCounters {
    std::int64_t frames_advanced = 0;   // 成功推进（有序）的帧数
    std::int64_t observations = 0;      // 送入时序的观测数（= 本帧草种候选记录数之和）
    std::int64_t tracks_created = 0;    // 新建轨迹数
    std::int64_t tracks_matched = 0;    // 关联命中次数（轨迹被延续的次数）
    std::int64_t tracks_evicted = 0;    // 帧末淘汰的轨迹数（严格连续语义）
    std::int64_t tracks_cleared_on_discontinuity = 0;  // 丢帧导致连续性中断而清空的轨迹数
    std::int64_t tracks_active = 0;         // 当前活跃轨迹数（快照值）
    std::int64_t max_tracks_active = 0;     // 活跃轨迹数的历史峰值（内存断言用）
    std::int64_t temporal_unstable = 0;     // 被 veto temporal_unstable 的观测数
    std::int64_t exempted_single_frame = 0; // 单帧豁免的观测数
    std::int64_t out_of_order_frames = 0;   // 被拒绝的乱序帧数（frame_index 未递增）
    std::int64_t dropped_frames = 0;        // 累计跳过的帧数 = Σ(frame_index 跳号 − 1)
    std::int64_t drop_events = 0;           // 丢帧事件次数（每个跳号事件 +1）
    std::int64_t enter_conflicts = 0;       // 同 stream 并发进入被检测到的次数（busy 拒绝）
    std::int64_t resets = 0;                // 该 stream 被 reset / 重新 create 的次数
    // 仅在 total_counters() 有意义（store 生命周期计数；stream 级恒 0）
    std::int64_t streams_created = 0;
    std::int64_t streams_destroyed = 0;
};

// 单条轨迹快照（调试/取证；按 track_id 升序，确定性）
struct TemporalTrackSnapshot {
    std::int64_t track_id = 0;
    std::int64_t class_id = 0;
    std::int64_t frames_seen = 0;       // 连续被看到的帧数（>= 1）
    std::int64_t last_seen_frame = -1;  // 最后一次成功关联的 frame_index
    std::array<double, 4> bbox{0.0, 0.0, 0.0, 0.0};
    std::optional<std::array<double, 2>> kp;
};

// 单个 stream 的状态快照（reset 后必须「无残留」：tracks 空、next_track_id=0、
// last_frame_index=-1、counters 全零 —— 用例逐项断言）
struct TemporalStreamSnapshot {
    std::string stream_id;
    std::int64_t sequence_length = -1;  // -1 = 调用方未声明 ⇒ 按单帧序列（1 帧）处理
    std::int64_t last_frame_index = -1; // -1 = 还没成功推进过任何帧
    bool single_frame_mode = true;      // sequence_length < window_frames
    std::int64_t next_track_id = 0;
    std::vector<TemporalTrackSnapshot> tracks;  // 按 track_id 升序
    TemporalCounters counters;
};

// 一帧的时序结果（管线诊断与用例断言用；计数逐帧复制到 diagnostics）
struct TemporalOutcome {
    bool participated = false;  // true = 本帧真的走了时序判定（第二阶段恒 true）
    bool single_frame_mode = false;
    std::string stream_id;
    std::int64_t frame_index = -1;
    std::int64_t observations = 0;         // 本帧观测数
    std::int64_t n_unstable = 0;           // 本帧被 veto temporal_unstable 的观测数
    std::int64_t n_exempted = 0;           // 本帧单帧豁免的观测数
    std::int64_t n_tracks_active = 0;      // 本帧结束后活跃轨迹数
    std::int64_t n_tracks_created = 0;     // 本帧新建轨迹数
    std::int64_t n_tracks_evicted = 0;     // 本帧末淘汰轨迹数
    std::string note;                      // 诊断文本
};

// ── StreamStateStore：per-stream 状态存储（抽象基类） ───────────────────────
// 方案 §4：「processor 注册 + per-stream 状态存储 + 显式 reset/advance；状态不得藏进
// 算子缓存；有状态处理器同一 stream 不可并发进入」。
// 实现类：PerStreamStateStore（include/AI/neural_network/v3/run/processors/stream_state.h）。
// 生命周期完全由调用方持有并显式驱动：
//   create(id, n)  声明/重开一个序列（等价 reset + 设定序列长度 n；-1 = 未声明）；
//   reset(id)      清空该 stream 的全部状态与计数（**无残留**，之后可从 frames_seen=1 起算）；
//   destroy(id)    删除该 stream（幂等）；
//   clear_all()    删除全部 stream（换场景 / 结案）；
//   advance(...)   推进一帧（stage 6 处理器入口调用）；乱序帧确定性拒绝。
// 并发契约：**同一 stream 不可并发进入**（实现用 per-stream 互斥 + try_lock，冲突时
// 返回确定性 V3P1010 busy，不阻塞、无死锁）；不同 stream 可并行。
class StreamStateStore {
public:
    virtual ~StreamStateStore() = default;

    // 声明/重开序列：sequence_length = 序列总帧数（对齐 Python begin_sequence），
    // -1 = 调用方未声明 ⇒ 单帧序列（1 帧）。single_frame_mode = n < window_frames。
    // （single_frame_policy=error 的确定性拒绝在 advance 发生：那里才有配置可读，
    //   V3P1012；create 只做生命周期。）
    virtual mylib::result<void> create(std::string_view stream_id,
                                       std::int64_t sequence_length = -1) = 0;
    // 清空某 stream 的全部状态与计数（换场景 / 重新开始时调用；未创建的 id 隐式创建空 stream）
    virtual mylib::result<void> reset(std::string_view stream_id) = 0;
    // 删除某 stream（幂等）
    virtual mylib::result<void> destroy(std::string_view stream_id) = 0;
    // 删除全部 stream
    virtual void clear_all() = 0;
    // 推进该 stream 的一帧：读写 ctx.records 的时序字段（stage 6 处理器调用；乱序 ⇒ V3P1011）
    virtual mylib::result<void> advance(std::string_view stream_id,
                                        ProcessorContext& ctx) = 0;

    // ── 观测接口（T11 Session::stats 用；全部确定性、可并发调用） ──
    virtual std::size_t stream_count() const noexcept = 0;
    virtual std::vector<std::string> stream_ids() const = 0;  // 升序
    // 该 stream 的当前计数；未创建 ⇒ 全零；正被别的线程推进 ⇒ V3P1010
    virtual mylib::result<TemporalCounters> stream_counters(
        std::string_view stream_id) const = 0;
    // 全部活跃流的逐字段合计（max_tracks_active 取各流最大值；含 streams_created/destroyed）
    virtual mylib::result<TemporalCounters> total_counters() const = 0;
    // 该 stream 的状态快照；未创建 ⇒ V3P1009；正被别的线程推进 ⇒ V3P1010
    virtual mylib::result<TemporalStreamSnapshot> snapshot(
        std::string_view stream_id) const = 0;

    // advance(帧上下文)：stream 键取自上下文（调用方已显式写入 ctx.stream_id）
    mylib::result<void> advance(ProcessorContext& ctx);
};

// ProcessorContext 必须在本头文件之前有完整定义（advance 形参用引用，先声明后定义）。
// 说明：registry.h 里以 `run::processors::ProcessorContext&` 作为 ProcessorFn 形参，
// 只用到引用 ⇒ 那里只需要前置声明。

// ── 处理器执行上下文（管线内唯一的可变数据通道） ───────────────────────────
struct ProcessorContext {
    const PostprocessConfig* config = nullptr;
    const HeadBinding* head = nullptr;
    const RawPrediction* raw = nullptr;
    const FrameMeta* frame = nullptr;

    // ★ 状态存储与 stream 键：由调用方（Session / 用例）显式持有并传入。
    //   有状态处理器（stateful=true）缺 store ⇒ V3P1008；stream 键为空 ⇒ V3P1009。
    //   状态**不**放这里之外的地方（不进算子缓存、不做全局单例、不做线程局部）。
    StreamStateStore* store = nullptr;
    std::string stream_id;

    // 第 1 步产出（NMS 后检测框，原图像素）
    std::vector<Detection> detections;
    // 第 2 步起累积的记录（顺序 = 检测框顺序，确定性）
    std::vector<Record> records;
    // 逐步诊断（键 → 值文本；std::map ⇒ 键有序，序列化确定）
    std::map<std::string, std::string> diagnostics;
    // 实际执行过的处理器 key 顺序（取证；C6 对照单测断言「零改动即被执行」）
    std::vector<std::string> trace;
    // 第 6 步结果
    TemporalOutcome temporal;
};

inline mylib::result<void> StreamStateStore::advance(ProcessorContext& ctx) {
    return advance(std::string_view(ctx.stream_id), ctx);
}

// ── 处理器链 ───────────────────────────────────────────────────────────────
struct ProcessorChainEntry {
    std::string key;
    int stage = 0;                                // 1..7
    bool stateful = false;                        // 有状态 = 按 stream 隔离（C6/§4）
    const registry::ProcessorDesc* desc = nullptr;  // 指向注册表节点（稳定，C12 无指针进快照）
};

struct ProcessorChain {
    std::string spec;  // 原始声明串（IR Task.post_processor）
    std::vector<ProcessorChainEntry> entries;  // 已按 stage 升序（同 stage 按 key 升序）
};

// 解析处理器链声明：逗号 / 分号 / 空白分隔的处理器 key 列表。
// 每个 key 必须在注册表中登记、stage ∈ [1,7]、有函数入口；重复 key ⇒ 失败。
// 返回顺序 = 执行顺序（stage 升序，同 stage 按 key 字典序）——**只在这里排序**。
mylib::result<ProcessorChain> resolve_processor_chain(const std::string& spec,
                                                      const registry::Registry& reg);

// 从 IR 任务声明解析：按任务名取 Task.post_processor 再解析（同一入口语义）。
mylib::result<ProcessorChain> resolve_task_processor_chain(const Ir& ir,
                                                           const std::string& task_name,
                                                           const registry::Registry& reg);

// 把 spec 拆成 key 列表（确定性地忽略空项；供诊断与用例使用）
std::vector<std::string> split_processor_spec(const std::string& spec);

}  // namespace AI::neural_network::v3::run::processors
