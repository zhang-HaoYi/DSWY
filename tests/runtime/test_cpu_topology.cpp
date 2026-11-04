// tests/runtime/test_cpu_topology.cpp - CPU 拓扑查询 + Linux physical_cores 纯函数测试
//
// 覆盖：
//   1. query_topology() 结构不变量（LP 唯一 / 覆盖完整 / 按最小 LP 升序编号）
//   2. 本机实测拓扑（AMD Ryzen 9 9955HX 16C32T：32 LP / 16 核 / 1 组 / 非异构）
//   3. logical_thread_count() 单源口径 > 0，query_topology() 不抛异常
//   4. detail::parse_linux_cpuinfo_physical_cores() 纯函数（Windows 上可单测，
//      修订前 atol(line + 11) 遇 ':' 即停导致恒为 1 的 bug）

#include "debug/test.hpp"
#include "runtime/device/cpu_topology.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdint>
#include <string>
#include <vector>

using namespace runtime::device;

namespace {

// 全局 LP 键：Windows 处理器组固定 64 个 LP，跨组时 group*64 + 组内下标
std::uint32_t global_lp(std::uint16_t group, std::uint32_t lp_in_group) {
    return static_cast<std::uint32_t>(group) * 64u + lp_in_group;
}

std::string lps_to_string(const std::vector<std::uint32_t>& lps) {
    std::string out = "[";
    for (std::size_t i = 0; i < lps.size(); ++i) {
        if (i > 0) out += ",";
        out += std::to_string(lps[i]);
    }
    out += "]";
    return out;
}

void print_topology(const cpu_topology& topo) {
    std::printf("[topology] valid=%d logical_threads=%u physical_cores=%u "
                "processor_groups=%u heterogeneous=%d\n",
                topo.valid ? 1 : 0,
                static_cast<unsigned>(topo.logical_threads),
                static_cast<unsigned>(topo.physical_cores),
                static_cast<unsigned>(topo.processor_groups),
                topo.heterogeneous ? 1 : 0);
    const std::size_t shown = topo.cores.size() < 5 ? topo.cores.size() : 5;
    for (std::size_t i = 0; i < shown; ++i) {
        const cpu_core_info& core = topo.cores[i];
        std::printf("  core[%zu] id=%u group=%u numa=%u eff=%u lps=%s\n",
                    i,
                    static_cast<unsigned>(core.core_id),
                    static_cast<unsigned>(core.group),
                    static_cast<unsigned>(core.numa_node),
                    static_cast<unsigned>(core.efficiency_class),
                    lps_to_string(core.lps).c_str());
    }
}

}  // namespace

// ==============================================================================
// 1. 结构不变量
// ==============================================================================
DEBUG_TEST(cpu_topology, structure_invariants) {
    const cpu_topology topo = query_topology();
    print_topology(topo);

#if defined(_WIN32)
    // Windows 有效构建必能查到拓扑；valid==false 属于实现缺陷
    DEBUG_EXPECT_TRUE(topo.valid);
#endif

    if (!topo.valid) {
        // 非 Windows / 查询失败路径：跳过结构断言（由 no_throw 用例兜底）
        std::printf("[topology] invalid — 跳过结构断言（非 Windows 或查询失败）\n");
#if !defined(_WIN32)
        // 非 Windows 接口约定：无拓扑实现必须返回 valid=false
        DEBUG_EXPECT_FALSE(topo.valid);
#endif
        return;
    }

    DEBUG_EXPECT_GT(topo.logical_threads, 0u);
    DEBUG_EXPECT_GE(topo.physical_cores, 1u);
    DEBUG_EXPECT_LE(topo.physical_cores, topo.logical_threads);
    DEBUG_EXPECT_GE(topo.processor_groups, static_cast<std::uint16_t>(1));
    DEBUG_EXPECT_EQ(topo.physical_cores, static_cast<std::uint32_t>(topo.cores.size()));

    std::vector<std::uint32_t> all_lps;
    for (std::size_t i = 0; i < topo.cores.size(); ++i) {
        const cpu_core_info& core = topo.cores[i];

        // core_id 与数组顺序一致（0 起连续）
        DEBUG_EXPECT_EQ(core.core_id, static_cast<std::uint32_t>(i));

        // 每个核的 lps 非空、组内下标在 [0,64)、严格升序
        DEBUG_EXPECT_FALSE(core.lps.empty());
        if (core.lps.empty()) continue;
        DEBUG_EXPECT_LT(core.lps.front(), 64u);
        for (std::size_t j = 1; j < core.lps.size(); ++j) {
            DEBUG_EXPECT_LT(core.lps[j - 1], core.lps[j]);
        }

        // 核按最小 LP 升序（跨组用 group*64+lp 比较，稳定不抖动）
        if (i > 0 && !topo.cores[i - 1].lps.empty()) {
            const std::uint32_t prev_key =
                global_lp(topo.cores[i - 1].group, topo.cores[i - 1].lps.front());
            const std::uint32_t cur_key = global_lp(core.group, core.lps.front());
            DEBUG_EXPECT_LT(prev_key, cur_key);
        }

        for (std::uint32_t lp : core.lps) {
            all_lps.push_back(global_lp(core.group, lp));
        }
    }

    // 所有 core 的 lps 并集：无重复、恰好覆盖全部逻辑处理器
    std::sort(all_lps.begin(), all_lps.end());
    const auto duplicate = std::adjacent_find(all_lps.begin(), all_lps.end());
    DEBUG_EXPECT_TRUE(duplicate == all_lps.end());
    DEBUG_EXPECT_EQ(all_lps.size(), static_cast<std::size_t>(topo.logical_threads));
    if (!all_lps.empty()) {
        std::printf("[topology] 前 5 核 lps 并集首项=%u 末项=%u 总数=%zu\n",
                    static_cast<unsigned>(all_lps.front()),
                    static_cast<unsigned>(all_lps.back()),
                    all_lps.size());
    }
}

// ==============================================================================
// 2. 本机实测口径（AMD Ryzen 9 9955HX：16 物理核 / 32 逻辑线程 / 单处理器组）
//    本用例已注册进 CTest 默认集，必须在任意 Windows 机器上保持绿：
//    - Windows：无条件断言 topo.valid（实现必须成功）；仅当「32 逻辑线程且 16
//      物理核」同时成立（即本机 16C32T 口径）时才进入 profile 断言，校验
//      processor_groups==1 且 heterogeneous==false；其它口径（8C16T、32C32T 等）
//      只打印实际值并跳过，避免污染其它机器的回归信号。
//    - 非 Windows：按接口约定必须 valid==false。
// ==============================================================================
DEBUG_TEST(cpu_topology, host_profile_16c32t) {
    const cpu_topology topo = query_topology();
    print_topology(topo);

#if defined(_WIN32)
    DEBUG_EXPECT_TRUE(topo.valid);
    if (topo.valid && topo.logical_threads == 32 && topo.physical_cores == 16) {
        // 本机 16C32T 口径：物理核数已在进入条件中校验，这里校验组数与异构判定
        DEBUG_EXPECT_EQ(topo.processor_groups, static_cast<std::uint16_t>(1));
        DEBUG_EXPECT_FALSE(topo.heterogeneous);
    } else if (topo.valid) {
        std::printf("[topology] 非本机 16C32T 口径（logical_threads=%u, physical_cores=%u, "
                    "processor_groups=%u, heterogeneous=%d），跳过 groups==1 / heterogeneous==false 断言\n",
                    static_cast<unsigned>(topo.logical_threads),
                    static_cast<unsigned>(topo.physical_cores),
                    static_cast<unsigned>(topo.processor_groups),
                    topo.heterogeneous ? 1 : 0);
    }
#else
    // 非 Windows 分支约定：无拓扑实现必须返回 invalid（失败路径不抛异常）
    DEBUG_EXPECT_FALSE(topo.valid);
    std::printf("[topology] 非 Windows：已断言 valid==false（拓扑未实现）\n");
#endif
}

// ==============================================================================
// 3. 单源逻辑线程数 + 不抛异常 + 缓存一致性
// ==============================================================================
DEBUG_TEST(cpu_topology, logical_thread_count_and_no_throw) {
    DEBUG_EXPECT_GT(logical_thread_count(), 0u);

    // 查询失败 / 非 Windows 时也必须返回结构、不抛异常
    DEBUG_EXPECT_NO_THROW(query_topology());

    const cpu_topology topo = query_topology();
#if defined(_WIN32)
    // Windows 单源口径 = 全机逻辑线程总数（与拓扑一致）
    if (topo.valid) {
        DEBUG_EXPECT_EQ(topo.logical_threads, logical_thread_count());
    }
#endif

    // 进程内缓存：两次查询结果一致
    const cpu_topology again = query_topology();
    DEBUG_EXPECT_EQ(again.logical_threads, topo.logical_threads);
    DEBUG_EXPECT_EQ(again.physical_cores, topo.physical_cores);
    DEBUG_EXPECT_EQ(again.cores.size(), topo.cores.size());
}

// ==============================================================================
// 4. Linux /proc/cpuinfo 物理核数纯函数（构造文本，Windows 上亦可单测）
// ==============================================================================
DEBUG_TEST(cpu_topology, linux_cpuinfo_physical_cores_parser) {
    // 8 个物理核组合（4 物理包 × 2 核）+ 1 个重复的超线程兄弟；
    // 混用 tab / 空格 / 冒号前后空白 / 无空格等写法。
    static const char k_cpuinfo[] =
        "processor\t: 0\n"
        "vendor_id\t: AuthenticAMD\n"
        "cpu cores\t: 2\n"
        "physical id\t: 0\n"
        "core id\t\t: 0\n"
        "\n"
        "processor\t: 1\n"
        "physical id : 0\n"
        "core id : 1\n"
        "\n"
        "processor\t: 2\n"
        "physical id: 1\n"
        "core id:\t0\n"
        "\n"
        "processor\t: 3\n"
        "physical id\t: 1\n"
        "core id\t\t: 1\n"
        "\n"
        "processor\t: 4\n"
        "physical id\t:2\n"
        "core id\t\t:0\n"
        "\n"
        "processor\t: 5\n"
        "physical id\t: 2\n"
        "core id\t\t: 1\n"
        "\n"
        "processor\t: 6\n"
        "physical id\t: 3\n"
        "core id\t\t: 0\n"
        "\n"
        "processor\t: 7\n"
        "physical id\t: 3\n"
        "core id\t\t: 1\n"
        "\n"
        "processor\t: 8\n"
        "physical id\t: 0\n"   // 超线程兄弟：与 processor 0 同核，不得重复计数
        "core id\t\t: 0\n";

    const std::uint32_t parsed = detail::parse_linux_cpuinfo_physical_cores(k_cpuinfo);
    std::printf("[parser] 构造 cpuinfo（8 核 + 1 超线程重复）→ physical_cores=%u\n",
                static_cast<unsigned>(parsed));
    DEBUG_EXPECT_EQ(parsed, 8u);
    // 旧实现（atol(line + 11) 遇 ':' 即停）在此文本上恒返回 1
    DEBUG_EXPECT_NE(parsed, 1u);

    // 没有空行分隔处理器块时也必须正确结算（新的 processor 行开始即结算）
    static const char k_no_blank_lines[] =
        "processor : 0\n"
        "physical id : 0\n"
        "core id : 0\n"
        "processor : 1\n"
        "physical id : 0\n"
        "core id : 1\n"
        "processor : 2\n"
        "physical id : 1\n"
        "core id : 0\n"
        "processor : 3\n"
        "physical id : 1\n"
        "core id : 1\n";
    DEBUG_EXPECT_EQ(detail::parse_linux_cpuinfo_physical_cores(k_no_blank_lines), 4u);

    // 仅超线程重复（2 个物理核 × 2 LP）：去重后为 2，不是 4、更不是 1
    static const char k_ht[] =
        "processor\t: 0\n"
        "physical id\t: 0\n"
        "core id\t\t: 0\n"
        "\n"
        "processor\t: 1\n"
        "physical id\t: 0\n"
        "core id\t\t: 1\n"
        "\n"
        "processor\t: 2\n"
        "physical id\t: 0\n"
        "core id\t\t: 0\n"
        "\n"
        "processor\t: 3\n"
        "physical id\t: 0\n"
        "core id\t\t: 1\n";
    DEBUG_EXPECT_EQ(detail::parse_linux_cpuinfo_physical_cores(k_ht), 2u);

    // 字段缺失（ARM 风格 /proc/cpuinfo 无 physical id）→ 0（未知，而非错误的 1）
    static const char k_missing[] =
        "processor\t: 0\n"
        "BogoMIPS\t: 48.00\n"
        "Features\t: fp asimd evtstrm\n"
        "\n"
        "processor\t: 1\n"
        "BogoMIPS\t: 48.00\n"
        "Features\t: fp asimd evtstrm\n";
    DEBUG_EXPECT_EQ(detail::parse_linux_cpuinfo_physical_cores(k_missing), 0u);

    // 空文本 / 空行：0，且不抛异常
    DEBUG_EXPECT_EQ(detail::parse_linux_cpuinfo_physical_cores(""), 0u);
    DEBUG_EXPECT_EQ(detail::parse_linux_cpuinfo_physical_cores("\n\n"), 0u);

    // 冒号后缺少数值也必须安全（不崩溃、该块不计数）
    static const char k_bad_value[] =
        "processor\t: 0\n"
        "physical id\t: \n"
        "core id\t\t: 0\n"
        "\n";
    DEBUG_EXPECT_EQ(detail::parse_linux_cpuinfo_physical_cores(k_bad_value), 0u);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
