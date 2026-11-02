// intraop_parallel.cpp - 算子内多线程内核的公共块执行器（T4b）
//
// 实现要点见头文件。本文件只放「需要线程池与原子计数」的部分（避免公共头把
// runtime/thread_pool.hpp 拉进算子头文件，也保证动态库下计数只有一份实例）。

#include "AI/neural_network/core/intraop_parallel.h"
#include "AI/neural_network/core/gemm.h"   // intraop_subtask_scope（线程局部提示）

#include "runtime/thread_pool.hpp"
#include "message/print.hpp"

#include <atomic>
#include <cstdlib>
#include <vector>

namespace AI::neural_network::core {

namespace {

constexpr size_t kKindCount = static_cast<size_t>(intraop_op_kind::kinds);

std::atomic<uint64_t> g_parallel_calls[kKindCount]{};
std::atomic<uint64_t> g_fallback_calls[kKindCount]{};
std::atomic<uint64_t> g_fallback_in_pool[kKindCount]{};
std::atomic<uint64_t> g_peak_blocks[kKindCount]{};

inline size_t kind_index(intraop_op_kind kind) {
    const size_t i = static_cast<size_t>(kind);
    return (i < kKindCount) ? i : 0;
}

void note_parallel(intraop_op_kind kind, int blocks) {
    const size_t i = kind_index(kind);
    g_parallel_calls[i].fetch_add(1, std::memory_order_relaxed);
    uint64_t peak = g_peak_blocks[i].load(std::memory_order_relaxed);
    const uint64_t want = static_cast<uint64_t>(blocks);
    while (want > peak &&
           !g_peak_blocks[i].compare_exchange_weak(peak, want, std::memory_order_relaxed)) {
    }
}

void note_fallback(intraop_op_kind kind, intraop_fallback reason) {
    const size_t i = kind_index(kind);
    g_fallback_calls[i].fetch_add(1, std::memory_order_relaxed);
    if (reason == intraop_fallback::in_pool_task) {
        g_fallback_in_pool[i].fetch_add(1, std::memory_order_relaxed);
    }
}

// 故障回退 env：MYLIB_INTRAOP=0 关闭算子内多线程内核（MYLIB_GEMM_MT 同款，不进
// TrainConfig 面）。首次调用读取一次并缓存（进程级不变）。关闭后算子走与 V1 完全
// 相同的单线程路径（hint 仍在，gemm 仍可走 gemm_mt 的 M 行块）。
bool intraop_env_flag() {
    static const bool enabled = []() {
        const char* e = std::getenv("MYLIB_INTRAOP");
        return !(e != nullptr && e[0] == '0');
    }();
    return enabled;
}

} // namespace

const char* intraop_fallback_name(intraop_fallback reason) {
    switch (reason) {
        case intraop_fallback::none:          return "none";
        case intraop_fallback::hint_off:      return "hint_off";
        case intraop_fallback::env_off:       return "env_off";
        case intraop_fallback::in_pool_task:  return "in_pool_task";
        case intraop_fallback::pool_uninit:   return "pool_uninit";
        case intraop_fallback::too_small:     return "too_small";
        case intraop_fallback::submit_failed: return "submit_failed";
        default:                              return "unknown";
    }
}

bool intraop_env_enabled() {
    return intraop_env_flag();
}

int choose_intraop_blocks(long long total_units, long long min_units_per_block, int hint) {
    if (hint <= 1 || total_units <= 0) return 1;
    const long long min_units = (min_units_per_block > 0) ? min_units_per_block : 1;
    const long long want = total_units / min_units;
    if (want <= 1) return 1;
    if (want > static_cast<long long>(hint)) return hint;
    return static_cast<int>(want);
}

intraop_run_report run_intraop_blocks(int blocks, int block_hint, intraop_op_kind kind,
                                      intraop_block_fn fn, void* ctx) {
    intraop_run_report report;
    if (!fn) {
        report.blocks = 1;
        report.reason = intraop_fallback::too_small;
        note_fallback(kind, report.reason);
        return report;
    }

    if (blocks < 1) blocks = 1;

    // ── 退化判据（顺序：工作粒度 → 配置 → 死锁防护 → 环境可用性）──
    if (blocks < 2) {
        report.reason = intraop_fallback::too_small;
        note_fallback(kind, report.reason);
        intraop_subtask_scope hint(block_hint);   // 与并行块体同口径（块内不再并行）
        fn(ctx, 0, blocks);
        return report;
    }
    if (!intraop_env_flag()) {
        report.reason = intraop_fallback::env_off;
        note_fallback(kind, report.reason);
        intraop_subtask_scope hint(block_hint);
        fn(ctx, 0, blocks);
        return report;
    }
    if (::runtime::in_pool_task()) {
        // 硬约束：池任务内再「提交 + 同步等待」会过载甚至死锁（worker 占线等待、
        // 新任务无人消化）。此处退化为单线程内联执行，并计入观测计数——**不允许**
        // 改成「投池不等待」：块体是纯输出写，但调用方在本函数返回后立刻要用全部
        // 块的结果（conv2d 输出 / pooling 输出），不等待就会读到未写完的缓冲。
        report.reason = intraop_fallback::in_pool_task;
        note_fallback(kind, report.reason);
        intraop_subtask_scope hint(block_hint);
        fn(ctx, 0, blocks);
        return report;
    }
    auto& pool = ::runtime::get_pool();
    if (!pool.is_initialized()) {
        report.reason = intraop_fallback::pool_uninit;
        note_fallback(kind, report.reason);
        intraop_subtask_scope hint(block_hint);
        fn(ctx, 0, blocks);
        return report;
    }

    // ── 派发：块 1..blocks-1 投池，块 0 由调用线程自己干（work-sharing）──
    // 每个块任务入口都重新置位线程局部 intra-op 提示（block_hint）：池 worker 看不到
    // 调用线程的提示；若块体内再调 core::gemm()，不置位会「静默丢并行度」或「双层并行」。
    std::vector<::runtime::task_token<void>> tokens;
    tokens.reserve(static_cast<size_t>(blocks - 1));
    size_t submitted = 0;
    bool submit_failed = false;
    try {
        for (int b = 1; b < blocks; ++b) {
            tokens.push_back(pool.submit([b, block_hint, fn, ctx]() {
                intraop_subtask_scope hint(block_hint);
                fn(ctx, b, b + 1);
            }));
            ++submitted;
        }
    } catch (...) {
        // 派发中途失败：已入队任务不可取消 ⇒ 先记下，稍后一并收割（防 worker 仍引用
        // 调用方栈上上下文时栈展开悬垂），未入队块由调用线程内联补做。
        submit_failed = true;
    }

    {
        intraop_subtask_scope hint(block_hint);
        fn(ctx, 0, 1);
    }

    for (size_t i = 0; i < submitted; ++i) {
        try {
            tokens[i].get();
        } catch (...) {
            // 块体不抛（纯算术 + 写自有切片）；这里只兜住 promise 异常，避免二次抛出
        }
    }
    for (int b = static_cast<int>(submitted) + 1; b < blocks; ++b) {
        intraop_subtask_scope hint(block_hint);
        fn(ctx, b, b + 1);
    }

    if (submit_failed) {
        report.blocks = static_cast<int>(submitted) + 1;
        report.reason = intraop_fallback::submit_failed;
        note_fallback(kind, report.reason);
        return report;
    }

    report.blocks = blocks;
    report.reason = intraop_fallback::none;
    note_parallel(kind, blocks);
    return report;
}

intraop_op_stats get_intraop_op_stats(intraop_op_kind kind) {
    const size_t i = kind_index(kind);
    intraop_op_stats s;
    s.parallel_calls = g_parallel_calls[i].load(std::memory_order_relaxed);
    s.fallback_calls = g_fallback_calls[i].load(std::memory_order_relaxed);
    s.fallback_in_pool = g_fallback_in_pool[i].load(std::memory_order_relaxed);
    s.peak_blocks = g_peak_blocks[i].load(std::memory_order_relaxed);
    return s;
}

void reset_intraop_op_stats() {
    for (size_t i = 0; i < kKindCount; ++i) {
        g_parallel_calls[i].store(0, std::memory_order_relaxed);
        g_fallback_calls[i].store(0, std::memory_order_relaxed);
        g_fallback_in_pool[i].store(0, std::memory_order_relaxed);
        g_peak_blocks[i].store(0, std::memory_order_relaxed);
    }
}

} // namespace AI::neural_network::core
