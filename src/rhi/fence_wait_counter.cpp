// fence_wait_counter.cpp - RHI fence wait 观测计数（N3）
//
// 纯计数：DX12 wait_for_queue 与 GL submit_and_wait（glFinish）各埋一次 note；
// 不参与任何控制流。

#include "rhi/types.h"

#include <atomic>

namespace rhi {

namespace {
std::atomic<uint64_t> g_fence_wait_count{0};
}

void note_fence_wait() {
    g_fence_wait_count.fetch_add(1, std::memory_order_relaxed);
}

uint64_t fence_wait_count() {
    return g_fence_wait_count.load(std::memory_order_relaxed);
}

void reset_fence_wait_count() {
    g_fence_wait_count.store(0, std::memory_order_relaxed);
}

}  // namespace rhi
