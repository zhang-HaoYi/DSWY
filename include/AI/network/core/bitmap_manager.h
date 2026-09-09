// bitmap_manager.h - 位图管理器
// 纯负载监控：统计 Inter-op/Intra-op 任务数量，供调度策略决策
// 不再控制线程角色，角色隔离已在架构消减中移除

#pragma once

#include "task.h"
#include <vector>
#include <atomic>
#include <cstddef>
#include <mutex>

namespace AI {
namespace network {
namespace core {

// 线程角色枚举（保留仅供统计输出/日志，不用于控制）
enum class thread_role : uint8_t {
    IDLE = 0,
    INTER = 1,
    INTRA = 2,
};

// 位图管理器
// 纯负载监控，不控制线程行为
class bitmap_manager {
public:
    // 初始化
    void init(size_t core_threads);

    // 任务完成时调用（仅更新计数）
    void on_task_completed(task_tag completed_tag);

    // 任务提交时调用（仅更新计数）
    void on_task_submitted(task_tag submitted_tag);

    // 获取当前Inter/Intra待处理任务数
    size_t pending_inter_tasks() const { return pending_inter_tasks_.load(std::memory_order_relaxed); }
    size_t pending_intra_tasks() const { return pending_intra_tasks_.load(std::memory_order_relaxed); }

    // 获取 intra 待处理任务的滑动窗口均值（用于平滑负载判断）
    size_t pending_intra_avg() const;

    // 获取核心线程数
    size_t core_threads() const { return core_threads_; }

    // 获取基础分配（统计信息）
    size_t base_inter_count() const { return base_inter_count_; }
    size_t base_intra_count() const { return base_intra_count_; }

    // 根据当前负载建议切片数（供 dag_scheduler/conv_layer 使用）
    // 当 intra 堆积过多时减少切片，避免池队列过深
    // @param out_channels  输出通道数
    // @param batch_size    批次大小（默认1，向下兼容）
    // @param spatial_size  每个样本的空间尺寸 H*W（默认1，向下兼容）
    int decide_subtask_count(int out_channels, int batch_size = 1, int spatial_size = 1) const;

private:
    size_t core_threads_ = 0;
    size_t base_inter_count_ = 0;
    size_t base_intra_count_ = 0;

    // 负载追踪（仅计数，不控制线程角色）
    std::atomic<size_t> pending_inter_tasks_{0};
    std::atomic<size_t> pending_intra_tasks_{0};

    // 滑动窗口（仅用于削减决策，恢复仍用瞬时值）
    static constexpr size_t WINDOW_SIZE = 5;
    mutable std::mutex window_mutex_;                       // 保护滑动窗口状态
    mutable size_t pending_history_[WINDOW_SIZE] = {};
    mutable size_t history_index_ = 0;
    mutable size_t history_sum_ = 0;
};

} // namespace core
} // namespace network
} // namespace AI
