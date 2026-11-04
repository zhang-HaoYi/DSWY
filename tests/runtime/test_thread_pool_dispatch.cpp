/**
 * @file test_thread_pool_dispatch.cpp
 * @brief runtime 线程池：位图分层定向投递（T3）
 *
 * 覆盖：
 *   1. 16C32T + 32 个「阻塞在闸门上」的任务：按提交序采样物理核，断言前 16 个
 *      落在 16 个互不相同的物理核、第 17~32 个依次落在对应核的 SMT 兄弟上；
 *      槽位满/空时分层统计（stats）应为 tier1=16、tier2=16、overflow=0
 *   2. 忙池提交不阻塞：32 个核心线程全被闸门任务占住时提交 1e6 个轻量任务，
 *      提交循环计时（断言无异常、无超时、submitted==executed 对账；
 *      这 1e6 个任务应全部走溢出 FIFO：stats().overflow == 1e6）
 *   3. shut_down 边提交边关：多个提交线程持续提交，主线程关闭；断言无挂起
 *      （有界耗时 + 看门狗）且 submitted == executed + stats().dropped
 *   3b. 真并发关闭（T3 B1 测试面）：提交线程在关闭全程持续提交、主线程 shut_down；
 *      只断言不崩、30 s 看门狗内返回、关闭后可再次 init + submit（不做精确对账：
 *      stop_ 置位后接受的任务不保证执行，关闭时计入 dropped）
 *   4. enable_affinity=false：位图不可用、stats 全零，提交/扩容/关闭行为与
 *      改造前的共享队列路径一致（现有 4 个 legacy 用例另由 test_thread_pool_lightweight 覆盖）
 *   5. in_pool_task 嵌套回退（池内提交 + 同步等待不死锁）：32 个外层任务各提交
 *      一个嵌套任务并自旋等待，靠「无空闲核心线程 → 扩容临时线程」收口
 *
 * 说明：物理核序列采样依赖 GetCurrentProcessorNumber（Windows；非 Windows
 * 只打印「不可用」并跳过 16C32T 专属断言；其它非「每核 2 LP 均质单组」拓扑
 * 按 host_supports_affinity() 打印并跳过亲和性断言）。其余用例跨平台可跑。
 */

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include "debug/test.hpp"
#include "runtime/device/cpu_topology.hpp"
#include "runtime/thread_pool.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

using steady_clock_t = std::chrono::steady_clock;

runtime::thread_pool& pool() {
    return runtime::thread_pool::get_instance();
}

// 单例可重复 init：用例开始时确保池已关闭
void reset_pool_state() {
    if (pool().is_initialized()) {
        pool().shut_down();
    }
}

bool wait_until(const std::function<bool()>& predicate, int timeout_ms = 5000) {
    const auto deadline = steady_clock_t::now() + std::chrono::milliseconds(timeout_ms);
    while (!predicate()) {
        if (steady_clock_t::now() > deadline) {
            return false;
        }
        std::this_thread::yield();
    }
    return true;
}

// 本机是否 16C32T 单处理器组均质机（T3 物理核序列断言的锚定口径）
bool is_host_16c32t(const runtime::device::cpu_topology& topo) {
    return topo.valid && topo.logical_threads == 32 && topo.physical_cores == 16 &&
           topo.processor_groups == 1 && !topo.heterogeneous;
}

// 组内 LP 下标 → 物理核编号（只在 group 0 上查；16C32T 单组机）
int core_of_lp(const runtime::device::cpu_topology& topo, std::uint32_t lp) {
    for (const auto& core : topo.cores) {
        if (core.group != 0) continue;
        for (const std::uint32_t value : core.lps) {
            if (value == lp) return static_cast<int>(core.core_id);
        }
    }
    return -1;
}

#if defined(_WIN32)
std::uint32_t current_lp() {
    return static_cast<std::uint32_t>(::GetCurrentProcessorNumber());
}
#else
std::uint32_t current_lp() {
    return 0u;
}
#endif

// 本机是否「每物理核 2 个 LP 的均质单组机」——定向投递/亲和性断言的锚定口径。
// 非该口径（非 Windows、拓扑失败、异构、组数>1、LP 数!=2×物理核）时相关断言打印并跳过。
bool host_supports_affinity(const runtime::device::cpu_topology& topo) {
    return topo.valid && topo.processor_groups == 1 && !topo.heterogeneous &&
           topo.logical_threads == 2 * topo.physical_cores && topo.physical_cores > 0;
}

std::string cores_to_string(const std::vector<int>& cores) {
    std::string text;
    for (std::size_t index = 0; index < cores.size(); ++index) {
        text += std::to_string(cores[index]);
        if (index + 1 < cores.size()) text += index + 1 == 16 ? " | " : ",";
    }
    return text;
}

// 有界看门狗：shut_down/嵌套用例若异常挂起，超时后直接失败退出（避免测试进程永久挂住）
class watchdog {
public:
    explicit watchdog(std::chrono::milliseconds timeout, const char* label)
        : thread_([this, timeout, label]() {
              std::unique_lock<std::mutex> lock(mutex_);
              if (!cv_.wait_for(lock, timeout, [this]() { return done_; })) {
                  std::printf("\n[WATCHDOG] %s 超过 %lld ms 未返回，判定挂起（FAIL）\n", label,
                              static_cast<long long>(timeout.count()));
                  std::fflush(stdout);
                  std::_Exit(2);
              }
          }) {}

    ~watchdog() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            done_ = true;
        }
        cv_.notify_all();
        thread_.join();
    }

private:
    std::mutex mutex_;
    std::condition_variable cv_;
    bool done_ = false;
    std::thread thread_;
};

}  // namespace

// ==============================================================================
// 1. 提交序前 16 个任务落在 16 个不同物理核、第 17 起落 SMT 兄弟
// ==============================================================================
DEBUG_TEST(thread_pool_dispatch, first_sixteen_distinct_physical_cores) {
    reset_pool_state();
    const runtime::device::cpu_topology topo = runtime::device::query_topology();
    const bool anchored = is_host_16c32t(topo);
    if (!anchored) {
        std::printf("\n[DISPATCH] 非 16C32T 均质机（logical=%u physical=%u groups=%u hetero=%d），"
                    "跳过 16 核/SMT 兄弟专属断言，仅验证功能\n",
                    static_cast<unsigned>(topo.logical_threads),
                    static_cast<unsigned>(topo.physical_cores),
                    static_cast<unsigned>(topo.processor_groups),
                    topo.heterogeneous ? 1 : 0);
    }

    // allow_expand=false：保证 32 个阻塞任务全部由 32 个核心线程接住，无临时线程干扰
    pool().init(32, false, 0);
    const std::size_t workers = pool().core_threads();
    std::printf("\n[DISPATCH] core_threads=%zu max_threads=%zu affinity_enabled=%d usable=%u "
                "lp_order=%zu\n",
                pool().core_threads(), pool().max_threads(),
                pool().affinity_enabled() ? 1 : 0,
                static_cast<unsigned>(pool().usable_core_threads()),
                pool().bitmap().lp_order.size());

    const std::size_t task_count = workers;  // 16C32T 上 = 32
    std::vector<std::atomic<std::uint32_t>> task_lp(task_count);
    for (auto& value : task_lp) value.store(0xFFFFFFFFu);

    std::atomic<std::size_t> entered{ 0 };
    std::atomic<std::size_t> done{ 0 };
    std::atomic<bool> released{ false };
    std::mutex gate_mutex;
    std::condition_variable gate_cv;

    for (std::size_t i = 0; i < task_count; ++i) {
        pool().submit_lightweight([&, i]() {
            task_lp[i].store(current_lp());
            entered.fetch_add(1, std::memory_order_acq_rel);
            {
                std::unique_lock<std::mutex> lock(gate_mutex);
                gate_cv.wait(lock, [&released]() { return released.load(std::memory_order_acquire); });
            }
            done.fetch_add(1, std::memory_order_acq_rel);
        });
    }
    const bool all_entered = wait_until([&entered, task_count]() {
        return entered.load(std::memory_order_acquire) == task_count;
    }, 5000);
    DEBUG_EXPECT_TRUE(all_entered);

    // 任务都在闸门上阻塞：此刻按提交序采样到的物理核序列就是「定向投递落点」
    std::vector<int> cores(task_count, -1);
    for (std::size_t i = 0; i < task_count; ++i) {
        const std::uint32_t lp = task_lp[i].load(std::memory_order_acquire);
        cores[i] = core_of_lp(topo, lp);
    }
    std::printf("[DISPATCH] 提交序前 %zu 个任务的物理核序列: %s\n", task_count,
                cores_to_string(cores).c_str());
    std::printf("[DISPATCH] 各层命中: tier1=%llu tier2=%llu overflow=%llu\n",
                static_cast<unsigned long long>(pool().stats().tier1),
                static_cast<unsigned long long>(pool().stats().tier2),
                static_cast<unsigned long long>(pool().stats().overflow));

    const runtime::thread_pool::dispatch_stats stats = pool().stats();
    if (pool().affinity_enabled())
        DEBUG_EXPECT_EQ(stats.overflow, 0ull);

    if (anchored && task_count == 32) {
        // 前 16 个任务：16 个互不相同的物理核
        std::set<int> first_half(cores.begin(), cores.begin() + 16);
        DEBUG_EXPECT_EQ(first_half.size(), static_cast<std::size_t>(16));
        DEBUG_EXPECT_EQ(first_half.count(-1), static_cast<std::size_t>(0));
        // 第 17~32 个：依次落在对应核的 SMT 兄弟上（严格配对）
        std::size_t paired = 0;
        for (std::size_t i = 0; i < 16; ++i) {
            if (cores[i] >= 0 && cores[i + 16] == cores[i]) ++paired;
            else {
                std::printf("[DISPATCH] 第 %zu 与第 %zu 个任务未配成同核：%d vs %d\n", i, i + 16,
                            cores[i], cores[i + 16]);
            }
        }
        DEBUG_EXPECT_EQ(paired, static_cast<std::size_t>(16));
        std::set<int> second_half(cores.begin() + 16, cores.end());
        DEBUG_EXPECT_TRUE(second_half == first_half);
        // 定向投递应完整命中两层，一个都不落溢出
        DEBUG_EXPECT_EQ(stats.tier1, 16ull);
        DEBUG_EXPECT_EQ(stats.tier2, 16ull);
    }

    // 放开闸门：全部完成
    released.store(true, std::memory_order_release);
    gate_cv.notify_all();
    DEBUG_EXPECT_TRUE(wait_until([&done, task_count]() {
        return done.load(std::memory_order_acquire) == task_count;
    }, 10000));
    DEBUG_EXPECT_EQ(done.load(), task_count);
    pool().shut_down();
}

// ==============================================================================
// 2. 忙池（核心线程全忙）提交 1e6 个轻量任务：不阻塞、不丢任务
// ==============================================================================
DEBUG_TEST(thread_pool_dispatch, busy_pool_submit_million) {
    reset_pool_state();
    const std::size_t threads =
        std::max<std::size_t>(1, static_cast<std::size_t>(runtime::device::logical_thread_count()));
    // allow_expand=false：核心线程全忙时 1e6 任务只能走溢出 FIFO，提交路径必须不阻塞
    pool().init(threads, false, 0);
    if (!host_supports_affinity(runtime::device::query_topology())) {
        std::printf("\n[DISPATCH-BUSY] 非「每核 2 LP 均质单组」口径，跳过忙池定向投递断言\n");
        pool().shut_down();
        return;
    }
    DEBUG_EXPECT_TRUE(pool().affinity_enabled());

    std::atomic<std::size_t> entered{ 0 };
    std::atomic<std::size_t> executed{ 0 };
    std::atomic<bool> released{ false };
    std::mutex gate_mutex;
    std::condition_variable gate_cv;

    // 先把所有核心线程用闸门任务占满
    for (std::size_t i = 0; i < threads; ++i) {
        pool().submit_lightweight([&]() {
            entered.fetch_add(1, std::memory_order_acq_rel);
            {
                std::unique_lock<std::mutex> lock(gate_mutex);
                gate_cv.wait(lock, [&released]() { return released.load(std::memory_order_acquire); });
            }
            executed.fetch_add(1, std::memory_order_acq_rel);
        });
    }
    DEBUG_EXPECT_TRUE(wait_until([&entered, threads]() {
        return entered.load(std::memory_order_acquire) == threads;
    }, 5000));
    const runtime::thread_pool::dispatch_stats before = pool().stats();

    constexpr std::size_t kTasks = 1'000'000;
    std::atomic<std::size_t> accepted{ 0 };
    bool submit_failed = false;
    std::string failure_message;
    const auto submit_begin = steady_clock_t::now();
    try {
        for (std::size_t i = 0; i < kTasks; ++i) {
            pool().submit_lightweight([&executed]() { executed.fetch_add(1, std::memory_order_acq_rel); });
            accepted.fetch_add(1, std::memory_order_relaxed);
        }
    } catch (const std::exception& e) {
        submit_failed = true;
        failure_message = e.what();
    } catch (...) {
        submit_failed = true;
        failure_message = "非 std::exception";
    }
    const double submit_ms =
        std::chrono::duration<double, std::milli>(steady_clock_t::now() - submit_begin).count();
    std::printf("\n[DISPATCH-BUSY] 忙池提交 %zu 个轻量任务耗时 %.2f ms（%.1f ns/任务），异常=%d%s\n",
                kTasks, submit_ms, submit_ms * 1'000'000.0 / static_cast<double>(kTasks),
                submit_failed ? 1 : 0, submit_failed ? ("：" + failure_message).c_str() : "");

    DEBUG_EXPECT_FALSE(submit_failed);
    DEBUG_EXPECT_EQ(accepted.load(), kTasks);
    // 不阻塞：32 个核全忙时 1e6 次提交只做「扫候选 + 入溢出队列」，远达不到 10 s
    DEBUG_EXPECT_LT(submit_ms, 10000.0);
    const runtime::thread_pool::dispatch_stats after_submit = pool().stats();
    std::printf("[DISPATCH-BUSY] 提交阶段各层命中: tier1=%llu tier2=%llu overflow=%llu\n",
                static_cast<unsigned long long>(after_submit.tier1),
                static_cast<unsigned long long>(after_submit.tier2),
                static_cast<unsigned long long>(after_submit.overflow));
    // 核心线程全忙 → 1e6 个全部落溢出（不该有任何定向命中）
    DEBUG_EXPECT_EQ(after_submit.overflow - before.overflow, static_cast<std::uint64_t>(kTasks));
    DEBUG_EXPECT_EQ(after_submit.tier1, before.tier1);
    DEBUG_EXPECT_EQ(after_submit.tier2, before.tier2);

    // 放开闸门：核心线程先把闸门任务跑完，再逐条消化溢出队列
    released.store(true, std::memory_order_release);
    gate_cv.notify_all();
    const std::size_t total = threads + kTasks;
    DEBUG_EXPECT_TRUE(wait_until([&executed, total]() {
        return executed.load(std::memory_order_acquire) == total;
    }, 120000));
    std::printf("[DISPATCH-BUSY] 对账: submitted=%zu executed=%zu dropped=%llu\n", total,
                executed.load(), static_cast<unsigned long long>(pool().stats().dropped));
    DEBUG_EXPECT_EQ(executed.load(), total);
    pool().shut_down();
    DEBUG_EXPECT_EQ(pool().stats().dropped, 0ull);
}

// ==============================================================================
// 3. shut_down 边提交边关：无挂起 + 任务计数对账
// ==============================================================================
DEBUG_TEST(thread_pool_dispatch, shutdown_while_submitting) {
    reset_pool_state();
    const std::size_t threads =
        std::max<std::size_t>(4, static_cast<std::size_t>(runtime::device::logical_thread_count()) / 4);
    pool().init(threads, true, 0);
    if (!host_supports_affinity(runtime::device::query_topology())) {
        std::printf("\n[DISPATCH-SHUTDOWN] 非「每核 2 LP 均质单组」口径，跳过定向投递关闭断言\n");
        pool().shut_down();
        return;
    }
    DEBUG_EXPECT_TRUE(pool().affinity_enabled());

    std::atomic<std::size_t> submitted{ 0 };
    std::atomic<std::size_t> executed{ 0 };
    std::atomic<bool> stop_submit{ false };
    std::atomic<int> in_submit{ 0 };
    std::vector<std::thread> submitters;
    constexpr int kSubmitters = 4;

    for (int s = 0; s < kSubmitters; ++s) {
        submitters.emplace_back([&]() {
            while (true) {
                if (stop_submit.load(std::memory_order_acquire)) break;
                in_submit.fetch_add(1, std::memory_order_seq_cst);
                // 进入在飞后立刻复查：主线程置位后不再允许有新的提交开始
                if (stop_submit.load(std::memory_order_seq_cst)) {
                    in_submit.fetch_sub(1, std::memory_order_seq_cst);
                    break;
                }
                try {
                    pool().submit_lightweight([&executed]() { executed.fetch_add(1, std::memory_order_acq_rel); });
                    submitted.fetch_add(1, std::memory_order_acq_rel);
                } catch (const std::runtime_error&) {
                    // 关闭完成后再提交会抛「尚未初始化」：属于关闭边界的正常拒绝，不计入 accepted
                    in_submit.fetch_sub(1, std::memory_order_seq_cst);
                    break;
                }
                in_submit.fetch_sub(1, std::memory_order_seq_cst);
            }
        });
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    // 置位后等在飞提交退出，再关闭：这样「已接受」的任务都发生在关闭前，
    // 计数对账才有确定口径（关闭后才提交的任务本就不保证执行）
    stop_submit.store(true, std::memory_order_seq_cst);
    while (in_submit.load(std::memory_order_seq_cst) != 0) {
        std::this_thread::yield();
    }

    const auto shutdown_begin = steady_clock_t::now();
    {
        watchdog guard(std::chrono::milliseconds(30000), "shut_down（边提交边关）");
        pool().shut_down();
    }
    const double shutdown_ms =
        std::chrono::duration<double, std::milli>(steady_clock_t::now() - shutdown_begin).count();
    for (auto& thread : submitters) thread.join();

    const runtime::thread_pool::dispatch_stats stats = pool().stats();
    std::printf("\n[DISPATCH-SHUTDOWN] 提交线程 %d 个，accepted=%zu executed=%zu dropped=%llu，"
                "shut_down 耗时 %.1f ms（提交阶段 tier1=%llu tier2=%llu overflow=%llu）\n",
                kSubmitters, submitted.load(), executed.load(),
                static_cast<unsigned long long>(stats.dropped), shutdown_ms,
                static_cast<unsigned long long>(stats.tier1),
                static_cast<unsigned long long>(stats.tier2),
                static_cast<unsigned long long>(stats.overflow));

    DEBUG_EXPECT_TRUE(submitted.load() > 0);
    DEBUG_EXPECT_GT(shutdown_ms, 0.0);
    // 无挂起：关闭在 30 s 看门狗内返回（通常远小于 1 s）
    DEBUG_EXPECT_LT(shutdown_ms, 30000.0);
    // 对账：已接受 = 已执行 + 关闭时回收（未执行）
    DEBUG_EXPECT_EQ(executed.load() + stats.dropped, submitted.load());
}

// ==============================================================================
// 3b. 真并发关闭（B1 的测试面）：提交线程持续提交的同时主线程 shut_down
//     —— 不在关闭前停提交，覆盖「扫槽之后落槽 / 数组释放后 CAS / 扩容与
//     temp_workers_ 清理竞态」三类窗口。只硬断言：不崩、30 s 看门狗内返回、
//     关闭后可再次 init 并正常 submit；不做精确对账（stop_ 后接受的任务不保证执行）。
// ==============================================================================
DEBUG_TEST(thread_pool_dispatch, shutdown_true_concurrent) {
    reset_pool_state();
    const std::size_t threads =
        std::max<std::size_t>(4, static_cast<std::size_t>(runtime::device::logical_thread_count()) / 4);
    pool().init(threads, true, 0);
    if (!host_supports_affinity(runtime::device::query_topology())) {
        std::printf("\n[DISPATCH-SHUTDOWN-TRUE] 非「每核 2 LP 均质单组」口径，跳过真并发关闭用例\n");
        pool().shut_down();
        return;
    }
    DEBUG_EXPECT_TRUE(pool().affinity_enabled());

    std::atomic<std::size_t> accepted{ 0 };
    std::atomic<std::size_t> executed{ 0 };
    std::atomic<std::size_t> rejected{ 0 };
    std::atomic<bool> stop_submit{ false };
    std::vector<std::thread> submitters;
    constexpr int kSubmitters = 6;

    // 提交线程持续提交，直到关闭使 submit 抛「尚未初始化」（或测试收尾置位 stop_submit）。
    for (int s = 0; s < kSubmitters; ++s) {
        submitters.emplace_back([&]() {
            while (!stop_submit.load(std::memory_order_acquire)) {
                try {
                    pool().submit_lightweight([&executed]() { executed.fetch_add(1, std::memory_order_relaxed); });
                    accepted.fetch_add(1, std::memory_order_relaxed);
                } catch (const std::runtime_error&) {
                    rejected.fetch_add(1, std::memory_order_relaxed);
                    break;
                } catch (...) {
                    rejected.fetch_add(1, std::memory_order_relaxed);
                    break;
                }
            }
        });
    }

    // 先让提交真正跑起来，再在「提交仍在进行」时关闭
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const auto shutdown_begin = steady_clock_t::now();
    {
        watchdog guard(std::chrono::milliseconds(30000), "shut_down（真并发关闭）");
        pool().shut_down();
    }
    const double shutdown_ms =
        std::chrono::duration<double, std::milli>(steady_clock_t::now() - shutdown_begin).count();
    stop_submit.store(true, std::memory_order_release);
    for (auto& thread : submitters) thread.join();

    const runtime::thread_pool::dispatch_stats stats = pool().stats();
    std::printf("\n[DISPATCH-SHUTDOWN-TRUE] 提交线程 %d 个持续提交中关闭：accepted=%zu executed=%zu "
                "rejected(关闭后)=%zu dropped=%llu，shut_down 耗时 %.1f ms，关闭后 initialized=%d\n",
                kSubmitters, accepted.load(), executed.load(), rejected.load(),
                static_cast<unsigned long long>(stats.dropped), shutdown_ms,
                pool().is_initialized() ? 1 : 0);

    // 1) 不挂起：看门狗未触发（否则进程已 _Exit(2)），且耗时远小于 30 s
    DEBUG_EXPECT_GT(shutdown_ms, 0.0);
    DEBUG_EXPECT_LT(shutdown_ms, 30000.0);
    // 2) 关闭后状态正确
    DEBUG_EXPECT_FALSE(pool().is_initialized());
    DEBUG_EXPECT_FALSE(pool().affinity_enabled());
    // 2b) P1 边界的 API 断言：关闭返回后提交必须被拒绝（抛「未初始化」），且不得
    //     入队/扩容（stats 不变）。这验证了「在 header 检查之后被抢占的提交线程
    //     恢复后不会在已关闭的池上 push_back 临时线程」的兜底语义。
    {
        const runtime::thread_pool::dispatch_stats before = pool().stats();
        std::atomic<bool> threw{ false };
        std::thread late([&]() {
            try {
                pool().submit_lightweight([]() {});
            } catch (const std::runtime_error&) {
                threw.store(true);
            }
        });
        late.join();
        DEBUG_EXPECT_TRUE(threw.load());
        const runtime::thread_pool::dispatch_stats after = pool().stats();
        DEBUG_EXPECT_EQ(after.dropped, before.dropped);
        DEBUG_EXPECT_EQ(after.overflow, before.overflow);
        DEBUG_EXPECT_EQ(after.tier1, before.tier1);
        DEBUG_EXPECT_EQ(after.tier2, before.tier2);
    }
    // 3) 关闭后池可再次 init 并正常 submit（证明没有残留线程/悬垂槽状态破坏复用）
    pool().init(4, false, 0);
    std::atomic<int> again{ 0 };
    for (int i = 0; i < 16; ++i) {
        pool().submit_lightweight([&again]() { again.fetch_add(1, std::memory_order_relaxed); });
    }
    DEBUG_EXPECT_TRUE(wait_until([&again]() { return again.load() == 16; }, 5000));
    DEBUG_EXPECT_EQ(again.load(), 16);
    pool().shut_down();
    DEBUG_EXPECT_FALSE(pool().is_initialized());
}

// ==============================================================================
// 4. enable_affinity=false：走改造前的共享队列路径（stats 全零）
// ==============================================================================
DEBUG_TEST(thread_pool_dispatch, affinity_disabled_path) {
    reset_pool_state();
    pool().init(8, false, 0, false);

    DEBUG_EXPECT_FALSE(pool().affinity_enabled());
    DEBUG_EXPECT_FALSE(pool().bitmap().valid);
    DEBUG_EXPECT_EQ(pool().usable_core_threads(), 0u);

    constexpr int kLightweight = 2000;
    constexpr int kPromises = 100;
    std::atomic<int> executed{ 0 };
    for (int i = 0; i < kLightweight; ++i) {
        pool().submit_lightweight([&executed]() { executed.fetch_add(1); });
    }
    std::vector<runtime::task_token<int>> tokens;
    tokens.reserve(kPromises);
    for (int i = 0; i < kPromises; ++i) {
        tokens.push_back(pool().submit([i]() { return i; }));
    }
    for (auto& token : tokens) token.wait();

    DEBUG_EXPECT_TRUE(wait_until([&executed]() { return executed.load() == kLightweight; }, 10000));
    DEBUG_EXPECT_EQ(executed.load(), kLightweight);
    const runtime::thread_pool::dispatch_stats stats = pool().stats();
    std::printf("\n[DISPATCH-OFF] affinity_enabled=0 bitmap.valid=0，%d 轻量 + %d promise 任务完成；"
                "stats tier1=%llu tier2=%llu overflow=%llu\n",
                kLightweight, kPromises, static_cast<unsigned long long>(stats.tier1),
                static_cast<unsigned long long>(stats.tier2),
                static_cast<unsigned long long>(stats.overflow));
    DEBUG_EXPECT_EQ(stats.tier1, 0ull);
    DEBUG_EXPECT_EQ(stats.tier2, 0ull);
    DEBUG_EXPECT_EQ(stats.overflow, 0ull);
    pool().shut_down();
}

// ==============================================================================
// 5. in_pool_task 嵌套回退：池内提交 + 同步等待不死锁（靠扩容收口）
// ==============================================================================
DEBUG_TEST(thread_pool_dispatch, nested_in_pool_task) {
    reset_pool_state();
    pool().init();  // 无参：核心线程 = 逻辑线程数，allow_expand=true（max=2×core）
    const std::size_t threads = pool().core_threads();
    if (host_supports_affinity(runtime::device::query_topology()))
        DEBUG_EXPECT_TRUE(pool().affinity_enabled());
    else
        std::printf("\n[DISPATCH-NEST] 非「每核 2 LP 均质单组」口径：跳过 affinity 断言，"
                    "仍验证池内嵌套提交+同步等待不死锁\n");

    std::vector<std::atomic<int>> nested_done(threads);
    for (auto& flag : nested_done) flag.store(0);
    std::atomic<std::size_t> outer_done{ 0 };
    std::atomic<int> nested_success{ 0 };
    std::atomic<int> outer_in_pool_ok{ 0 };
    const int outer_count = static_cast<int>(threads);

    for (int i = 0; i < outer_count; ++i) {
        pool().submit_lightweight([&, i]() {
            if (runtime::in_pool_task()) outer_in_pool_ok.fetch_add(1);
            // 池内提交一个嵌套任务，然后同步等待它完成：32 个外层任务会占满全部核心线程，
            // 嵌套任务只能落溢出 FIFO，必须靠「无空闲核心线程 → 扩容临时线程」收口。
            pool().submit_lightweight([&nested_done, i]() {
                nested_done[static_cast<std::size_t>(i)].store(1, std::memory_order_release);
            });
            const auto deadline = steady_clock_t::now() + std::chrono::seconds(5);
            while (nested_done[static_cast<std::size_t>(i)].load(std::memory_order_acquire) == 0 &&
                   steady_clock_t::now() < deadline) {
                std::this_thread::yield();
            }
            if (nested_done[static_cast<std::size_t>(i)].load(std::memory_order_acquire) != 0) {
                nested_success.fetch_add(1);
            }
            outer_done.fetch_add(1, std::memory_order_acq_rel);
        });
    }

    DEBUG_EXPECT_TRUE(wait_until([&outer_done, outer_count]() {
        return outer_done.load(std::memory_order_acquire) == static_cast<std::size_t>(outer_count);
    }, 20000));
    std::printf("\n[DISPATCH-NEST] 外层任务 %d 个（核心线程 %zu）：in_pool_task 为真 %d 个、"
                "嵌套任务完成 %d 个\n",
                outer_count, threads, outer_in_pool_ok.load(), nested_success.load());
    DEBUG_EXPECT_EQ(outer_done.load(), static_cast<std::size_t>(outer_count));
    DEBUG_EXPECT_EQ(nested_success.load(), outer_count);
    DEBUG_EXPECT_EQ(outer_in_pool_ok.load(), outer_count);
    DEBUG_EXPECT_FALSE(runtime::in_pool_task());
    pool().shut_down();
}

// ==============================================================================
// 主函数
// ==============================================================================
int main(int argc, char** argv) {
    std::printf("=== 线程池位图分层定向投递测试（T3）===\n");
    debug::test::init(&argc, argv);
    const int result = debug::test::run_all_tests();
    std::printf("\n=== 测试完成 ===\n");
    if (pool().is_initialized()) {
        pool().shut_down();
    }
    return result;
}
