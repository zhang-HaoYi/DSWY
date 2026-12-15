// async_parallel_engine.cpp - 多帧在途异步推理引擎实现（保序交付 / 满队列丢最旧）
//
// 实现要点：
// - 派发线程只做「取帧 → 投池」，不等结果；结果由池任务写回 slot。
// - 交付按 seq 单调：done 帧先落在 in_flight_ 里，release_locked_() 从
//   next_deliver_seq_ 起按序搬进 delivery_，被丢弃的 seq 直接越过。
// - [T4] 两个取结果出口：try_take_result/wait_take_result 走保序通道（语义不变）；
//   try_take_latest() 直接交付在途表中 seq 最大且 done 的帧（不等前序慢帧），
//   被取走的 seq 记入 skipped_seq_，由 release_locked_ 与 dropped_seq_ 同型越过。
// - 满队列丢最旧：在途（in_flight_）达到 max_inflight 时，丢 pending_ 队首；
//   若 pending_ 为空（在途帧全部已进入引擎、不可取消），则丢本次提交。
// - **错峰派发**：派发间隔下限 = 滚动估计的单帧服务时长 / max_inflight（service/N），
//   只推后派发时刻、不动准入/交付/统计；机制与 bootstrap 见 dispatcher_loop() 注释。
// - 池复用：绝不 init()；池未就绪时在派发线程内联执行。

#include "AI/neural_network/inference/async_parallel_engine.h"

#include <exception>
#include <iterator>
#include <string>
#include <utility>

#include "runtime/thread_pool.hpp"
#include "message/print.hpp"
#include "AI/neural_network/data/letterbox.h"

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

    // 满队列丢最旧（准入判定与裸帧入口**共用**本函数，两者口径逐字相同）
    size_t dropped = admit_locked_();
    if (dropped == 1 && !admit_granted_) {
        // 在途帧已全部进入引擎（无法取消）：丢弃本次提交，不入队
        return 1;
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

size_t AsyncParallelEngine::submit_frame(const uint8_t* bgr, int width, int height,
                                         uint64_t frame_id) {
    std::unique_lock lock(mutex_);
    ++stat_submitted_;

    // 非法参数 / 引擎无效 / 已 stop：不入队、返回 0（与 submit 同语义）
    if (!engine_ || stop_.load(std::memory_order_acquire)) return 0;
    if (bgr == nullptr || width <= 0 || height <= 0) return 0;

    // 画布边长：从接管引擎的 postprocess_config 推导（要求方图且 >0），口径与
    // AsyncInferenceEngine::submit_frame 同源。刻意在**入队前**校验一次：口径非法时
    // 早退比「入队后每帧在执行侧失败」省一次像素拷贝，且与 V1 的拒绝语义一致。
    // 线程安全：本类从不调用 set_postprocess_config（引擎配置构造前冻结），无写者。
    // 注意此处持 mutex_ 读引擎配置：predict 在锁外执行、且配置冻结 ⇒ 不存在
    // 「持锁等引擎」的环（锁序仍只有 mutex_ 一把）。
    const auto& pcfg = engine_->postprocess_config();
    const size_t canvas = pcfg.input_h;
    if (canvas == 0 || pcfg.input_h != pcfg.input_w) {
        if (!canvas_guard_warned_) {
            print(MES::_war, "<AsyncParallelEngine> submit_frame 拒绝入队："
                  "postprocess_config 画布非方图或为 0（input_h={} input_w={}），"
                  "须先 set_postprocess_config 配置方图输入尺寸",
                  pcfg.input_h, pcfg.input_w);
            canvas_guard_warned_ = true;
        }
        return 0;
    }

    size_t dropped = admit_locked_();
    if (dropped == 1 && !admit_granted_) {
        return 1;   // 在途帧全部已进入引擎：丢弃本次提交（连像素拷贝都不做）
    }

    auto slot = std::make_shared<frame_slot>();
    slot->seq = next_seq_++;
    slot->frame_id = frame_id;
    slot->submit_tp = std::chrono::steady_clock::now();
    slot->st = frame_slot::state::pending;
    // **只拷贝像素**：letterbox 的所有像素变换（等比缩放 / 灰边 padding / HWC→NCHW /
    // uint8→float / 4.9MB 张量零初始化）都推迟到执行侧（execute_frame_）。本处一次
    // memcpy 是「调用方可立即复用源缓冲」的代价（与 V1 的 submit_frame 同）。
    slot->raw_bgr.assign(bgr, bgr + static_cast<size_t>(width) *
                                      static_cast<size_t>(height) * 3u);
    slot->raw_w = width;
    slot->raw_h = height;
    slot->is_raw_frame = true;
    in_flight_.emplace(slot->seq, slot);
    pending_.push_back(slot);
    ++stat_accepted_;
    if (in_flight_.size() > stat_peak_in_flight_) {
        stat_peak_in_flight_ = in_flight_.size();
    }

    release_locked_();

    lock.unlock();
    dispatch_cv_.notify_one();
    return dropped;
}

// 满队列丢最旧的准入判定（调用方须已持 mutex_）。
// 与 T3 前的 submit 内联逻辑**逐字等价**，抽出的唯一目的是让 submit / submit_frame
// 共用同一份判定（两个入口口径必须完全一致，绝不能各写一遍同步演进）。
// @return 本次丢弃的帧数（0 或 1）
// @out admit_granted_ 调用方随后判断：true ⇒ 本次提交可以入队；false ⇒ 已丢弃本次提交。
size_t AsyncParallelEngine::admit_locked_() {
    admit_granted_ = true;
    if (in_flight_.size() < opts_.max_inflight) return 0;

    if (!pending_.empty()) {
        // 满队列丢最旧：丢弃 pending_ 队首（最旧的「尚未进入引擎」的帧）
        auto victim = pending_.front();
        pending_.pop_front();
        victim->st = frame_slot::state::dropped;
        in_flight_.erase(victim->seq);
        dropped_seq_.insert(victim->seq);
        ++stat_dropped_;
        return 1;   // 丢了最旧 ⇒ 本次提交仍可入队
    }
    // 在途帧已全部进入引擎（无法取消）：调用方须丢弃本次提交
    ++stat_dropped_;
    admit_granted_ = false;
    return 1;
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
        // ── T3：letterbox 相位 = 执行侧（池任务 / 专用帧线程），predict 之前 ──
        // 裸帧形态在这里才做像素变换：被「满队列丢最旧」丢弃的帧**根本没走到这里**，
        // 故不再为丢弃帧白做 4.9MB 级缩放/NCHW/零初始化（这是本入口的全部收益）。
        // 与 AsyncInferenceEngine::worker_loop 的形状一致：letterbox 失败与 predict 异常
        // 都转成 ok=false 结果（下面的 catch 兜异常），绝不向 worker 线程外抛。
        bool ready = true;      // 载荷是否可用（letterbox 成功 / 本就是 Tensor）
        // 裸帧形态的 letterbox 产物只在本作用域存活；Tensor 形态**不复制**载荷
        // （4.9MB 级 Tensor 的按值拷贝会被算进单帧服务时长，是本轮要消掉的东西）。
        Tensor lb_input;
        const Tensor* net_input = &slot->input;
        if (slot->is_raw_frame) {
            // double-check 画布口径：submit_frame 入队时已校验，此处防「日后配置可变」
            // 把非法值带到这里（当前配置构造前冻结，故实际不会触发）。
            const auto& pcfg = engine_->postprocess_config();
            if (pcfg.input_h == 0 || pcfg.input_h != pcfg.input_w) {
                result.ok = false;
                result.error = "submit_frame: postprocess_config 画布非方图或为 0"
                               "（input_h != input_w 或 input_h == 0）";
                ready = false;
            } else {
                const size_t canvas = pcfg.input_h;
                data::letterbox_meta meta;
                auto lb = data::letterbox_bgr_to_nchw(
                    slot->raw_bgr.data(), slot->raw_w, slot->raw_h, canvas, meta);
                if (!lb.ok()) {
                    result.ok = false;
                    result.error = std::string("letterbox 失败: ") + lb.message();
                    ready = false;
                } else {
                    // 数据搬运语义与 V1 worker 逐字同形（同一 letterbox_bgr_to_nchw、
                    // 同一 NCHW 形状 [1,3,canvas,canvas]）⇒ 两臂数值同源。
                    lb_input = Tensor({1u, 3u, canvas, canvas}, lb.value());
                    net_input = &lb_input;
                }
            }
        }

        if (ready) {
            auto pred = engine_->predict(*net_input);
            if (pred.ok()) {
                result = std::move(pred.value());
            } else {
                result.ok = false;
                result.error = pred.message();
            }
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
        //    [T4] 被 try_take_latest 取走的 seq（skipped_seq_）同型越过——它已交出过，
        //    同样不能让交付序列卡在这个序号上死等
        if (dropped_seq_.erase(next_deliver_seq_) > 0 ||
            skipped_seq_.erase(next_deliver_seq_) > 0) {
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

// ==============================================================================
// 取最新（[T4] 非保序出口）
// ==============================================================================
//
// 动机：保序通道在「队头慢帧」时会把**后序已完成帧**一起压住（P1-2）——在途 3 时
// 显示端（demo V2 本就只显示最新一帧）的感知延迟会从「快帧量级」跳到「慢帧量级」。
// 本出口只改「交付谁」，不改准入、派发、统计口径与保序通道本身。
//
// 正确性三条：
//  ① 取到的一定是**最新**：in_flight_ 是按 seq 升序的 std::map，且其中所有 seq 都
//     ≥ next_deliver_seq_（比它小的 seq 要么已进 delivery_、要么已丢/已跳过并被擦除）
//     ⇒ 在途表里的 done 帧必然比 delivery_ 里的任何一帧新，故先查在途表；
//  ② 不死等：取走即把该 seq 记入 skipped_seq_，release_locked_ 用与 dropped_seq_
//     完全相同的越序机制越过它（否则保序通道 find 不到该序号会 break ⇒ 后续帧死等）；
//  ③ 不重复交付：取走即从 in_flight_ 擦除，与 release_locked_ 同一把 mutex_ ⇒
//     同一帧不可能既被本出口交出、又被保序通道交出。
std::optional<AsyncParallelEngine::AsyncResult>
AsyncParallelEngine::try_take_latest() {
    std::lock_guard lock(mutex_);

    // ① 在途表中 seq 最大且已完成的帧（map 升序 ⇒ 从尾部回扫第一个 done 即为最大）
    auto newest_done = in_flight_.end();
    for (auto rit = in_flight_.rbegin(); rit != in_flight_.rend(); ++rit) {
        if (rit->second->st == frame_slot::state::done) {
            newest_done = std::prev(rit.base());   // reverse_iterator → 正向迭代器
            break;
        }
    }

    if (newest_done != in_flight_.end()) {
        AsyncResult ar;
        ar.result = std::move(newest_done->second->result);
        ar.frame_id = newest_done->second->frame_id;
        ar.seq = newest_done->second->seq;
        ar.submit_tp = newest_done->second->submit_tp;
        const uint64_t skipped = newest_done->first;

        in_flight_.erase(newest_done);            // 出表 ⇒ 保序通道不会再交它一次
        skipped_seq_.insert(skipped);             // 保序序列越过它（见 ②）
        ++stat_taken_latest_;
        ++stat_delivered_;                        // delivered 口径含两个出口（手册 §4.4）
        // 立刻推进一次保序通道：越过刚跳过的 seq 与此前已跳过/已丢弃的前缀，
        // 把仍可按序交付的帧搬进 delivery_（调用方随后用 try_take_result 照常能取到）。
        release_locked_();
        return ar;
    }

    // ② 在途表里没有已完成帧：退回保序通道，交出已按序释放的结果（最旧一份）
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
    s.taken_latest = stat_taken_latest_;
    s.dropped_output = stat_dropped_output_;
    s.in_flight = in_flight_.size();
    s.peak_in_flight = stat_peak_in_flight_;
    s.max_inflight = opts_.max_inflight;
    s.peak_concurrent = stat_peak_concurrent_;
    s.last_elapsed_ms = stat_last_elapsed_ms_;
    return s;
}

void AsyncParallelEngine::stop() {
    { std::lock_guard lock(mutex_); stop_.store(true, std::memory_order_release); }  // 锁内发布 stop_：防丢唤醒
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
