// async_inference_engine.cpp - 异步推理引擎实现（单 worker + 有界输入队列）

#include "AI/neural_network/inference/async_inference_engine.h"

#include <exception>   // std::exception（predict try/catch 转失败结果）

#include "AI/neural_network/compute/compute_context.h"
#include "message/print.hpp"

namespace AI::neural_network::inference {

AsyncInferenceEngine::AsyncInferenceEngine(std::unique_ptr<InferenceEngine> engine,
                                           Options opts)
    : engine_(std::move(engine)), opts_(opts)
{
    if (opts_.input_queue_depth == 0) opts_.input_queue_depth = 1;

    if (!engine_) {
        print(MES::_war, "<AsyncInferenceEngine> 接管的引擎为空，所有操作空转");
        return;
    }

    // GL 切绑在 worker 首帧前做；CPU 模式下 compute_context 未初始化则跳过
    running_.store(true, std::memory_order_release);
    worker_ = std::thread([this]() { worker_loop(); });
}

AsyncInferenceEngine::~AsyncInferenceEngine() {
    stop();
}

void AsyncInferenceEngine::worker_loop() {
    // GL 上下文线程亲和：initialize 在调用方线程完成，worker 消费前切绑一次。
    // DX12 基类 no-op true；CPU 推理 context 未初始化 → false 但无影响。
    if (opts_.gl_make_current_on_worker) {
        auto& ctx = compute::compute_context::instance();
        if (ctx.available()) {
            if (!ctx.make_current_on_thread()) {
                print(MES::_war, "<AsyncInferenceEngine> GPU 上下文切绑当前线程失败，"
                      "GPU 推理可能不可用（CPU 路径不受影响）");
            }
        }
    }

    while (!stop_.load(std::memory_order_acquire)) {
        InputItem item;
        {
            std::unique_lock lock(input_mutex_);
            input_cv_.wait(lock, [this]() {
                return stop_.load(std::memory_order_acquire) || !input_queue_.empty();
            });
            if (stop_.load(std::memory_order_acquire)) break;
            item = std::move(input_queue_.front());
            input_queue_.pop_front();
        }

        // 帧前应用热更新配置（引擎方法仅本线程调用，无并发）
        {
            std::lock_guard cfg_lock(config_mutex_);
            if (pending_config_) {
                engine_->set_postprocess_config(*pending_config_);
                pending_config_.reset();
            }
        }

        // 串行独占 predict（TensorRouter 无锁，禁止第二线程进入）。
        // try/catch：引擎内部若抛异常，转 ok=false 结果返回，防 worker 线程 terminate。
        InferenceResult result;
        try {
            auto pred = engine_->predict(item.input);
            if (pred.ok()) {
                result = std::move(pred.value());
            } else {
                result.ok = false;
                result.error = pred.message();
            }
        } catch (const std::exception& ex) {
            result.ok = false;
            result.error = std::string("predict 抛出异常: ") + ex.what();
            print(MES::_war, "<AsyncInferenceEngine> predict 异常转失败结果: {}",
                  result.error);
        } catch (...) {
            result.ok = false;
            result.error = "predict 抛出未知异常";
            print(MES::_war, "<AsyncInferenceEngine> predict 未知异常转失败结果");
        }
        stat_completed_.fetch_add(1, std::memory_order_relaxed);
        stat_last_elapsed_ms_.store(result.elapsed_ms, std::memory_order_relaxed);

        // 结果槽覆盖（显示端只取最新）；槽内带 frame_id 供调用方按 id 对齐配对队列
        {
            std::lock_guard result_lock(result_mutex_);
            if (result_slot_.has_value()) {
                stat_dropped_output_.fetch_add(1, std::memory_order_relaxed);
            }
            result_slot_ = AsyncResult{std::move(result), item.frame_id};
            has_new_result_ = true;
        }
        result_cv_.notify_all();
    }

    running_.store(false, std::memory_order_release);
}

size_t AsyncInferenceEngine::submit(Tensor input, uint64_t frame_id) {
    stat_submitted_.fetch_add(1, std::memory_order_relaxed);
    // 引擎无效或已 stop：不入队、返回 0（语义见头文件——调用方勿再压配对帧）
    if (!engine_ || stop_.load(std::memory_order_acquire)) return 0;

    size_t dropped = 0;
    {
        std::lock_guard lock(input_mutex_);
        if (input_queue_.size() >= opts_.input_queue_depth) {
            // DropOldest（v1 唯一策略）：丢最旧保最新，吸收抖动
            input_queue_.pop_front();
            stat_dropped_input_.fetch_add(1, std::memory_order_relaxed);
            ++dropped;
        }
        input_queue_.push_back(InputItem{std::move(input), frame_id});
        stat_accepted_.fetch_add(1, std::memory_order_relaxed);
    }
    input_cv_.notify_one();
    return dropped;
}

std::optional<AsyncInferenceEngine::AsyncResult>
AsyncInferenceEngine::try_take_result() {
    std::lock_guard lock(result_mutex_);
    if (!has_new_result_ || !result_slot_.has_value()) return std::nullopt;
    has_new_result_ = false;
    stat_take_result_.fetch_add(1, std::memory_order_relaxed);
    return std::move(result_slot_);
}

std::optional<AsyncInferenceEngine::AsyncResult>
AsyncInferenceEngine::wait_take_result(std::chrono::milliseconds timeout)
{
    std::unique_lock lock(result_mutex_);
    result_cv_.wait_for(lock, timeout, [this]() {
        return has_new_result_ || stop_.load(std::memory_order_acquire);
    });
    if (!has_new_result_ || !result_slot_.has_value()) return std::nullopt;
    has_new_result_ = false;
    stat_take_result_.fetch_add(1, std::memory_order_relaxed);
    return std::move(result_slot_);
}

void AsyncInferenceEngine::update_postprocess_config(const PostProcessConfig& config) {
    std::lock_guard lock(config_mutex_);
    pending_config_ = config;
}

AsyncInferenceEngine::Stats AsyncInferenceEngine::stats() const {
    Stats s;
    s.submitted = stat_submitted_.load(std::memory_order_relaxed);
    s.accepted = stat_accepted_.load(std::memory_order_relaxed);
    s.dropped_input = stat_dropped_input_.load(std::memory_order_relaxed);
    s.completed = stat_completed_.load(std::memory_order_relaxed);
    s.dropped_output = stat_dropped_output_.load(std::memory_order_relaxed);
    s.take_result = stat_take_result_.load(std::memory_order_relaxed);
    s.last_elapsed_ms = stat_last_elapsed_ms_.load(std::memory_order_relaxed);
    return s;
}

void AsyncInferenceEngine::stop() {
    stop_.store(true, std::memory_order_release);
    input_cv_.notify_all();
    result_cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
}

} // namespace AI::neural_network::inference
