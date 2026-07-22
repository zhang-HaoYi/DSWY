// bitmap_manager.h - 位图管理器
// 负责管理线程角色分配，支持事件驱动的动态调整

#pragma once

#include "task.h"
#include <vector>
#include <atomic>
#include <cstddef>
#include <memory>

namespace AI {
namespace network {
namespace core {

// 线程角色枚举
enum class thread_role : uint8_t {
    IDLE = 0,   // 空闲
    INTER = 1,  // 执行Inter-op任务
    INTRA = 2,  // 执行Intra-op任务
};

// 位图管理器
// 负责管理线程角色分配，支持事件驱动的动态调整
class bitmap_manager {
public:
    // 初始化位图，根据核心线程数
    void init(size_t core_threads);

    // 事件驱动调整：线程完成任务时调用
    void on_task_completed(size_t thread_id, task_tag completed_tag);

    // 事件驱动调整：任务提交时调用
    void on_task_submitted(task_tag submitted_tag);

    // 查询线程角色
    thread_role get_role(size_t thread_id) const;

    // 获取当前Inter/Intra线程数
    size_t inter_count() const;
    size_t intra_count() const;

    // 获取核心线程数
    size_t core_threads() const { return core_threads_; }

    // 获取静态基础分配
    size_t base_inter_count() const { return base_inter_count_; }
    size_t base_intra_count() const { return base_intra_count_; }

    // 获取待处理任务计数
    size_t pending_inter_tasks() const { return pending_inter_tasks_.load(std::memory_order_relaxed); }
    size_t pending_intra_tasks() const { return pending_intra_tasks_.load(std::memory_order_relaxed); }

private:
    // 静态基础分配（主体静态）
    // 绝大部分线程用于Intra-op，少量用于Inter-op
    size_t core_threads_ = 0;
    size_t base_inter_count_ = 0;   // 少量（如 core_threads * 20%）
    size_t base_intra_count_ = 0;   // 绝大部分（如 core_threads * 80%）

    // 动态调整状态
    std::atomic<size_t> dynamic_inter_count_{0};
    std::atomic<size_t> dynamic_intra_count_{0};

    // 线程角色位图（使用unique_ptr数组避免拷贝问题）
    std::vector<std::unique_ptr<std::atomic<thread_role>>> thread_roles_;

    // 负载追踪
    std::atomic<size_t> pending_inter_tasks_{0};
    std::atomic<size_t> pending_intra_tasks_{0};
};

} // namespace core
} // namespace network
} // namespace AI
