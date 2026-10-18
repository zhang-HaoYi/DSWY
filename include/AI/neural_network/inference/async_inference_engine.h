// async_inference_engine.h - 异步推理引擎（单 worker + 有界输入队列）
//
// 功能：
// - 接管已构建完成的 InferenceEngine（build_dag / load / set_device /
//   set_postprocess_config 均已在外部完成），专用工作线程串行执行 predict，
//   与调用方线程（采集 / letterbox / 绘制显示）天然重叠。
// - 输入侧有界 FIFO（默认深度 2，队满丢最旧 DropOldest）：吸收推理耗时抖动，
//   避免单槽覆盖式「撞上忙帧就整帧跳过」的严重跳帧；吞吐硬不足时仍会丢帧
//   （推理吞吐 < 采集帧率的持续过载下无解，属预期语义）。
// - 结果侧单槽最新覆盖：显示端永远拿最新完成结果，中间结果不必逐张送达。
//
// 设计约束：
// - 同一时刻仅 worker 线程触碰引擎本体（predict 串行独占）——TensorRouter
//   裸 map 无锁，双线程并发 predict 必互踩；本类即该约束的应用层封装。
// - GL 后端：上下文线程亲和。Options::gl_make_current_on_worker 默认 true，
//   worker 线程启动时调用 compute_context::make_current_on_thread() 切绑；
//   DX12 无亲和约束，该调用为 no-op true。
// - 引擎其余配置接口（build/load/set_device 等）须在构造前用完，运行期冻结；
//   后处理配置经 update_postprocess_config 帧间热更新（最多晚一帧生效）。
// - 禁止拷贝/移动；析构自动 stop+join。

#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include "AI/neural_network/inference/inference_engine.h"
#include "AI/neural_network/core/tensor.h"

namespace AI::neural_network::inference {

// 异步推理引擎
class AsyncInferenceEngine {
public:
    // 溢出策略（v1 仅 DropOldest；Block 预留）
    enum class overflow_policy {
        drop_oldest   ///< 队满丢最旧（默认；实时语义：保最新 N 帧）
        // block,     // 队满阻塞 submit（预留；相机层仍覆盖式，端到端不丢帧做不到）
    };

    struct Options {
        size_t input_queue_depth = 2;   ///< 输入队列深度（0 视为 1）；2 ≈ 吸收一帧抖动
        overflow_policy overflow = overflow_policy::drop_oldest;
        bool gl_make_current_on_worker = true;  ///< worker 启动时切绑 GL 上下文（CPU 推理无影响）
    };

    // 带帧身份的推理结果：frame_id 与 submit 时调用方传入的 id 一一对应，
    // 供调用方按 id 对齐本地配对队列（跳过被结果槽覆盖丢弃的帧，根治永久错配）。
    // 不改公共 InferenceResult（避免影响 InferenceEngine 直接使用方）。
    struct AsyncResult {
        InferenceResult result;   ///< 原始推理结果（ok/error/detections 等）
        uint64_t frame_id = 0;    ///< 对应 submit 时传入的帧 id
    };

    // 统计（原子计数，任意线程可读）
    struct Stats {
        uint64_t submitted = 0;        ///< submit 调用次数
        uint64_t accepted = 0;         ///< 实际入队帧数
        uint64_t dropped_input = 0;    ///< 队满被丢弃的输入帧数
        uint64_t completed = 0;        ///< worker 完成的 predict 次数（含失败）
        uint64_t dropped_output = 0;   ///< 结果槽被覆盖未取走的结果数
        uint64_t take_result = 0;      ///< try/wait_take_result 成功取走结果数
        float last_elapsed_ms = 0.0f;  ///< 最近一次 predict 引擎耗时（worker 写）
    };

    // 接管已配置完成的引擎（所有权移交；空指针视为无效对象，所有操作安全空转）
    explicit AsyncInferenceEngine(std::unique_ptr<InferenceEngine> engine,
                                  Options opts = {});
    ~AsyncInferenceEngine();

    AsyncInferenceEngine(const AsyncInferenceEngine&) = delete;
    AsyncInferenceEngine& operator=(const AsyncInferenceEngine&) = delete;
    AsyncInferenceEngine(AsyncInferenceEngine&&) = delete;
    AsyncInferenceEngine& operator=(AsyncInferenceEngine&&) = delete;

    // 提交一帧输入（移动语义）。队满按 overflow 策略处理（DropOldest 丢最旧）。
    // 任意线程可调用；不阻塞（DropOldest 下）。
    // frame_id：调用方分配的帧身份（自增计数即可），随结果原样带回，用于按 id
    // 对齐本地配对队列；缺省 0 仅兼容不需要身份对齐的旧调用形态。
    // 返回本次因队满被丢弃的帧数（0 或 ≥1），供调用方同步丢弃配对的原始帧。
    // 语义：引擎无效（空接管）或已 stop 时，输入**不入队**且返回 0——
    // 调用方应先判 valid() && running() 再决定是否压入本地配对帧，避免 pending
    // 无限累积（未入队的帧永不会有结果返回）。
    size_t submit(Tensor input, uint64_t frame_id = 0);

    // 取最新完成结果（含 frame_id）；自上次 take 以来无新结果则 nullopt（非阻塞）。
    // 结果槽为最新覆盖：中间结果被覆盖时其 frame_id 永不返回，调用方按 id
    // 跳过本地队列中 id 更小的配对帧即可。
    std::optional<AsyncResult> try_take_result();

    // 阻塞等待新结果（timeout 唤醒时无结果返回 nullopt）。
    std::optional<AsyncResult> wait_take_result(std::chrono::milliseconds timeout);

    // 帧间热更新后处理配置（置信度/NMS 阈值等）。加锁写 pending，
    // worker 每帧 predict 前快照应用——引擎方法仍仅 worker 线程调用。
    void update_postprocess_config(const PostProcessConfig& config);

    // 统计快照（last_elapsed_ms 为 relaxed 读，允许轻微陈旧）
    Stats stats() const;

    // 停止 worker（幂等）；析构自动调用。停止前已入队的帧不再消费。
    void stop();

    // worker 是否仍在运行
    bool running() const { return running_.load(std::memory_order_acquire); }

    // 引擎是否有效（构造时接管非空）
    bool valid() const { return engine_ != nullptr; }

private:
    void worker_loop();

    // 输入队列元素：张量与帧身份成对入队，worker 弹出时带回 id
    struct InputItem {
        Tensor input;
        uint64_t frame_id = 0;
    };

    std::unique_ptr<InferenceEngine> engine_;  ///< 仅 worker 线程触碰（stop/join 后析构）
    Options opts_;

    // 输入队列（mutex 保护；worker 弹出，调用方 push）
    mutable std::mutex input_mutex_;
    std::condition_variable input_cv_;
    std::deque<InputItem> input_queue_;

    // 结果槽（mutex 保护；worker 写覆盖，调用方 take；带 frame_id）
    mutable std::mutex result_mutex_;
    std::condition_variable result_cv_;
    std::optional<AsyncResult> result_slot_;
    bool has_new_result_ = false;  ///< 自上次 take 以来是否有未取新结果

    // 后处理配置热更新（pending 由调用方写，worker 帧前应用）
    mutable std::mutex config_mutex_;
    std::optional<PostProcessConfig> pending_config_;

    std::atomic<bool> stop_{false};
    std::atomic<bool> running_{false};
    std::thread worker_;

    // 统计原子
    std::atomic<uint64_t> stat_submitted_{0};
    std::atomic<uint64_t> stat_accepted_{0};
    std::atomic<uint64_t> stat_dropped_input_{0};
    std::atomic<uint64_t> stat_completed_{0};
    std::atomic<uint64_t> stat_dropped_output_{0};
    std::atomic<uint64_t> stat_take_result_{0};
    std::atomic<float> stat_last_elapsed_ms_{0.0f};
};

} // namespace AI::neural_network::inference
