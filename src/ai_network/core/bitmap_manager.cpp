// bitmap_manager.cpp - 位图管理器实现
// 纯负载监控：统计 Inter-op/Intra-op 任务数量，供调度策略决策

#include "AI/network/core/bitmap_manager.h"
#include <algorithm>

namespace AI {
namespace network {
namespace core {

void bitmap_manager::init(size_t core_threads) {
    core_threads_ = core_threads;

    // 保留统计用的基础分配比例（仅用于日志/分析，不控制线程角色）
    base_inter_count_ = std::max<size_t>(1, core_threads / 5);
    base_intra_count_ = core_threads - base_inter_count_;

    // 重置计数器
    pending_inter_tasks_.store(0, std::memory_order_relaxed);
    pending_intra_tasks_.store(0, std::memory_order_relaxed);
}

void bitmap_manager::on_task_completed(task_tag completed_tag) {
    // 仅更新待处理任务计数，不做角色切换
    if (completed_tag == task_tag::INTER_OP) {
        pending_inter_tasks_.fetch_sub(1, std::memory_order_relaxed);
    } else {
        pending_intra_tasks_.fetch_sub(1, std::memory_order_relaxed);
    }
}

void bitmap_manager::on_task_submitted(task_tag submitted_tag) {
    // 仅更新待处理任务计数
    if (submitted_tag == task_tag::INTER_OP) {
        pending_inter_tasks_.fetch_add(1, std::memory_order_relaxed);
    } else {
        pending_intra_tasks_.fetch_add(1, std::memory_order_relaxed);
    }
}

int bitmap_manager::decide_subtask_count(int out_channels) const {
    // 基础切片数：每 core_threads 个输出通道至少一个切片（每线程一个切片）
    int base_slices = std::max(1, static_cast<int>((out_channels + core_threads_ - 1) / core_threads_));

    // 当 intra 堆积过多时减少切片数，避免池队列过深
    size_t intra_pending = pending_intra_tasks_.load(std::memory_order_relaxed);
    size_t core = core_threads_;

    if (intra_pending > core * 4) {
        // 堆积严重：减少到一半的切片数
        return std::max(1, base_slices / 2);
    } else if (intra_pending > core * 2) {
        // 中度堆积：减少 25%
        return std::max(1, base_slices * 3 / 4);
    }

    return base_slices;
}

} // namespace core
} // namespace network
} // namespace AI
