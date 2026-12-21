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
//
// T1 编译期关闭通道：MYLIB_PERF_FENCE_STATS=0 时本 TU 的**记账侧**整体消失
// （无原子、无线程局部 kind、无 steady_clock）；getter / reset 保留为恒 0 的
// 空实现，保证既有测试与 AI telemetry 的引用照旧编译链接。缺省为 1（既有口径），
// 理由见 include/rhi/types.h 的同名段落。

#include "rhi/types.h"

#if MYLIB_PERF_FENCE_STATS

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

// T2-A B4：执行线程 0 超时轮询（次数/µs）与投递方等待墙钟（µs，按 kind）
std::atomic<uint64_t> g_fence_poll_count{0};
std::atomic<uint64_t> g_fence_poll_us{0};
std::atomic<uint64_t> g_fence_poster_wait_us_total{0};
std::atomic<uint64_t> g_fence_poster_wait_us_by_kind[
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

void add_fence_poll_sample(uint64_t us) {
    g_fence_poll_count.fetch_add(1, std::memory_order_relaxed);
    g_fence_poll_us.fetch_add(us, std::memory_order_relaxed);
}

uint64_t fence_poll_count() {
    return g_fence_poll_count.load(std::memory_order_relaxed);
}

uint64_t fence_poll_us() {
    return g_fence_poll_us.load(std::memory_order_relaxed);
}

uint64_t fence_poll_ms() {
    return fence_poll_us() / 1000;
}

void add_fence_poster_wait_us(fence_wait_kind kind, uint64_t us) {
    g_fence_poster_wait_us_by_kind[kind_index(kind)].fetch_add(us, std::memory_order_relaxed);
    g_fence_poster_wait_us_total.fetch_add(us, std::memory_order_relaxed);
}

uint64_t fence_poster_wait_us() {
    return g_fence_poster_wait_us_total.load(std::memory_order_relaxed);
}

uint64_t fence_poster_wait_us(fence_wait_kind kind) {
    return g_fence_poster_wait_us_by_kind[kind_index(kind)].load(std::memory_order_relaxed);
}

uint64_t fence_poster_wait_ms() {
    return fence_poster_wait_us() / 1000;
}

uint64_t fence_poster_wait_ms(fence_wait_kind kind) {
    return fence_poster_wait_us(kind) / 1000;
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
    // T2-A B4：轮询与投递方等待一并复位（同一测量段语义）
    g_fence_poll_count.store(0, std::memory_order_relaxed);
    g_fence_poll_us.store(0, std::memory_order_relaxed);
    g_fence_poster_wait_us_total.store(0, std::memory_order_relaxed);
    for (auto& c : g_fence_poster_wait_us_by_kind) {
        c.store(0, std::memory_order_relaxed);
    }
    // 与计数一并复位：避免上一段测量残留的 kind 污染下一段
    g_current_kind = fence_wait_kind::other;
}

}  // namespace rhi

#else  // !MYLIB_PERF_FENCE_STATS —— 关闭态：记账侧整体消失，接口保留为恒 0

namespace rhi {

void note_fence_wait() {}
void note_fence_wait(fence_wait_kind) {}
void add_fence_wait_us(fence_wait_kind, uint64_t) {}
void add_fence_poll_sample(uint64_t) {}
uint64_t fence_poll_count() { return 0; }
uint64_t fence_poll_us() { return 0; }
uint64_t fence_poll_ms() { return 0; }
void add_fence_poster_wait_us(fence_wait_kind, uint64_t) {}
uint64_t fence_poster_wait_us() { return 0; }
uint64_t fence_poster_wait_us(fence_wait_kind) { return 0; }
uint64_t fence_poster_wait_ms() { return 0; }
uint64_t fence_poster_wait_ms(fence_wait_kind) { return 0; }
void set_current_fence_wait_kind(fence_wait_kind) {}
fence_wait_kind current_fence_wait_kind() { return fence_wait_kind::other; }

uint64_t fence_wait_count() { return 0; }
uint64_t fence_wait_count(fence_wait_kind) { return 0; }
uint64_t fence_wait_us() { return 0; }
uint64_t fence_wait_us(fence_wait_kind) { return 0; }
uint64_t fence_wait_ms() { return 0; }
uint64_t fence_wait_ms(fence_wait_kind) { return 0; }
void reset_fence_wait_count() {}

}  // namespace rhi

#endif  // MYLIB_PERF_FENCE_STATS
