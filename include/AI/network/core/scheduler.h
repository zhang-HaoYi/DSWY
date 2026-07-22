// scheduler.h - AI调度器（纯策略层）
// 作为 thread::pool 的上层封装，管理 Inter-op/Intra-op 并行策略
// 不创建任何线程，所有任务委托给 thread::pool 执行

#pragma once

#include "task.h"
#include "bitmap_manager.h"
#include "thread/pool.hpp"

#include <vector>
#include <functional>
#include <atomic>
#include <memory>
#include <future>
#include <tuple>
#include <cstdint>

namespace AI {
namespace network {
namespace core {

// 任务令牌（thread::task_token 的包装，保持 API 兼容）
template<typename T>
class ai_task_token {
public:
    ai_task_token() = default;
    ai_task_token(thread::task_token<T> token)
        : token_(std::move(token)) {}

    T get() { return token_.get(); }
    void wait() { token_.wait(); }
    uint64_t id() const { return token_.id(); }

    ai_task_token(ai_task_token&&) = default;
    ai_task_token& operator=(ai_task_token&&) = default;
    ai_task_token(const ai_task_token&) = delete;
    ai_task_token& operator=(const ai_task_token&) = delete;

private:
    thread::task_token<T> token_;
};

// AI调度器（纯策略层）
// 不创建线程，全部任务委托给 thread::pool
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

    /**
     * @deprecated 已废弃 - AI调度器现为纯逻辑层，不追踪任务计数
     * 
     * 原因：
     * - dag_scheduler 直接使用 thread::pool::submit()
     * - pending_count_ 不再被正确维护
     * - 调用此方法会立即返回（pending_count_ 永远为 0）
     * 
     * 替代方案：直接使用 dag_scheduler::wait() 或 thread::pool::wait()
     */
    [[deprecated("AI调度器现为纯逻辑层，请使用 dag_scheduler::wait() 或 thread::pool::wait()")]]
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

    bool initialized_ = false;
    size_t core_threads_ = 0;

    // 位图管理器（纯策略：负载监控）
    bitmap_manager bitmap_;

    // 任务存储（防止池中任务引用的 shared_future 提前析构）
    std::vector<std::shared_ptr<void>> task_keep_alive_;
    std::mutex keep_alive_mutex_;

    // AI 任务待处理计数（用于 wait_all 追踪）
    std::atomic<int64_t> pending_count_{0};
};

// ============================================================
// 辅助包装任务模板（使用 tuple 避免 MSVC pack capture 问题）
// ============================================================
namespace detail {

template<typename F, typename Tuple, typename Bitmap, task_tag Tag>
struct submit_wrapper;

template<typename F, typename... Args, typename Bitmap, task_tag Tag>
struct submit_wrapper<F, std::tuple<Args...>, Bitmap, Tag> {
    F func;
    std::tuple<Args...> args;
    Bitmap* bitmap;
    std::atomic<int64_t>* pending_counter;

    using ReturnType = std::invoke_result_t<F, Args...>;

    ReturnType operator()() {
        auto invoker = [this](auto&&... unpacked) -> ReturnType {
            if constexpr (std::is_same_v<ReturnType, void>) {
                std::invoke(func, std::forward<decltype(unpacked)>(unpacked)...);
                bitmap->on_task_completed(Tag);
                if (pending_counter) pending_counter->fetch_sub(1, std::memory_order_release);
            } else {
                auto result = std::invoke(func, std::forward<decltype(unpacked)>(unpacked)...);
                bitmap->on_task_completed(Tag);
                if (pending_counter) pending_counter->fetch_sub(1, std::memory_order_release);
                return result;
            }
        };
        return std::apply(invoker, std::move(args));
    }
};

} // namespace detail

// ============================================================
// submit_inter 实现
// ============================================================
template<typename F, typename... Args>
auto ai_scheduler::submit_inter(F&& func, Args&&... args)
    -> ai_task_token<std::invoke_result_t<F, Args...>> {

    using ReturnType = std::invoke_result_t<F, Args...>;

    // 更新位图统计：提交
    bitmap_.on_task_submitted(task_tag::INTER_OP);
    pending_count_.fetch_add(1, std::memory_order_relaxed);

    // 构建包装任务（tuple 捕获避免 MSVC pack capture 问题）
    using Tuple = std::tuple<std::decay_t<Args>...>;
    detail::submit_wrapper<F, Tuple, bitmap_manager, task_tag::INTER_OP> wrapper{
        std::forward<F>(func),
        Tuple(std::forward<Args>(args)...),
        &bitmap_,
        &pending_count_
    };

    // 委托给物理线程池
    auto& pool = thread::get_pool();
    auto token = pool.submit(std::move(wrapper));

    return ai_task_token<ReturnType>(std::move(token));
}

// ============================================================
// submit_intra 实现
// ============================================================
template<typename F, typename... Args>
auto ai_scheduler::submit_intra(F&& func, Args&&... args)
    -> ai_task_token<std::invoke_result_t<F, Args...>> {

    using ReturnType = std::invoke_result_t<F, Args...>;

    // 更新位图统计：提交
    bitmap_.on_task_submitted(task_tag::INTRA_OP);
    pending_count_.fetch_add(1, std::memory_order_relaxed);

    // 构建包装任务（tuple 捕获避免 MSVC pack capture 问题）
    using Tuple = std::tuple<std::decay_t<Args>...>;
    detail::submit_wrapper<F, Tuple, bitmap_manager, task_tag::INTRA_OP> wrapper{
        std::forward<F>(func),
        Tuple(std::forward<Args>(args)...),
        &bitmap_,
        &pending_count_
    };

    // 委托给物理线程池
    auto& pool = thread::get_pool();
    auto token = pool.submit(std::move(wrapper));

    return ai_task_token<ReturnType>(std::move(token));
}

} // namespace core
} // namespace network
} // namespace AI
