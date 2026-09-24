// fence_wait_counter.cpp - RHI fence wait 观测计数（N3 + R5 分项）
//
// 纯计数：DX12 wait_for_queue 与 GL submit_and_wait（glFinish）各埋一次 note；
// 不参与任何控制流。
//
// R5 分项：线程局部当前 kind（默认 other），调用方经 fence_wait_kind_guard 标注
// 批尾 / 传输区间；note_fence_wait() 按当前 kind 入桶，同时累计总计。

#include "rhi/types.h"

#include <atomic>

namespace rhi {

namespace {
std::atomic<uint64_t> g_fence_wait_total{0};
std::atomic<uint64_t> g_fence_wait_by_kind[
    static_cast<int>(fence_wait_kind::count)] = {};

// 线程局部当前 kind（guard 设置；未标注 = other）
thread_local fence_wait_kind g_current_kind = fence_wait_kind::other;

int kind_index(fence_wait_kind kind) {
    const int i = static_cast<int>(kind);
    return (i >= 0 && i < static_cast<int>(fence_wait_kind::count)) ? i
           : static_cast<int>(fence_wait_kind::other);
}
}  // namespace

void note_fence_wait() {
    note_fence_wait(g_current_kind);
}

void note_fence_wait(fence_wait_kind kind) {
    g_fence_wait_by_kind[kind_index(kind)].fetch_add(1, std::memory_order_relaxed);
    g_fence_wait_total.fetch_add(1, std::memory_order_relaxed);
}

void set_current_fence_wait_kind(fence_wait_kind kind) {
    g_current_kind = kind;
}

fence_wait_kind current_fence_wait_kind() {
    return g_current_kind;
}

uint64_t fence_wait_count() {
    return g_fence_wait_total.load(std::memory_order_relaxed);
}

uint64_t fence_wait_count(fence_wait_kind kind) {
    return g_fence_wait_by_kind[kind_index(kind)].load(std::memory_order_relaxed);
}

void reset_fence_wait_count() {
    g_fence_wait_total.store(0, std::memory_order_relaxed);
    for (auto& c : g_fence_wait_by_kind) {
        c.store(0, std::memory_order_relaxed);
    }
    // 与计数一并复位：避免上一段测量残留的 kind 污染下一段
    g_current_kind = fence_wait_kind::other;
}

}  // namespace rhi
