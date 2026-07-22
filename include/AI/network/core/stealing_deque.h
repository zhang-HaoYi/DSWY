// stealing_deque.h - Work-Stealing双端队列
// 所有者线程：从头部推入/弹出（LIFO，缓存友好）
// 窃取者线程：从尾部弹出（FIFO，减少竞争）

#pragma once

#include <vector>
#include <optional>
#include <atomic>
#include <cstddef>
#include <utility>

namespace AI {
namespace network {
namespace core {

// Work-Stealing双端队列
// 支持无锁并发访问，所有者线程从头部操作，窃取者从尾部操作
template<typename T>
class stealing_deque {
public:
    explicit stealing_deque(size_t capacity = 1024)
        : buffer_(capacity), top_(0), bottom_(0) {}

    // 禁止拷贝（atomic不支持）
    stealing_deque(const stealing_deque&) = delete;
    stealing_deque& operator=(const stealing_deque&) = delete;

    // 支持移动
    stealing_deque(stealing_deque&& other) noexcept
        : buffer_(std::move(other.buffer_)),
          top_(other.top_.load(std::memory_order_relaxed)),
          bottom_(other.bottom_.load(std::memory_order_relaxed)) {
        other.top_.store(0, std::memory_order_relaxed);
        other.bottom_.store(0, std::memory_order_relaxed);
    }

    stealing_deque& operator=(stealing_deque&& other) noexcept {
        if (this != &other) {
            buffer_ = std::move(other.buffer_);
            top_.store(other.top_.load(std::memory_order_relaxed), std::memory_order_relaxed);
            bottom_.store(other.bottom_.load(std::memory_order_relaxed), std::memory_order_relaxed);
            other.top_.store(0, std::memory_order_relaxed);
            other.bottom_.store(0, std::memory_order_relaxed);
        }
        return *this;
    }

    // 所有者线程：从头部推入（LIFO）
    void push_top(T item) {
        size_t t = top_.load(std::memory_order_relaxed);
        size_t b = bottom_.load(std::memory_order_acquire);

        if (t >= b + buffer_.size()) {
            // 队列满，扩展缓冲区
            grow();
            t = top_.load(std::memory_order_relaxed);
            b = bottom_.load(std::memory_order_acquire);
        }

        buffer_[t % buffer_.size()] = std::move(item);
        top_.store(t + 1, std::memory_order_release);
    }

    // 所有者线程：从头部弹出（LIFO）
    std::optional<T> pop_top() {
        size_t t = top_.load(std::memory_order_relaxed);
        if (t == 0) return std::nullopt;

        t--;
        top_.store(t, std::memory_order_relaxed);

        // 内存屏障确保bottom读取正确
        std::atomic_thread_fence(std::memory_order_seq_cst);

        size_t b = bottom_.load(std::memory_order_acquire);
        if (t >= b) {
            return std::move(buffer_[t % buffer_.size()]);
        }

        // 可能被窃取者抢走，回退
        top_.store(t + 1, std::memory_order_relaxed);
        return std::nullopt;
    }

    // 窃取者线程：从尾部弹出（FIFO）
    std::optional<T> steal_from_bottom() {
        size_t b = bottom_.load(std::memory_order_acquire);
        std::atomic_thread_fence(std::memory_order_seq_cst);
        size_t t = top_.load(std::memory_order_acquire);

        if (b >= t) return std::nullopt;

        T item = std::move(buffer_[b % buffer_.size()]);

        if (bottom_.compare_exchange_strong(b, b + 1,
                std::memory_order_release, std::memory_order_relaxed)) {
            return item;
        }

        return std::nullopt;
    }

    // 检查队列是否为空
    bool empty() const {
        size_t t = top_.load(std::memory_order_acquire);
        size_t b = bottom_.load(std::memory_order_acquire);
        return b >= t;
    }

    // 获取队列大小
    size_t size() const {
        size_t t = top_.load(std::memory_order_acquire);
        size_t b = bottom_.load(std::memory_order_acquire);
        return (t > b) ? (t - b) : 0;
    }

private:
    // 扩展缓冲区
    void grow() {
        size_t old_size = buffer_.size();
        size_t new_size = old_size * 2;
        std::vector<T> new_buffer(new_size);

        size_t b = bottom_.load(std::memory_order_acquire);
        size_t t = top_.load(std::memory_order_acquire);

        for (size_t i = b; i < t; ++i) {
            new_buffer[i % new_size] = std::move(buffer_[i % old_size]);
        }

        buffer_ = std::move(new_buffer);
    }

    std::vector<T> buffer_;
    std::atomic<size_t> top_;      // 所有者线程操作
    std::atomic<size_t> bottom_;   // 所有者+窃取者操作
};

} // namespace core
} // namespace network
} // namespace AI
