// scheduler.cpp - AI调度器实现（纯策略层）
// 不创建线程，全部任务委托给 thread::pool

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
        // wait_all 已废弃，ai_scheduler 是纯逻辑层，无线程等待
        initialized_ = false;
    }
}

void ai_scheduler::init(size_t core_threads) {
    if (initialized_) return;

    // 检查物理线程池是否已初始化（不自动初始化，由应用层管理）
    auto& pool = thread::get_pool();
    if (!pool.is_initialized()) {
        print(MES::_err, "<AI_SCHEDULER> 错误：物理线程池未初始化，请先调用 thread::get_pool().init()");
        return;
    }

    if (core_threads == 0) {
        core_threads_ = pool.core_threads();
    } else {
        core_threads_ = core_threads;
    }
    if (core_threads_ == 0) core_threads_ = 4; // 默认4个线程

    // 初始化位图管理器（纯负载监控，不控制线程角色）
    bitmap_.init(core_threads_);

    initialized_ = true;
    print(MES::_inf, "<AI_SCHEDULER> 调度器已初始化，物理线程数: {}", core_threads_);
}

void ai_scheduler::wait_all() {
    // 忙等待直到所有 AI 任务完成
    // 所有任务最终会被物理线程池消费，本计数器在任务完成回调中递减
    while (pending_count_.load(std::memory_order_acquire) > 0) {
        std::this_thread::yield();
    }
}

} // namespace core
} // namespace network
} // namespace AI
