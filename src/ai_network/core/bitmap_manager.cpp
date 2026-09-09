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

    // 重置滑动窗口
    std::lock_guard<std::mutex> lock(window_mutex_);
    for (size_t i = 0; i < WINDOW_SIZE; ++i) {
        pending_history_[i] = 0;
    }
    history_index_ = 0;
    history_sum_ = 0;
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

size_t bitmap_manager::pending_intra_avg() const {
    size_t intra_pending = pending_intra_tasks_.load(std::memory_order_relaxed);

    // 更新滑动窗口（加锁保护非原子成员）
    std::lock_guard<std::mutex> lock(window_mutex_);
    history_sum_ -= pending_history_[history_index_];
    pending_history_[history_index_] = intra_pending;
    history_sum_ += intra_pending;
    history_index_ = (history_index_ + 1) % WINDOW_SIZE;

    return history_sum_ / WINDOW_SIZE;
}

int bitmap_manager::decide_subtask_count(int out_channels, int batch_size, int spatial_size) const {
    // 除零保护：core_threads_ 为 0 时返回 1
    if (core_threads_ == 0) return 1;

    // 1. 基础切片：按核心线程数
    int base_slices = std::max(1, static_cast<int>((out_channels + core_threads_ - 1) / core_threads_));

    // 2. 工作量约束：每个线程至少处理 min_work_per_slice 个元素
    //    低于阈值则减少切片，避免调度开销 > 计算收益
    int total_elements = batch_size * out_channels * spatial_size;
    int min_work_per_slice = static_cast<int>(core_threads_) * 512;  // 每线程最少512个float
    int max_slices = std::max(1, total_elements / min_work_per_slice);

    // 3. 取两者较小值（静态约束结果，用于恢复基准）
    int static_slices = std::min(base_slices, max_slices);
    int slices = static_slices;

    // 4. 滑动窗口平滑：削减用均值（稳），恢复用瞬时值（快）
    size_t intra_pending = pending_intra_tasks_.load(std::memory_order_relaxed);
    size_t core = core_threads_;

    // 削减用均值：平滑波动，避免频繁调整
    size_t avg_pending = pending_intra_avg();
    if (avg_pending > core * 4) {
        slices = std::max(1, slices / 2);
    } else if (avg_pending > core * 2) {
        slices = std::max(1, slices * 3 / 4);
    }

    // 恢复用瞬时值：负载降下来立即恢复到静态约束值
    if (intra_pending <= core) {
        slices = static_slices;
    }

    return slices;
}

} // namespace core
} // namespace network
} // namespace AI
