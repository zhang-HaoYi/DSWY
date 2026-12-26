/**
 * @file test_thread_pool_affinity.cpp
 * @brief runtime 线程池：计算位图 / 主核心上限 / 亲和性绑定 / 退化路径（T2）
 *
 * 覆盖：
 *   1. 16C32T 无参 init：core_threads == 逻辑线程数、max_threads == core*2；
 *      lp_order 前 16 项落在 16 个互不相同的物理核、第 i 与第 i+16 项同核、
 *      前 8 项全局键严格递增（0,2,4,...,14）、lp_class 全 1
 *   2. init(48) 在 32 逻辑线程机被夹紧为 32 并 warn；max_threads 按「夹紧后的
 *      core」推导（init(48,true,0) → 32/64；init(48,false,0) → 32/32；无参 → 32/64）；
 *      init(0) 仍至少 1；显式 max_threads 不夹紧
 *   3. enable_affinity=false：bitmap.valid==false、lp_order 为空、
 *      affinity_enabled()==false，线程池仍可正常 init/submit/shut_down
 *   4. 退化注入：受控测试钩子 DSWY_POOL_FORCE_TOPOLOGY=invalid|heterogeneous
 *      与 DSWY_POOL_FORCE_BIND_FAIL=all|first，让 init 真实走一遍「拓扑无效 / 异构 /
 *      全部绑定失败 / 单线程持久失败（重试 3 次仍失败 → 整机回退）」分支
 *      （不伪造硬件、不改线程数），并验证撤掉注入后均质机恢复亲和性、
 *      退化时线程池功能与改造前一致
 *   5. Windows + 16C32T：核心线程执行任务时 GetCurrentProcessorNumber() 恒等于
 *      其绑定的 LP（每 worker 500 次采样），32 个 worker 覆盖 lp_order 全部 32 LP
 *
 * 测试注入说明：
 *   - DSWY_POOL_FORCE_TOPOLOGY=invalid|heterogeneous 由 thread_pool::init()
 *     内部（build_compute_bitmap）读取，模拟拓扑无效 / 异构机；
 *   - DSWY_POOL_FORCE_BIND_FAIL=all|first（兼容旧值 1）由 bind_current_thread()
 *     读取：all=所有核心线程每次都失败；first=仅 1 号核心线程每次都失败；
 *     用于覆盖「全部绑定失败」与「单线程重试 3 次仍失败 → 整机回退」分支；
 *   两者仅影响本次 init，测试结束后恢复原值，避免污染同进程其它用例或外部环境。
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

#include "runtime/device/cpu_topology.hpp"
#include "runtime/thread_pool.hpp"

// ------------------------------------------------------------------------------
// 头文件声明区（DSWY_* 诊断键由 debug/debug_config.hpp 统一声明）
// ------------------------------------------------------------------------------
#include "debug/debug_config.hpp"
#include "debug/env.hpp"
#include "debug/test.hpp"

// ------------------------------------------------------------------------------
// 变量别名向后兼容区（旧键 MYLIB_* 由 debug/env.hpp 自动回退；清除时双键并清）
// ------------------------------------------------------------------------------

// ------------------------------------------------------------------------------
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ------------------------------------------------------------------------------

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr std::uint32_t k_lp_per_group = 64;

// 跨组全局 LP 键（与 runtime::device::cpu_topology 同口径）
std::uint32_t global_lp(std::uint16_t group, std::uint32_t lp) {
    return static_cast<std::uint32_t>(group) * k_lp_per_group + lp;
}

runtime::thread_pool& pool() {
    return runtime::thread_pool::get_instance();
}

void set_env_var(const char* name, const char* value) {
#if defined(_WIN32)
    _putenv_s(name, value);
#else
    setenv(name, value, 1);
#endif
}

void unset_env_var(const char* name) {
#if defined(_WIN32)
    _putenv_s(name, "");
#else
    unsetenv(name);
#endif
}

std::string get_env_var(const char* name) {
    std::string value;
    mylib::debug::env_on(name, value);
    return value;
}

// 同时清除规范键与旧键，避免旧键经 env 兼容回退污染后续用例
void clear_compat_env(const char* canonical_name) {
    const std::string key(canonical_name);
    const std::string legacy = key.compare(0, 5, "DSWY_") == 0
        ? "MYLIB_" + key.substr(5) : key;
    unset_env_var(canonical_name);
    unset_env_var(legacy.c_str());
}

// 单例可重复 init：用例开始时确保池已关闭、且没有外部注入残留
void reset_pool_state() {
    if (pool().is_initialized()) {
        pool().shut_down();
    }
    clear_compat_env(DSWY_POOL_FORCE_TOPOLOGY);
    clear_compat_env(DSWY_POOL_FORCE_BIND_FAIL);
}

bool wait_until(const std::function<bool()>& predicate, int timeout_ms = 5000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (!predicate()) {
        if (std::chrono::steady_clock::now() > deadline) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

// 本机是否 16C32T 单处理器组均质机（T2 验收的锚定口径）
bool is_host_16c32t(const runtime::device::cpu_topology& topo) {
    return topo.valid && topo.logical_threads == 32 && topo.physical_cores == 16 &&
           topo.processor_groups == 1 && !topo.heterogeneous;
}

// 该 (group, lp) 属于哪个物理核（cross-group 用组号 + 组内下标精确匹配）
int core_of_lp(const runtime::device::cpu_topology& topo, std::uint16_t group, std::uint32_t lp) {
    for (const auto& core : topo.cores) {
        if (core.group != group) continue;
        for (std::uint32_t value : core.lps) {
            if (value == lp) return static_cast<int>(core.core_id);
        }
    }
    return -1;
}

std::string entry_to_string(const runtime::compute_bitmap_entry& entry) {
    return "g" + std::to_string(static_cast<unsigned>(entry.group)) + ":" +
           std::to_string(static_cast<unsigned>(entry.lp));
}

void print_lp_order(const runtime::compute_bitmap& bitmap, std::size_t limit) {
    const std::size_t shown = std::min(bitmap.lp_order.size(), limit);
    std::printf("[bitmap] lp_order（前 %zu 项，格式 g<group>:<lp> / 全局键）:\n  ", shown);
    for (std::size_t i = 0; i < shown; ++i) {
        const auto& entry = bitmap.lp_order[i];
        std::printf("%zu=%s/%u ", i, entry_to_string(entry).c_str(),
                    static_cast<unsigned>(global_lp(entry.group, entry.lp)));
        if ((i + 1) % 8 == 0 && i + 1 < shown) std::printf("\n  ");
    }
    std::printf("\n");
}

}  // namespace

// ==============================================================================
// 1. 无参 init：单源逻辑线程数 + 计算位图结构（16C32T 锚定）
// ==============================================================================
DEBUG_TEST(thread_pool_affinity, bitmap_noarg_16c32t) {
    reset_pool_state();
    const runtime::device::cpu_topology topo = runtime::device::query_topology();
    const std::uint32_t logical = runtime::device::logical_thread_count();

    pool().init();  // 无参：core_threads=逻辑线程数、allow_expand=true、max=0、affinity=true

    const runtime::compute_bitmap& bitmap = pool().bitmap();
    std::printf("\n[bitmap] 无参 init：core_threads=%zu max_threads=%zu valid=%d hetero=%d "
                "logical_threads=%u physical_cores=%u affinity_enabled=%d usable_core_threads=%u\n",
                pool().core_threads(), pool().max_threads(),
                bitmap.valid ? 1 : 0, bitmap.heterogeneous ? 1 : 0,
                static_cast<unsigned>(bitmap.logical_threads),
                static_cast<unsigned>(bitmap.physical_cores),
                pool().affinity_enabled() ? 1 : 0,
                static_cast<unsigned>(pool().usable_core_threads()));
    print_lp_order(bitmap, 32);

    // 默认线程数口径 = 单源逻辑线程数；max_threads = core*2（allow_expand 默认 true）
    DEBUG_EXPECT_EQ(pool().core_threads(), static_cast<std::size_t>(logical));
    DEBUG_EXPECT_EQ(pool().max_threads(), static_cast<std::size_t>(logical) * 2);
    // usable_core_threads() 定义即 lp_order.size()
    DEBUG_EXPECT_EQ(pool().usable_core_threads(),
                    static_cast<std::uint32_t>(bitmap.lp_order.size()));

    if (is_host_16c32t(topo)) {
        DEBUG_EXPECT_TRUE(bitmap.valid);
        DEBUG_EXPECT_FALSE(bitmap.heterogeneous);
        DEBUG_EXPECT_EQ(bitmap.logical_threads, 32u);
        DEBUG_EXPECT_EQ(bitmap.physical_cores, 16u);
        DEBUG_EXPECT_EQ(bitmap.lp_order.size(), static_cast<std::size_t>(32));
        DEBUG_EXPECT_EQ(bitmap.lp_class.size(), static_cast<std::size_t>(32));
        for (std::size_t i = 0; i < bitmap.lp_class.size(); ++i) {
            DEBUG_EXPECT_EQ(static_cast<unsigned>(bitmap.lp_class[i]), 1u);
        }

        // 前 16 项必须落在 16 个互不相同的物理核
        const std::size_t physical = static_cast<std::size_t>(topo.physical_cores);
        std::vector<int> first_round_cores;
        first_round_cores.reserve(physical);
        for (std::size_t i = 0; i < physical; ++i) {
            first_round_cores.push_back(
                core_of_lp(topo, bitmap.lp_order[i].group, bitmap.lp_order[i].lp));
        }
        for (std::size_t i = 0; i < first_round_cores.size(); ++i) {
            DEBUG_EXPECT_GE(first_round_cores[i], 0);
        }
        std::vector<int> distinct = first_round_cores;
        std::sort(distinct.begin(), distinct.end());
        const auto duplicate = std::adjacent_find(distinct.begin(), distinct.end());
        DEBUG_EXPECT_TRUE(duplicate == distinct.end());

        // 第 i 与第 i+16 项同核（SMT 兄弟），且核按最小 LP 升序与 topology 顺序一致
        for (std::size_t i = 0; i < physical; ++i) {
            const int sibling =
                core_of_lp(topo, bitmap.lp_order[i + physical].group,
                           bitmap.lp_order[i + physical].lp);
            DEBUG_EXPECT_EQ(first_round_cores[i], sibling);
            DEBUG_EXPECT_EQ(bitmap.lp_order[i].lp, topo.cores[i].lps.front());
            DEBUG_EXPECT_EQ(static_cast<unsigned>(bitmap.lp_order[i].group),
                            static_cast<unsigned>(topo.cores[i].group));
        }

        // 前 8 项在全局键上严格递增（16C32T 即 0,2,4,...,14）
        for (std::size_t i = 1; i < 8; ++i) {
            DEBUG_EXPECT_LT(
                global_lp(bitmap.lp_order[i - 1].group, bitmap.lp_order[i - 1].lp),
                global_lp(bitmap.lp_order[i].group, bitmap.lp_order[i].lp));
        }

        DEBUG_EXPECT_EQ(pool().usable_core_threads(), static_cast<std::uint32_t>(32));
#if defined(_WIN32)
        // 均质单组机：绑定应全部成功 → 亲和性启用
        DEBUG_EXPECT_TRUE(pool().affinity_enabled());
#endif
    } else {
        std::printf("[bitmap] 非本机 16C32T 口径（logical=%u physical=%u groups=%u hetero=%d），"
                    "跳过 16C32T 专属断言\n",
                    static_cast<unsigned>(topo.logical_threads),
                    static_cast<unsigned>(topo.physical_cores),
                    static_cast<unsigned>(topo.processor_groups),
                    topo.heterogeneous ? 1 : 0);
        if (bitmap.valid) {
            DEBUG_EXPECT_GT(bitmap.logical_threads, 0u);
            DEBUG_EXPECT_FALSE(bitmap.lp_order.empty());
        }
    }

    pool().shut_down();
}

// ==============================================================================
// 2. 主核心上限夹紧 + init(0) + max_threads 语义不变
// ==============================================================================
DEBUG_TEST(thread_pool_affinity, core_threads_clamp_and_max) {
    reset_pool_state();
    const std::uint32_t logical = runtime::device::logical_thread_count();

    // init(48)：32 逻辑线程机上夹紧为 32；max_threads 按「夹紧后的 core」推导 → 64 / 32
    const std::size_t over = 48;
    const std::size_t expected_core = std::min(over, static_cast<std::size_t>(logical));
    pool().init(over, true, 0);
    std::printf("\n[clamp] init(%zu, true, 0) → core_threads=%zu max_threads=%zu（逻辑线程数上限 %u）\n",
                over, pool().core_threads(), pool().max_threads(), static_cast<unsigned>(logical));
    DEBUG_EXPECT_EQ(pool().core_threads(), expected_core);
    DEBUG_EXPECT_EQ(pool().max_threads(), expected_core * 2);
    if (pool().bitmap().valid) {
        DEBUG_EXPECT_LE(pool().usable_core_threads(), logical);
    }
    pool().shut_down();

    // init(48, false, 0)：max 按夹紧后 core 推导 → 32，不再回算入参 48
    pool().init(over, false, 0);
    std::printf("[clamp] init(%zu, false, 0) → core_threads=%zu max_threads=%zu\n",
                over, pool().core_threads(), pool().max_threads());
    DEBUG_EXPECT_EQ(pool().core_threads(), expected_core);
    DEBUG_EXPECT_EQ(pool().max_threads(), expected_core);
    pool().shut_down();

    // init(0)：仍按现状至少 1 个核心线程；max 按 core*2 推导（allow_expand=true）
    pool().init(0, true, 0);
    std::printf("[clamp] init(0) → core_threads=%zu max_threads=%zu\n",
                pool().core_threads(), pool().max_threads());
    DEBUG_EXPECT_GE(pool().core_threads(), static_cast<std::size_t>(1));
    DEBUG_EXPECT_EQ(pool().max_threads(), pool().core_threads() * 2);
    pool().shut_down();

    // 显式 max_threads 不被夹紧；0 → core*2（allow_expand=true）
    const std::size_t small = std::min<std::size_t>(4, static_cast<std::size_t>(logical));
    pool().init(small, true, 7);
    DEBUG_EXPECT_EQ(pool().core_threads(), small);
    DEBUG_EXPECT_EQ(pool().max_threads(), static_cast<std::size_t>(7));
    pool().shut_down();

    pool().init(small, true, 0);
    std::printf("[max] init(%zu, true, 0) → max_threads=%zu\n", small, pool().max_threads());
    DEBUG_EXPECT_EQ(pool().max_threads(), small * 2);
    pool().shut_down();

    // allow_expand=false 且 max=0 → max == core（改造前语义）
    pool().init(small, false, 0);
    DEBUG_EXPECT_EQ(pool().max_threads(), small);
    pool().shut_down();
}

// ==============================================================================
// 3. enable_affinity=false：不建位图、不绑定，但功能等价改造前
// ==============================================================================
DEBUG_TEST(thread_pool_affinity, affinity_disabled) {
    reset_pool_state();

    pool().init(4, true, 8, false);
    std::printf("\n[affinity=false] core_threads=%zu max_threads=%zu affinity_enabled=%d "
                "bitmap.valid=%d lp_order.size=%zu usable_core_threads=%u\n",
                pool().core_threads(), pool().max_threads(),
                pool().affinity_enabled() ? 1 : 0,
                pool().bitmap().valid ? 1 : 0,
                pool().bitmap().lp_order.size(),
                static_cast<unsigned>(pool().usable_core_threads()));

    DEBUG_EXPECT_FALSE(pool().affinity_enabled());
    DEBUG_EXPECT_FALSE(pool().bitmap().valid);
    DEBUG_EXPECT_TRUE(pool().bitmap().lp_order.empty());
    DEBUG_EXPECT_TRUE(pool().bitmap().lp_class.empty());
    DEBUG_EXPECT_EQ(pool().usable_core_threads(), 0u);

    // submit_lightweight 路径正常执行（共享队列旧路径）
    std::atomic<int> executed{0};
    const int task_count = 100;
    for (int i = 0; i < task_count; ++i) {
        pool().submit_lightweight([&executed]() { executed.fetch_add(1); });
    }
    DEBUG_EXPECT_TRUE(wait_until([&executed, task_count]() {
        return executed.load() == task_count;
    }));
    DEBUG_EXPECT_EQ(executed.load(), task_count);

    // submit（promise/future）路径同样正常
    auto token = pool().submit([]() { return 7; });
    DEBUG_EXPECT_EQ(token.get(), 7);

    pool().shut_down();
    DEBUG_EXPECT_FALSE(pool().is_initialized());
}

// ==============================================================================
// 4. 退化注入：拓扑无效 / 异构（受控测试钩子，真实走一遍退化分支）
// ==============================================================================
DEBUG_TEST(thread_pool_affinity, degenerate_injection) {
    // 先读取外部可能已设置的注入值（reset_pool_state 会清除），用例结束再恢复
    const std::string saved_topology = get_env_var(DSWY_POOL_FORCE_TOPOLOGY);
    const std::string saved_bind_fail = get_env_var(DSWY_POOL_FORCE_BIND_FAIL);
    reset_pool_state();
    const std::uint32_t logical = runtime::device::logical_thread_count();

    // ---- 4.1 模拟拓扑查询失败（valid=false）----
    set_env_var(DSWY_POOL_FORCE_TOPOLOGY, "invalid");
    pool().init(2, true, 4);
    std::printf("\n[degenerate] 注入 invalid：affinity_enabled=%d bitmap.valid=%d "
                "lp_order.size=%zu\n",
                pool().affinity_enabled() ? 1 : 0,
                pool().bitmap().valid ? 1 : 0,
                pool().bitmap().lp_order.size());
    DEBUG_EXPECT_FALSE(pool().affinity_enabled());
    DEBUG_EXPECT_FALSE(pool().bitmap().valid);
    DEBUG_EXPECT_TRUE(pool().bitmap().lp_order.empty());
    DEBUG_EXPECT_TRUE(pool().bitmap().lp_class.empty());
    DEBUG_EXPECT_EQ(pool().usable_core_threads(), 0u);
    {
        std::atomic<int> executed{0};
        for (int i = 0; i < 16; ++i) {
            pool().submit_lightweight([&executed]() { executed.fetch_add(1); });
        }
        DEBUG_EXPECT_TRUE(wait_until([&executed]() { return executed.load() == 16; }));
        DEBUG_EXPECT_EQ(executed.load(), 16);
    }
    pool().shut_down();

    // ---- 4.2 模拟异构机（大小核，heterogeneous=true）----
    set_env_var(DSWY_POOL_FORCE_TOPOLOGY, "heterogeneous");
    pool().init(2, true, 4);
    std::printf("[degenerate] 注入 heterogeneous：affinity_enabled=%d bitmap.valid=%d "
                "lp_order.size=%zu\n",
                pool().affinity_enabled() ? 1 : 0,
                pool().bitmap().valid ? 1 : 0,
                pool().bitmap().lp_order.size());
    DEBUG_EXPECT_FALSE(pool().affinity_enabled());
    DEBUG_EXPECT_FALSE(pool().bitmap().valid);
    DEBUG_EXPECT_TRUE(pool().bitmap().lp_order.empty());
    DEBUG_EXPECT_EQ(pool().usable_core_threads(), 0u);
    {
        std::atomic<int> executed{0};
        for (int i = 0; i < 16; ++i) {
            pool().submit_lightweight([&executed]() { executed.fetch_add(1); });
        }
        DEBUG_EXPECT_TRUE(wait_until([&executed]() { return executed.load() == 16; }));
        DEBUG_EXPECT_EQ(executed.load(), 16);
    }
    pool().shut_down();

    // ---- 4.3 模拟全部绑定失败（Windows）：整机回退、线程照常执行任务 ----
#if defined(_WIN32)
    // 先撤掉拓扑注入，让位图正常构建、绑定真正被尝试（随后被强制失败）
    clear_compat_env(DSWY_POOL_FORCE_TOPOLOGY);
    set_env_var(DSWY_POOL_FORCE_BIND_FAIL, "all");
    pool().init(4, true, 8);
    std::printf("[degenerate] 注入绑定失败(all)：affinity_enabled=%d bitmap.valid=%d "
                "lp_order.size=%zu\n",
                pool().affinity_enabled() ? 1 : 0,
                pool().bitmap().valid ? 1 : 0,
                pool().bitmap().lp_order.size());
    DEBUG_EXPECT_FALSE(pool().affinity_enabled());
    DEBUG_EXPECT_FALSE(pool().bitmap().valid);
    DEBUG_EXPECT_TRUE(pool().bitmap().lp_order.empty());
    DEBUG_EXPECT_EQ(pool().usable_core_threads(), 0u);
    {
        // 绑定失败不能影响线程池功能（不崩不挂：核心线程继续跑共享队列）
        std::atomic<int> executed{0};
        for (int i = 0; i < 16; ++i) {
            pool().submit_lightweight([&executed]() { executed.fetch_add(1); });
        }
        DEBUG_EXPECT_TRUE(wait_until([&executed]() { return executed.load() == 16; }));
        DEBUG_EXPECT_EQ(executed.load(), 16);
    }
    pool().shut_down();

    // ---- 4.3b 模拟单个核心线程持久失败（4 核心线程，仅 1 号线程重试 3 次全失败）----
    // 结论（用户裁定）：任一线程持久失败 → 整机回退（不是只让该线程不绑定）。
    set_env_var(DSWY_POOL_FORCE_BIND_FAIL, "first");
    pool().init(4, true, 8);
    std::printf("[degenerate] 注入绑定失败(first)：affinity_enabled=%d bitmap.valid=%d "
                "lp_order.size=%zu\n",
                pool().affinity_enabled() ? 1 : 0,
                pool().bitmap().valid ? 1 : 0,
                pool().bitmap().lp_order.size());
    DEBUG_EXPECT_FALSE(pool().affinity_enabled());
    DEBUG_EXPECT_FALSE(pool().bitmap().valid);
    DEBUG_EXPECT_TRUE(pool().bitmap().lp_order.empty());
    DEBUG_EXPECT_TRUE(pool().bitmap().lp_class.empty());
    DEBUG_EXPECT_EQ(pool().usable_core_threads(), 0u);
    {
        // 整机回退后线程池照常工作（4 个核心线程均已复位/未绑定，不崩不挂）
        std::atomic<int> executed{0};
        for (int i = 0; i < 16; ++i) {
            pool().submit_lightweight([&executed]() { executed.fetch_add(1); });
        }
        DEBUG_EXPECT_TRUE(wait_until([&executed]() { return executed.load() == 16; }));
        DEBUG_EXPECT_EQ(executed.load(), 16);
    }
    pool().shut_down();
    clear_compat_env(DSWY_POOL_FORCE_BIND_FAIL);
#endif

    // ---- 4.4 撤掉注入：均质机恢复亲和性（Windows 有效拓扑时）----
    clear_compat_env(DSWY_POOL_FORCE_TOPOLOGY);
    const std::size_t small = std::min<std::size_t>(2, static_cast<std::size_t>(logical));
    pool().init(2, true, 4);
    const runtime::device::cpu_topology topo = runtime::device::query_topology();
#if defined(_WIN32)
    if (topo.valid && !topo.heterogeneous) {
        std::printf("[degenerate] 撤除注入后：affinity_enabled=%d bitmap.valid=%d\n",
                    pool().affinity_enabled() ? 1 : 0, pool().bitmap().valid ? 1 : 0);
        DEBUG_EXPECT_TRUE(pool().affinity_enabled());
        DEBUG_EXPECT_TRUE(pool().bitmap().valid);
        // 核心线程（夹紧后）对应 lp_order 的前 small 项
        DEBUG_EXPECT_EQ(pool().bitmap().lp_order.size(), small);
    }
#else
    DEBUG_EXPECT_FALSE(pool().affinity_enabled());
#endif
    pool().shut_down();

    // 恢复原注入值（或彻底清除）
    if (!saved_topology.empty()) {
        set_env_var(DSWY_POOL_FORCE_TOPOLOGY, saved_topology.c_str());
    } else {
        clear_compat_env(DSWY_POOL_FORCE_TOPOLOGY);
    }
    if (!saved_bind_fail.empty()) {
        set_env_var(DSWY_POOL_FORCE_BIND_FAIL, saved_bind_fail.c_str());
    } else {
        clear_compat_env(DSWY_POOL_FORCE_BIND_FAIL);
    }
}

// ==============================================================================
// 5. 绑定生效：每个核心线程的 GetCurrentProcessorNumber() == 其绑定 LP
//    （仅 Windows + 16C32T：32 个 worker 覆盖 lp_order 全部 32 个 LP）
// ==============================================================================
DEBUG_TEST(thread_pool_affinity, worker_binding_effect) {
    reset_pool_state();

#if defined(_WIN32)
    const runtime::device::cpu_topology topo = runtime::device::query_topology();
    if (!is_host_16c32t(topo)) {
        std::printf("\n[binding] 非本机 16C32T 口径，跳过绑定实测\n");
        return;
    }

    // 无扩容（allow_expand=false）：恰好 core_threads 个核心线程，无临时线程干扰
    const std::size_t logical = static_cast<std::size_t>(runtime::device::logical_thread_count());
    pool().init(logical, false, 0);
    if (!pool().affinity_enabled() || !pool().bitmap().valid) {
        std::printf("\n[binding] 本次 init 未启用亲和性（绑定失败或注入），跳过绑定实测\n");
        pool().shut_down();
        return;
    }

    const runtime::compute_bitmap& bitmap = pool().bitmap();
    const std::size_t worker_count = pool().core_threads();
    DEBUG_EXPECT_EQ(worker_count, bitmap.lp_order.size());

    std::atomic<std::size_t> arrived{0};
    std::atomic<std::size_t> finished{0};
    std::atomic<bool> go{false};
    std::vector<unsigned> sampled(worker_count, 0xFFFFFFFFu);
    std::vector<unsigned> stable(worker_count, 0u);

    // 32 个阻塞任务 → 占满 32 个核心线程；每个任务在 go 之后连续采样 500 次 LP
    for (std::size_t i = 0; i < worker_count; ++i) {
        pool().submit_lightweight([&, i]() {
            arrived.fetch_add(1);
            while (!go.load(std::memory_order_acquire)) {
                std::this_thread::yield();
            }
            const unsigned first = GetCurrentProcessorNumber();
            unsigned same = 1;
            for (int k = 0; k < 500; ++k) {
                if (GetCurrentProcessorNumber() != first) same = 0;
            }
            sampled[i] = first;
            stable[i] = same;
            finished.fetch_add(1);
        });
    }

    const bool all_arrived = wait_until([&arrived, worker_count]() {
        return arrived.load() >= worker_count;
    });
    go.store(true, std::memory_order_release);
    const bool all_finished = wait_until([&finished, worker_count]() {
        return finished.load() >= worker_count;
    });

    DEBUG_EXPECT_TRUE(all_arrived);
    DEBUG_EXPECT_TRUE(all_finished);

    std::printf("\n[binding] worker LP 采样（每 worker 500 次 GetCurrentProcessorNumber）:\n  ");
    for (std::size_t i = 0; i < worker_count; ++i) {
        std::printf("%zu:L%u ", i, sampled[i]);
        if ((i + 1) % 16 == 0 && i + 1 < worker_count) std::printf("\n  ");
    }
    std::printf("\n");

    // 每个 worker 的 500 次采样都落在同一个 LP
    std::size_t stable_count = 0;
    for (std::size_t i = 0; i < worker_count; ++i) {
        stable_count += stable[i];
    }
    DEBUG_EXPECT_EQ(stable_count, worker_count);

    // 32 个 worker 的采样集合 == lp_order 的 LP 集合，且每个 LP 恰好一个 worker
    std::vector<unsigned> actual(sampled.begin(), sampled.end());
    std::sort(actual.begin(), actual.end());
    std::vector<unsigned> expected;
    expected.reserve(bitmap.lp_order.size());
    for (const auto& entry : bitmap.lp_order) {
        expected.push_back(static_cast<unsigned>(entry.lp));  // 16C32T 单组：组内下标即 LP
    }
    std::sort(expected.begin(), expected.end());
    DEBUG_EXPECT_EQ(actual.size(), expected.size());
    for (std::size_t i = 0; i < std::min(actual.size(), expected.size()); ++i) {
        DEBUG_EXPECT_EQ(actual[i], expected[i]);
    }

    pool().shut_down();
#else
    std::printf("\n[binding] 非 Windows 分支不绑定亲和性，跳过绑定实测\n");
#endif
}

// ==============================================================================
// 主函数
// ==============================================================================
int main(int argc, char** argv) {
    std::printf("=== 线程池计算位图 / 主核心上限 / 亲和性绑定 / 退化路径测试 ===\n");
    debug::test::init(&argc, argv);
    const int result = debug::test::run_all_tests();

    // 收尾：确保线程池关闭（用例内也会各自 shut_down，这里是兜底）
    if (runtime::thread_pool::get_instance().is_initialized()) {
        runtime::thread_pool::get_instance().shut_down();
    }
    return result;
}