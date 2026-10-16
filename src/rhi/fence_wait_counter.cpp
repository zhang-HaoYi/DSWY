// fence_wait_counter.cpp - RHI fence wait 观测计数（N3 + R5 分项）+ T5-R0 耗时累计
//
// 纯计数：DX12 wait_for_queue 与 GL submit_and_wait（glFinish）各埋一次 note；
// 不参与任何控制流。
//
// R5 分项：线程局部当前 kind（默认 other），调用方经 fence_wait_kind_guard 标注
// 批尾 / 传输区间；note_fence_wait() 按当前 kind 入桶，同时累计总计。
//
// T5-R0 耗时累计（旁边加，次数口径零改动）：各记账点在 note_fence_wait() 之后
// 套 fence_wait_elapsed（RAII），析构时按同一次的 kind 把等待墙钟以 µs 入桶；
// 内部存 µs（亚毫秒×数千次若逐次截断 ms 会系统性丢量），读接口提供 us/ms 两种。

#include "rhi/types.h"

#include <atomic>

namespace rhi {

namespace {
std::atomic<uint64_t> g_fence_wait_total{0};
std::atomic<uint64_t> g_fence_wait_by_kind[
    static_cast<int>(fence_wait_kind::count)] = {};

// T5-R0：与计数同桶结构的耗时累计（µs；relaxed 原子，观测用途足够）
std::atomic<uint64_t> g_fence_wait_us_total{0};
std::atomic<uint64_t> g_fence_wait_us_by_kind[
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

// T5-R0：在次数记账旁追加该次等待的耗时（fence_wait_elapsed 析构调用）
void add_fence_wait_us(fence_wait_kind kind, uint64_t us) {
    g_fence_wait_us_by_kind[kind_index(kind)].fetch_add(us, std::memory_order_relaxed);
    g_fence_wait_us_total.fetch_add(us, std::memory_order_relaxed);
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

uint64_t fence_wait_us() {
    return g_fence_wait_us_total.load(std::memory_order_relaxed);
}

uint64_t fence_wait_us(fence_wait_kind kind) {
    return g_fence_wait_us_by_kind[kind_index(kind)].load(std::memory_order_relaxed);
}

uint64_t fence_wait_ms() {
    return fence_wait_us() / 1000;
}

uint64_t fence_wait_ms(fence_wait_kind kind) {
    return fence_wait_us(kind) / 1000;
}

void reset_fence_wait_count() {
    g_fence_wait_total.store(0, std::memory_order_relaxed);
    for (auto& c : g_fence_wait_by_kind) {
        c.store(0, std::memory_order_relaxed);
    }
    // 与计数一并复位：耗时与计数属同一测量段语义（T5-R0；漏清会跨段残留）
    g_fence_wait_us_total.store(0, std::memory_order_relaxed);
    for (auto& c : g_fence_wait_us_by_kind) {
        c.store(0, std::memory_order_relaxed);
    }
    // 与计数一并复位：避免上一段测量残留的 kind 污染下一段
    g_current_kind = fence_wait_kind::other;
}

}  // namespace rhi
