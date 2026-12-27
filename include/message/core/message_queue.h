#pragma once

/**
 * @file message_queue.h
 * @brief 异步缓冲队列 — 可配置消费者模型
 */

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <condition_variable>
#include <queue>
#include <vector>
#include <atomic>
#include <chrono>
#include <unordered_map>
#include "../../config.hpp"
#include "../message_compat.h"

namespace MES::core {

/// 溢出策略
enum class overflow_policy {
    drop_oldest,  ///< 丢弃最旧消息腾出空间
    drop_newest,  ///< 丢弃新消息（push 返回 false）
    block,        ///< 阻塞等待空间可用
    reject        ///< 满时立即返回 false
};

/// 消费者模式
enum class consumer_mode {
    single,        ///< 单消费者，只有一个线程能 pop
    multi_compete, ///< 多消费者竞争，谁先 pop 到是谁的
    broadcast      ///< 每个注册的消费者都能收到完整副本
};

/**
 * @brief 异步缓冲队列模板类
 *
 * @tparam MsgT 消息类型，默认 std::string
 *
 * 线程安全：push/pop 可跨线程调用。
 */
template<typename MsgT = std::string>
class DSWY_API message_queue {
public:
    struct config {
        size_t capacity = 100;                              ///< 队列容量
        overflow_policy overflow = overflow_policy::drop_oldest; ///< 溢出策略
        consumer_mode mode = consumer_mode::single;        ///< 消费者模式
    };

    explicit message_queue(config cfg = {})
        : cfg_(cfg)
        , running_(true)
    {}

    // ======================== 生产端 ========================

    /**
     * @brief 非阻塞推入
     * @return 成功返回 true，满时根据策略返回 false 或丢弃旧消息
     */
    bool push(MsgT msg) {
        std::lock_guard<std::mutex> lock(mtx_);
        if (!running_) return false;

        // broadcast 模式：存储到历史
        if (cfg_.mode == consumer_mode::broadcast) {
            history_.push_back(msg);
        }

        if (queue_.size() < cfg_.capacity) {
            queue_.push(std::move(msg));
            cv_.notify_one();
            return true;
        }

        // 满时策略处理
        switch (cfg_.overflow) {
            case overflow_policy::drop_oldest:
                queue_.pop();
                queue_.push(std::move(msg));
                return true;
            case overflow_policy::drop_newest:
                return false;
            case overflow_policy::reject:
                return false;
            case overflow_policy::block:
                // block 策略在非阻塞 push 中退化为 reject
                return false;
        }
        return false;
    }

    /**
     * @brief 阻塞推入，等待空间可用
     */
    void push_blocking(MsgT msg) {
        std::unique_lock<std::mutex> lock(mtx_);
        cv_not_full_.wait(lock, [this] {
            return queue_.size() < cfg_.capacity || !running_;
        });
        if (!running_) return;
        queue_.push(std::move(msg));
        cv_.notify_one();
    }

    // ======================== 消费端 (single / multi_compete) ========================

    /**
     * @brief 非阻塞弹出
     * @return 成功返回 true，空队列返回 false
     */
    bool try_pop(MsgT& out) {
        std::lock_guard<std::mutex> lock(mtx_);
        if (queue_.empty()) return false;
        out = std::move(queue_.front());
        queue_.pop();
        cv_not_full_.notify_one();
        return true;
    }

    /**
     * @brief 带超时的弹出
     * @return 成功返回 true，超时返回 false
     */
    bool try_pop(MsgT& out, int timeout_ms) {
        std::unique_lock<std::mutex> lock(mtx_);
        if (!cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                          [this] { return !queue_.empty() || !running_; })) {
            return false;
        }
        if (queue_.empty()) return false;
        out = std::move(queue_.front());
        queue_.pop();
        cv_not_full_.notify_one();
        return true;
    }

    /**
     * @brief 阻塞弹出，等待消息可用
     */
    MsgT pop() {
        std::unique_lock<std::mutex> lock(mtx_);
        cv_.wait(lock, [this] { return !queue_.empty() || !running_; });
        if (queue_.empty()) return MsgT{};
        MsgT val = std::move(queue_.front());
        queue_.pop();
        cv_not_full_.notify_one();
        return val;
    }

    // ======================== broadcast 模式 ========================

    /**
     * @brief 注册广播消费者，返回 consumer_id
     */
    uint64_t broadcast_register() {
        std::lock_guard<std::mutex> lock(mtx_);
        uint64_t id = next_consumer_id_++;
        consumer_offsets_[id] = 0;
        return id;
    }

    /**
     * @brief 按消费者偏移拉取（broadcast 模式）
     */
    bool try_pop_for(MsgT& out, uint64_t consumer_id) {
        std::lock_guard<std::mutex> lock(mtx_);
        auto it = consumer_offsets_.find(consumer_id);
        if (it == consumer_offsets_.end()) return false;
        if (it->second >= history_.size()) return false;
        out = history_[it->second];
        it->second++;
        return true;
    }

    // ======================== 状态 ========================

    size_t size() const {
        std::lock_guard<std::mutex> lock(mtx_);
        return queue_.size();
    }

    bool empty() const {
        std::lock_guard<std::mutex> lock(mtx_);
        return queue_.empty();
    }

    bool full() const {
        std::lock_guard<std::mutex> lock(mtx_);
        return queue_.size() >= cfg_.capacity;
    }

    void clear() {
        std::lock_guard<std::mutex> lock(mtx_);
        while (!queue_.empty()) queue_.pop();
        cv_not_full_.notify_all();
    }

    void shutdown() {
        running_ = false;
        cv_.notify_all();
        cv_not_full_.notify_all();
    }

    bool is_running() const { return running_; }

private:
    config cfg_;
    std::atomic<bool> running_;

    mutable std::mutex mtx_;
    std::condition_variable cv_;
    std::condition_variable cv_not_full_;

    std::queue<MsgT> queue_;

    // broadcast 模式支持
    std::vector<MsgT> history_;                              ///< 广播历史（用于 broadcast）
    std::unordered_map<uint64_t, size_t> consumer_offsets_;  ///< 消费者偏移
    uint64_t next_consumer_id_ = 1;
};

} // namespace MES::core
