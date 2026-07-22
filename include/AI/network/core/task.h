// task.h - AI调度器任务结构体
// 定义任务标签、唯一ID生成器和任务结构体

#pragma once

#include <cstdint>
#include <functional>
#include <atomic>

namespace AI {
namespace network {
namespace core {

// 全局唯一ID生成器
// 使用原子计数器生成全局唯一ID，支持无锁并发访问
class uid_generator {
public:
    static uint64_t next() {
        static std::atomic<uint64_t> counter_{0};
        return counter_.fetch_add(1, std::memory_order_relaxed);
    }
};

// 任务标签枚举
// 区分算子间(Inter-op)和算子内(Intra-op)任务
enum class task_tag : uint8_t {
    INTER_OP = 0,   // 算子间调度任务（网络层级别）
    INTRA_OP = 1,   // 算子内并行任务（GEMM切片等）
};

// AI任务结构体
// 底层线程池不知道Inter/Intra，它只看到std::function<void()>
// uid和tag仅由调度器层使用
struct ai_task {
    uint64_t uid;                    // 全局唯一ID
    task_tag tag;                    // 任务标签
    std::function<void()> func;      // 实际执行函数
    ai_task* parent = nullptr;       // 父任务（用于依赖追踪）

    ai_task(task_tag t, std::function<void()> f)
        : uid(uid_generator::next()), tag(t), func(std::move(f)) {}
};

} // namespace core
} // namespace network
} // namespace AI
