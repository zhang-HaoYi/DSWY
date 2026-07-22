// scheduler.h - AI调度器
// 包装物理线程池，管理Inter-op/Intra-op任务分配

#pragma once

#include "task.h"
#include "bitmap_manager.h"
#include "stealing_deque.h"
#include "thread/pool.hpp"

#include <vector>
#include <functional>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <thread>
#include <future>
#include <memory>

namespace AI {
namespace network {
namespace core {

// 任务令牌（用于获取任务结果）
template<typename T>
class ai_task_token {
public:
    ai_task_token(uint64_t id, std::future<T> future)
        : id_(id), future_(std::move(future)) {}

    T get() { return future_.get(); }
    void wait() { future_.wait(); }
    uint64_t id() const { return id_; }

    ai_task_token(ai_task_token&&) = default;
    ai_task_token& operator=(ai_task_token&&) = default;
    ai_task_token(const ai_task_token&) = delete;
    ai_task_token& operator=(const ai_task_token&) = delete;

private:
    uint64_t id_;
    std::future<T> future_;
};

// AI调度器
// 包装物理线程池，管理Inter-op/Intra-op任务分配
class ai_scheduler {
public:
    // 获取单例实例
    static ai_scheduler& get_instance();

    // 初始化调度器
    // core_threads: 0=自动从物理线程池获取
    void init(size_t core_threads = 0);

    // 检查是否已初始化
    bool is_initialized() const { return initialized_; }

    // 提交Inter-op任务（网络层级别的调度节点）
    template<typename F, typename... Args>
    auto submit_inter(F&& func, Args&&... args)
        -> ai_task_token<std::invoke_result_t<F, Args...>>;

    // 提交Intra-op任务（算子内并行片段）
    template<typename F, typename... Args>
    auto submit_intra(F&& func, Args&&... args)
        -> ai_task_token<std::invoke_result_t<F, Args...>>;

    // 等待所有任务完成
    void wait_all();

    // 获取位图管理器
    bitmap_manager& bitmap() { return bitmap_; }

    // 获取核心线程数
    size_t core_threads() const { return core_threads_; }

private:
    ai_scheduler() = default;
    ~ai_scheduler();

    // 禁止拷贝和移动
    ai_scheduler(const ai_scheduler&) = delete;
    ai_scheduler& operator=(const ai_scheduler&) = delete;
    ai_scheduler(ai_scheduler&&) = delete;
    ai_scheduler& operator=(ai_scheduler&&) = delete;

    // 调度循环（每个核心线程一个）
    void scheduler_loop(size_t thread_id);

    // 尝试窃取任务
    ai_task* try_steal(size_t thread_id);

    // 内部提交任务
    template<typename ReturnType>
    uint64_t submit_task_internal(task_tag tag,
        std::shared_ptr<std::packaged_task<ReturnType()>> task);

    bool initialized_ = false;
    size_t core_threads_ = 0;

    // 位图管理器
    bitmap_manager bitmap_;

    // 层级Deque
    stealing_deque<ai_task*> inter_deque_;                    // 共享Inter-op队列
    std::vector<stealing_deque<ai_task*>> intra_deques_;     // 每线程一个

    // 任务存储（防止内存泄漏）
    std::vector<std::unique_ptr<ai_task>> task_store_;
    std::mutex store_mutex_;

    // 同步
    std::mutex mutex_;
    std::condition_variable cv_;
    std::atomic<size_t> active_tasks_{0};
    bool stop_ = false;

    // 调度线程
    std::vector<std::thread> scheduler_threads_;
};

// 模板函数实现
template<typename F, typename... Args>
auto ai_scheduler::submit_inter(F&& func, Args&&... args)
    -> ai_task_token<std::invoke_result_t<F, Args...>> {

    using ReturnType = std::invoke_result_t<F, Args...>;

    auto task = std::make_shared<std::packaged_task<ReturnType()>>(
        std::bind(std::forward<F>(func), std::forward<Args>(args)...)
    );

    std::future<ReturnType> future = task->get_future();
    uint64_t id = submit_task_internal<ReturnType>(task_tag::INTER_OP, task);

    return ai_task_token<ReturnType>(id, std::move(future));
}

template<typename F, typename... Args>
auto ai_scheduler::submit_intra(F&& func, Args&&... args)
    -> ai_task_token<std::invoke_result_t<F, Args...>> {

    using ReturnType = std::invoke_result_t<F, Args...>;

    auto task = std::make_shared<std::packaged_task<ReturnType()>>(
        std::bind(std::forward<F>(func), std::forward<Args>(args)...)
    );

    std::future<ReturnType> future = task->get_future();
    uint64_t id = submit_task_internal<ReturnType>(task_tag::INTRA_OP, task);

    return ai_task_token<ReturnType>(id, std::move(future));
}

template<typename ReturnType>
uint64_t ai_scheduler::submit_task_internal(task_tag tag,
    std::shared_ptr<std::packaged_task<ReturnType()>> task) {

    // 创建ai_task
    auto ai_task_ptr = std::make_unique<ai_task>(tag, [task]() { (*task)(); });
    uint64_t id = ai_task_ptr->uid;

    // 存储任务（防止内存泄漏）
    {
        std::lock_guard<std::mutex> lock(store_mutex_);
        task_store_.push_back(std::move(ai_task_ptr));
    }

    // 获取原始指针
    ai_task* raw_task = task_store_.back().get();

    // 更新位图管理器
    bitmap_.on_task_submitted(tag);

    // 根据标签放入对应的Deque
    if (tag == task_tag::INTER_OP) {
        inter_deque_.push_top(raw_task);
    } else {
        // Intra-op任务分配给当前线程
        // 简化实现：使用线程ID模运算分配
        size_t thread_id = std::hash<std::thread::id>{}(std::this_thread::get_id()) % core_threads_;
        intra_deques_[thread_id].push_top(raw_task);
    }

    // 增加活跃任务计数
    active_tasks_.fetch_add(1, std::memory_order_relaxed);

    // 通知一个等待的线程
    cv_.notify_one();

    return id;
}

} // namespace core
} // namespace network
} // namespace AI
