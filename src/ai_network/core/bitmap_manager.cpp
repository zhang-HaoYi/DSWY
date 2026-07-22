// bitmap_manager.cpp - 位图管理器实现

#include "AI/network/core/bitmap_manager.h"
#include <algorithm>

namespace AI {
namespace network {
namespace core {

void bitmap_manager::init(size_t core_threads) {
    core_threads_ = core_threads;

    // 静态基础分配：20%用于Inter-op，80%用于Intra-op
    base_inter_count_ = std::max<size_t>(1, core_threads / 5);
    base_intra_count_ = core_threads - base_inter_count_;

    // 初始化线程角色位图
    thread_roles_.clear();
    thread_roles_.reserve(core_threads);
    for (size_t i = 0; i < core_threads; ++i) {
        auto role_ptr = std::make_unique<std::atomic<thread_role>>(thread_role::IDLE);
        if (i < base_intra_count_) {
            // 前base_intra_count_个线程默认为Intra-op
            role_ptr->store(thread_role::INTRA, std::memory_order_relaxed);
        } else {
            // 其余线程默认为Inter-op
            role_ptr->store(thread_role::INTER, std::memory_order_relaxed);
        }
        thread_roles_.push_back(std::move(role_ptr));
    }

    // 重置计数器
    dynamic_inter_count_.store(base_inter_count_, std::memory_order_relaxed);
    dynamic_intra_count_.store(base_intra_count_, std::memory_order_relaxed);
    pending_inter_tasks_.store(0, std::memory_order_relaxed);
    pending_intra_tasks_.store(0, std::memory_order_relaxed);
}

void bitmap_manager::on_task_completed(size_t thread_id, task_tag completed_tag) {
    if (thread_id >= core_threads_) return;
    
    // 更新待处理任务计数
    if (completed_tag == task_tag::INTER_OP) {
        pending_inter_tasks_.fetch_sub(1, std::memory_order_relaxed);
    } else {
        pending_intra_tasks_.fetch_sub(1, std::memory_order_relaxed);
    }
    
    // 事件驱动调整：根据负载动态调整线程角色
    size_t current_inter = pending_inter_tasks_.load(std::memory_order_relaxed);
    size_t current_intra = pending_intra_tasks_.load(std::memory_order_relaxed);
    
    // 如果Inter-op任务堆积，将空闲线程转为Inter-op
    if (current_inter > base_inter_count_ * 2) {
        thread_role current_role = thread_roles_[thread_id]->load(std::memory_order_relaxed);
        if (current_role == thread_role::IDLE || current_role == thread_role::INTRA) {
            thread_roles_[thread_id]->store(thread_role::INTER, std::memory_order_relaxed);
            dynamic_inter_count_.fetch_add(1, std::memory_order_relaxed);
            if (current_role == thread_role::INTRA) {
                dynamic_intra_count_.fetch_sub(1, std::memory_order_relaxed);
            }
        }
    }
    // 如果Intra-op任务堆积，将空闲线程转为Intra-op
    else if (current_intra > base_intra_count_ * 2) {
        thread_role current_role = thread_roles_[thread_id]->load(std::memory_order_relaxed);
        if (current_role == thread_role::IDLE || current_role == thread_role::INTER) {
            thread_roles_[thread_id]->store(thread_role::INTRA, std::memory_order_relaxed);
            dynamic_intra_count_.fetch_add(1, std::memory_order_relaxed);
            if (current_role == thread_role::INTER) {
                dynamic_inter_count_.fetch_sub(1, std::memory_order_relaxed);
            }
        }
    }
}

void bitmap_manager::on_task_submitted(task_tag submitted_tag) {
    // 更新待处理任务计数
    if (submitted_tag == task_tag::INTER_OP) {
        pending_inter_tasks_.fetch_add(1, std::memory_order_relaxed);
    } else {
        pending_intra_tasks_.fetch_add(1, std::memory_order_relaxed);
    }
}

thread_role bitmap_manager::get_role(size_t thread_id) const {
    if (thread_id >= core_threads_) return thread_role::IDLE;
    return thread_roles_[thread_id]->load(std::memory_order_relaxed);
}

size_t bitmap_manager::inter_count() const {
    return dynamic_inter_count_.load(std::memory_order_relaxed);
}

size_t bitmap_manager::intra_count() const {
    return dynamic_intra_count_.load(std::memory_order_relaxed);
}

} // namespace core
} // namespace network
} // namespace AI
