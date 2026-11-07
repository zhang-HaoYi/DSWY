// async_parallel_engine.cpp - 多帧在途异步推理引擎实现（保序交付 / 满队列丢最旧）
//
// 实现要点：
// - 派发线程只做「取帧 → 投池」，不等结果；结果由池任务写回 slot。
// - 交付按 seq 单调：done 帧先落在 in_flight_ 里，release_locked_() 从
//   next_deliver_seq_ 起按序搬进 delivery_，被丢弃的 seq 直接越过。
// - 满队列丢最旧：在途（in_flight_）达到 max_inflight 时，丢 pending_ 队首；
//   若 pending_ 为空（在途帧全部已进入引擎、不可取消），则丢本次提交。
// - **错峰派发**：派发间隔下限 = 滚动估计的单帧服务时长 / max_inflight（service/N），
//   只推后派发时刻、不动准入/交付/统计；机制与 bootstrap 见 dispatcher_loop() 注释。
// - 池复用：绝不 init()；池未就绪时在派发线程内联执行。

#include "AI/neural_network/inference/async_parallel_engine.h"

#include <exception>
#include <string>
#include <utility>

#include "runtime/thread_pool.hpp"
#include "message/print.hpp"

namespace AI::neural_network {
namespace inference {

namespace {
using Clock = std::chrono::steady_clock;

// bootstrap 先验：首帧完成前（服务估计未知）把单帧服务时长猜成 450ms——
// 即 V2 ParallelInferenceEngine 的实测典型单帧服务时长（诊断轮基线负载同款）。
// 它只在「真实服务时长 > 先验」时才会推迟派发（慢服务下把 2/3 号帧与首帧的起跑
// 错开，避免三车道相位被首轮准入钉死）；首帧一旦完成就被真实滚动估计取代——
// 快服务（如测试 mock 服务≈0ms）下首帧完成通知先于先验 deadline 到达，唤醒后按
// 新估计重算 deadline ⇒ 先验不产生任何固定延迟，用例不会被拖慢/拖挂。
constexpr float kBootstrapServiceMs = 450.0f;
} // namespace

AsyncParallelEngine::AsyncParallelEngine(std::unique_ptr<IInferenceEngine> engine,
                                         Options opts)
    : engine_(std::move(engine)), opts_(opts)
{
    // 0 视为 1：上限为 0 会让任何提交都进不了队列
    if (opts_.max_inflight == 0) opts_.max_inflight = 1;

    if (!engine_) {
        print(MES::_war, "<AsyncParallelEngine> 接管的引擎为空，所有操作空转");
        return;
    }

    // 引擎内并发上限：由引擎自报能力决定（V1 串行引擎报 false ⇒ 压到 1，
    // 其 TensorRouter 裸 map 无锁，并发 predict 会互踩）。本类不替引擎做并行。
    concurrency_limit_ = engine_->supports_concurrent_predict() ? opts_.max_inflight : 1;

    // 执行载体：引擎声明需要非池驱动线程时（V2 ParallelInferenceEngine）改用专用帧线程。
    // 原因见 async_parallel_engine.h 的线程模型段：帧内 inter-op 在驱动线程上
    // 「提交池任务 + 阻塞等待」，若驱动线程本身是池任务会触发 in_pool_task 死锁防护。
    dedicated_driver_ = engine_->supports_concurrent_predict() &&
                        engine_->requires_dedicated_driver_thread();
    if (dedicated_driver_) {
        print(MES::_inf,
              "<AsyncParallelEngine> 引擎要求非池驱动线程：改用专用帧线程执行 predict"
              "（帧内 inter-op 需在非池线程上提交并等待）");
    }

    running_.store(true, std::memory_order_release);
    dispatcher_ = std::thread([this]() { dispatcher_loop(); });
}

AsyncParallelEngine::~AsyncParallelEngine() {
    stop();
}

// ==============================================================================
// 提交
// ==============================================================================

size_t AsyncParallelEngine::submit(Tensor input, uint64_t frame_id) {
    std::unique_lock lock(mutex_);
    ++stat_submitted_;

    // 引擎无效或已 stop：不入队、返回 0（语义同 AsyncInferenceEngine——调用方勿再压配对帧）
    if (!engine_ || stop_.load(std::memory_order_acquire)) return 0;

    size_t dropped = 0;
    if (in_flight_.size() >= opts_.max_inflight) {
        if (!pending_.empty()) {
            // 满队列丢最旧：丢弃 pending_ 队首（最旧的「尚未进入引擎」的帧）
            auto victim = pending_.front();
            pending_.pop_front();
            victim->st = frame_slot::state::dropped;
            in_flight_.erase(victim->seq);
            dropped_seq_.insert(victim->seq);
            ++stat_dropped_;
            dropped = 1;
        } else {
            // 在途帧已全部进入引擎（无法取消）：丢弃本次提交
            ++stat_dropped_;
            return 1;
        }
    }

    auto slot = std::make_shared<frame_slot>();
    slot->seq = next_seq_++;
    slot->frame_id = frame_id;
    slot->input = std::move(input);
    slot->submit_tp = std::chrono::steady_clock::now();
    slot->st = frame_slot::state::pending;
    in_flight_.emplace(slot->seq, slot);
    pending_.push_back(slot);
    ++stat_accepted_;
    if (in_flight_.size() > stat_peak_in_flight_) {
        stat_peak_in_flight_ = in_flight_.size();
    }

    // 刚被丢弃的 seq 可能正好是下一个应交出的序号：立即推进交付序列（不会死等）
    release_locked_();

    lock.unlock();
    dispatch_cv_.notify_one();
    return dropped;
}

// ==============================================================================
// 派发线程
// ==============================================================================

std::chrono::milliseconds AsyncParallelEngine::dispatch_interval_locked_() const {
    // 错峰间隔下限 = 滚动估计的单帧服务时长 / max_inflight（service/N）：
    // 让多槽同时空出/首轮准入的派发按 service/N 错峰起跑 ⇒ 完成在时间轴上均匀铺开，
    // 而不是三车道同起同落聚成「连发 + 长空窗」。
    const float est = (service_est_ms_ < 0.f) ? kBootstrapServiceMs : service_est_ms_;
    const size_t n = opts_.max_inflight ? opts_.max_inflight : 1;
    const float ms = est / static_cast<float>(n);
    return std::chrono::milliseconds(ms <= 0.f ? 0 : static_cast<long long>(ms));
}

void AsyncParallelEngine::dispatcher_loop() {
    while (true) {
        std::shared_ptr<frame_slot> slot;
        {
            std::unique_lock lock(mutex_);
            // 错峰等待（事件驱动，无 sleep 轮询/忙等）：
            // ① 无可派帧或无空槽：普通谓词等待，由「新帧提交 / 帧完成（槽空出）/ stop」
            //    的 dispatch_cv_ 通知唤醒；
            // ② 有可派帧与空槽但距上次派发未达错峰间隔：wait_until 到 deadline——期间
            //    同样只被上述事件唤醒（无事件时不醒），每次唤醒都在本循环用**最新**
            //    估计重算 deadline：首帧完成后估计就绪（快服务下远早于先验 deadline），
            //    deadline 随之缩短 ⇒ bootstrap 先验立即失效、不会拖慢快服务；
            // ③ 到达/超过 deadline ⇒ 派发。稳态下槽空出节奏 ≥ 间隔时（deadline 已过）
            //    走到这里即立即补位，不人为制造延迟。
            while (true) {
                if (stop_.load(std::memory_order_acquire)) break;
                if (pending_.empty() || executing_ >= concurrency_limit_) {
                    dispatch_cv_.wait(lock, [this]() {
                        return stop_.load(std::memory_order_acquire)
                            || (!pending_.empty() && executing_ < concurrency_limit_);
                    });
                    continue;
                }
                const auto deadline = last_dispatch_tp_ + dispatch_interval_locked_();
                if (Clock::now() >= deadline) break;  // 错峰间隔已满足：可派
                dispatch_cv_.wait_until(lock, deadline);  // 未到间隔：到点或被事件唤醒后重算
            }
            if (stop_.load(std::memory_order_acquire)) break;

            slot = pending_.front();
            pending_.pop_front();
            slot->st = frame_slot::state::executing;
            slot->dispatch_tp = Clock::now();   // 服务估计起点（派发→完成的墙钟时长）
            last_dispatch_tp_ = slot->dispatch_tp;  // 错峰间隔基准
            ++executing_;
            if (executing_ > stat_peak_concurrent_) stat_peak_concurrent_ = executing_;
        }

        // 复用进程内既有线程池：**绝不** init（重复 init 抛异常；core_threads==0 会降级为 1）。
        // 池尚未初始化时退化为在派发线程内联执行——不改变并发上限。
        if (dedicated_driver_) {
            // 专用帧线程（V2）：帧内 inter-op 需要在非池线程上提交池任务并等待。
            // 线程生命期由 live_driver_threads_ 跟踪，stop()/析构等待其归零。
            {
                std::lock_guard<std::mutex> reg(thread_reg_m_);
                ++live_driver_threads_;
            }
            bool spawned = false;
            try {
                std::thread([this, slot]() {
                    execute_frame_(slot);
                    {
                        std::lock_guard<std::mutex> reg(thread_reg_m_);
                        --live_driver_threads_;
                    }
                    thread_exit_cv_.notify_all();
                }).detach();
                spawned = true;
            } catch (...) {
                // 线程创建失败：回滚计数后内联兜底，不丢帧
                std::lock_guard<std::mutex> reg(thread_reg_m_);
                --live_driver_threads_;
            }
            if (spawned) continue;
            execute_frame_(slot);
            continue;
        }

        auto& pool = runtime::get_pool();
        if (pool.is_initialized()) {
            try {
                pool.submit_lightweight([this, slot]() { execute_frame_(slot); });
                continue;
            } catch (...) {
                // 池拒绝（极端情形，如线程创建失败）：落到下方内联执行，保证不丢帧
            }
        }
        execute_frame_(slot);
    }

    running_.store(false, std::memory_order_release);
}

// ==============================================================================
// 池任务体
// ==============================================================================

void AsyncParallelEngine::execute_frame_(const std::shared_ptr<frame_slot>& slot) {
    InferenceResult result;
    try {
        auto pred = engine_->predict(slot->input);
        if (pred.ok()) {
            result = std::move(pred.value());
        } else {
            result.ok = false;
            result.error = pred.message();
        }
    } catch (const std::exception& ex) {
        // 异常转失败结果：单帧失败不得影响后续帧的次序，也不得让池线程 terminate
        result.ok = false;
        result.error = std::string("predict 抛出异常: ") + ex.what();
        print(MES::_war, "<AsyncParallelEngine> predict 异常转失败结果: {}", result.error);
    } catch (...) {
        result.ok = false;
        result.error = "predict 抛出未知异常";
        print(MES::_war, "<AsyncParallelEngine> predict 未知异常转失败结果");
    }

    {
        std::lock_guard lock(mutex_);
        // 收尾记账必须在所有退出路径上发生：否则 stop() 等 executing_==0 会永久挂住
        if (executing_ > 0) --executing_;
        // 滚动服务估计：本帧「派发→完成」的墙钟时长就是它的实际服务时长（含池排队/
        // 帧线程启动开销，正是决定完成间隔的部分）。EMA 半衰平滑单帧抖动；首帧完成
        // 时直接取样（估计由未知变就绪，错峰间隔随即从 bootstrap 先验切到 service/N）。
        const float sample_ms = std::chrono::duration<float, std::milli>(
            Clock::now() - slot->dispatch_tp).count();
        service_est_ms_ = (service_est_ms_ < 0.f)
                              ? sample_ms
                              : 0.5f * service_est_ms_ + 0.5f * sample_ms;
        slot->result = std::move(result);
        slot->st = frame_slot::state::done;
        ++stat_completed_;
        if (!slot->result.ok) ++stat_failed_;
        stat_last_elapsed_ms_ = slot->result.elapsed_ms;
        release_locked_();
    }

    dispatch_cv_.notify_one();  // 槽位空出：派发线程可继续
    drain_cv_.notify_all();     // stop() 等待在飞任务收尾
}

// ==============================================================================
// 按序交付
// ==============================================================================

void AsyncParallelEngine::release_locked_() {
    bool released_any = false;
    while (true) {
        // 1) 被丢弃的 seq：交付序列直接越过（不产生结果，也不阻塞后续帧）
        if (dropped_seq_.erase(next_deliver_seq_) > 0) {
            ++next_deliver_seq_;
            continue;
        }
        // 2) 该 seq 尚未接受或已交付：没得推进
        auto it = in_flight_.find(next_deliver_seq_);
        if (it == in_flight_.end()) break;
        // 3) 前序帧未完成：保序 ⇒ 后面的帧即使算完也必须等
        if (it->second->st != frame_slot::state::done) break;

        AsyncResult ar;
        ar.result = std::move(it->second->result);
        ar.frame_id = it->second->frame_id;
        ar.seq = it->second->seq;
        ar.submit_tp = it->second->submit_tp;

        // 投递队列也按 max_inflight 封顶：调用方久不取走时丢最旧的已交付结果
        //（按序丢最旧不破坏剩余结果的单调性）
        if (delivery_.size() >= opts_.max_inflight) {
            delivery_.pop_front();
            ++stat_dropped_output_;
        }
        delivery_.push_back(std::move(ar));
        in_flight_.erase(it);
        ++next_deliver_seq_;
        released_any = true;
    }

    if (released_any) result_cv_.notify_all();
}

// ==============================================================================
// 取结果
// ==============================================================================

std::optional<AsyncParallelEngine::AsyncResult>
AsyncParallelEngine::take_locked_() {
    if (delivery_.empty()) return std::nullopt;
    AsyncResult ar = std::move(delivery_.front());
    delivery_.pop_front();
    ++stat_delivered_;
    return ar;
}

std::optional<AsyncParallelEngine::AsyncResult>
AsyncParallelEngine::try_take_result() {
    std::lock_guard lock(mutex_);
    return take_locked_();
}

std::optional<AsyncParallelEngine::AsyncResult>
AsyncParallelEngine::wait_take_result(std::chrono::milliseconds timeout) {
    std::unique_lock lock(mutex_);
    result_cv_.wait_for(lock, timeout, [this]() {
        return !delivery_.empty() || stop_.load(std::memory_order_acquire);
    });
    return take_locked_();
}

// ==============================================================================
// 统计与停止
// ==============================================================================

AsyncParallelEngine::Stats AsyncParallelEngine::stats() const {
    std::lock_guard lock(mutex_);
    Stats s;
    s.submitted = stat_submitted_;
    s.accepted = stat_accepted_;
    s.dropped = stat_dropped_;
    s.completed = stat_completed_;
    s.failed = stat_failed_;
    s.delivered = stat_delivered_;
    s.dropped_output = stat_dropped_output_;
    s.in_flight = in_flight_.size();
    s.peak_in_flight = stat_peak_in_flight_;
    s.max_inflight = opts_.max_inflight;
    s.peak_concurrent = stat_peak_concurrent_;
    s.last_elapsed_ms = stat_last_elapsed_ms_;
    return s;
}

void AsyncParallelEngine::stop() {
    stop_.store(true, std::memory_order_release);
    dispatch_cv_.notify_all();
    result_cv_.notify_all();
    if (dispatcher_.joinable()) dispatcher_.join();

    {
        std::unique_lock lock(mutex_);
        // 停止前已排队、尚未进入引擎的帧不再消费（语义同 AsyncInferenceEngine）。
        // 交付序列需越过它们，否则仍在飞的帧会永远等一个不会完成的前序序号。
        while (!pending_.empty()) {
            auto victim = pending_.front();
            pending_.pop_front();
            victim->st = frame_slot::state::dropped;
            in_flight_.erase(victim->seq);
            dropped_seq_.insert(victim->seq);
        }
        // 等待在飞池任务收尾：池任务持有 this，未收尾就析构是 UB
        drain_cv_.wait(lock, [this]() { return executing_ == 0; });
        release_locked_();
    }

    // 专用帧线程：execute_frame_ 的收尾记账早于线程真正退出（还要递减计数/通知），
    // 故必须再等它们全部退出——否则线程体仍持有 this 时对象已析构（UB）。
    {
        std::unique_lock<std::mutex> reg(thread_reg_m_);
        thread_exit_cv_.wait(reg, [this]() { return live_driver_threads_ == 0; });
    }

    running_.store(false, std::memory_order_release);
}

} // namespace inference
} // namespace AI::neural_network
