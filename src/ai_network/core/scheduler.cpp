// scheduler.cpp - AI调度器实现

#include "AI/network/core/scheduler.h"
#include "message/print.hpp"

namespace AI {
namespace network {
namespace core {

ai_scheduler& ai_scheduler::get_instance() {
    static ai_scheduler instance;
    return instance;
}

ai_scheduler::~ai_scheduler() {
    if (initialized_) {
        wait_all();
        stop_ = true;
        cv_.notify_all();

        for (auto& thread : scheduler_threads_) {
            if (thread.joinable()) {
                thread.join();
            }
        }
    }
}

void ai_scheduler::init(size_t core_threads) {
    if (initialized_) return;

    // 从物理线程池获取核心线程数
    // 如果物理线程池未初始化，先初始化它
    auto& pool = thread::get_pool();
    if (!pool.is_initialized()) {
        pool.init();
        print(MES::_inf, "<AI_SCHEDULER> 物理线程池未初始化，已自动初始化");
    }

    if (core_threads == 0) {
        core_threads_ = pool.core_threads();
    } else {
        core_threads_ = core_threads;
    }
    if (core_threads_ == 0) core_threads_ = 4; // 默认4个线程

    // 初始化位图管理器
    bitmap_.init(core_threads_);

    // 初始化层级Deque
    inter_deque_ = stealing_deque<ai_task*>(1024);
    intra_deques_.clear();
    intra_deques_.reserve(core_threads_);
    for (size_t i = 0; i < core_threads_; ++i) {
        intra_deques_.emplace_back(1024);
    }

    // 启动调度线程
    scheduler_threads_.reserve(core_threads_);
    for (size_t i = 0; i < core_threads_; ++i) {
        scheduler_threads_.emplace_back([this, i]() {
            scheduler_loop(i);
        });
    }

    initialized_ = true;
    print(MES::_inf, "<AI_SCHEDULER> 调度器已初始化，线程数: {}", core_threads_);
}

void ai_scheduler::scheduler_loop(size_t thread_id) {
    while (true) {
        ai_task* task = nullptr;

        // 1. 先检查自己的本地队列
        thread_role role = bitmap_.get_role(thread_id);
        if (role == thread_role::INTRA) {
            auto result = intra_deques_[thread_id].pop_top();
            if (result) task = *result;
        } else if (role == thread_role::INTER) {
            auto result = inter_deque_.pop_top();
            if (result) task = *result;
        }

        // 2. 本地队列空 → 尝试窃取
        if (!task) {
            task = try_steal(thread_id);
        }

        // 3. 窃取也空 → 降级
        if (!task) {
            // Intra线程空：尝试从Inter Deque窃取
            if (role == thread_role::INTRA) {
                auto result = inter_deque_.steal_from_bottom();
                if (result) {
                    task = *result;
                    bitmap_.on_task_completed(thread_id, task_tag::INTER_OP);
                }
            }
            // Inter线程空：尝试从其他Intra Deque窃取
            else if (role == thread_role::INTER) {
                for (size_t i = 0; i < core_threads_; ++i) {
                    if (i == thread_id) continue;
                    auto result = intra_deques_[i].steal_from_bottom();
                    if (result) {
                        task = *result;
                        break;
                    }
                }
                if (!task) {
                    bitmap_.on_task_completed(thread_id, task_tag::INTRA_OP);
                }
            }
        }

        // 4. 实在没有任务 → 等待条件变量
        if (!task) {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait_for(lock, std::chrono::milliseconds(1), [this]() {
                return stop_ || active_tasks_.load(std::memory_order_relaxed) > 0;
            });
            if (stop_ && active_tasks_.load(std::memory_order_relaxed) == 0) {
                return;
            }
            continue;
        }

        // 5. 执行任务（关键：绝对不能阻塞等待子任务）
        task->func();

        // 6. 执行完毕 → 事件驱动更新位图
        bitmap_.on_task_completed(thread_id, task->tag);

        // 减少活跃任务计数
        size_t remaining = active_tasks_.fetch_sub(1, std::memory_order_relaxed) - 1;
        if (remaining == 0) {
            cv_.notify_all();
        }
    }
}

ai_task* ai_scheduler::try_steal(size_t thread_id) {
    // 尝试从其他线程的Intra-op Deque窃取
    for (size_t i = 0; i < core_threads_; ++i) {
        if (i == thread_id) continue;
        auto stolen = intra_deques_[i].steal_from_bottom();
        if (stolen) {
            return *stolen;
        }
    }

    // 尝试从Inter-op Deque窃取
    auto stolen = inter_deque_.steal_from_bottom();
    return stolen ? *stolen : nullptr;
}

void ai_scheduler::wait_all() {
    std::unique_lock<std::mutex> lock(mutex_);
    cv_.wait(lock, [this]() {
        return active_tasks_.load(std::memory_order_relaxed) == 0;
    });
}

} // namespace core
} // namespace network
} // namespace AI
