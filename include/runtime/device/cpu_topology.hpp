// cpu_topology.hpp - CPU 拓扑查询（逻辑处理器 → 物理核 / 处理器组 / NUMA / 效率等级）
//
// 提供线程池所需的硬件拓扑「单一取数口」：
//   - logical_thread_count()：全机逻辑处理器总数（Windows 跨处理器组求和）
//   - query_topology()      ：逻辑处理器到物理核的映射（进程内缓存一次）
//
// 平台边界（与开发手册 runtime/05_api_device.md 保持一致）：
//   - Windows：GetLogicalProcessorInformationEx(RelationProcessorCore/NumaNode)
//              + GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)
//   - Linux / macOS：接口保留但 valid=false、cores 为空（走旧路径），
//              仅 logical_threads 回退 std::thread::hardware_concurrency()。
//   非 Windows 拓扑实现留 TODO，本期不做。
//
// 依赖：仅标准库 + Windows SDK，不依赖 message / runtime 其它模块。

#pragma once

#include "../../config.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

namespace runtime::device {

// 单个物理核的拓扑信息
struct cpu_core_info {
    // 物理核编号：核按「最小 LP（组内下标）」升序编号，全机唯一且稳定；
    // 编号等于 cores 数组下标，0 起连续。
    // 跨组比较时的全局 LP 键 = group * 64 + 组内 LP 下标（Windows 处理器组恒 64 LP）。
    std::uint32_t core_id = 0;
    // 处理器组号（Windows 处理器组；非 Windows 恒为 0）
    std::uint16_t group = 0;
    // 所属 NUMA 节点；未知填 0xFFFFFFFF
    std::uint32_t numa_node = 0xFFFFFFFFu;
    // Windows EfficiencyClass（Windows 语义：值越大性能越高）；未知填 0。
    // 本机（AMD Ryzen 9 9955HX）实测全部为 0，即不做大小核区分。
    // 注意：Win11 24H2+ 部分平台可能统一返回值，导致异构漏判（保守判据见 heterogeneous）
    std::uint8_t efficiency_class = 0;
    // 该核在所属处理器组内的逻辑处理器下标（升序，范围 [0, 64)）；
    // 跨组全局键 = group * 64 + 该下标。
    std::vector<std::uint32_t> lps;
};

// 整机 CPU 拓扑快照
struct DSWY_API cpu_topology {
    bool valid = false;                    // 查询是否成功（非 Windows / 失败 = false）
    std::uint32_t logical_threads = 0;     // 全机逻辑处理器总数（跨组求和）
    std::uint32_t physical_cores = 0;      // 物理核数（= cores.size()）
    std::uint16_t processor_groups = 1;    // 处理器组数
    bool heterogeneous = false;            // 不同 efficiency_class 取值种类 > 1
    // 按最小 LP 升序（即按 core_id 升序）；跨组全局键 = group * 64 + lps.front()
    std::vector<cpu_core_info> cores;
};

// 查询整机 CPU 拓扑（进程内缓存：函数内 static，仅首次真正查询）。
// 失败 / 非 Windows 返回 valid=false 的结构；不抛异常。
DSWY_API cpu_topology query_topology();

// 全机逻辑处理器总数（单源口径）：
//   - Windows：GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)（跨组求和）
//   - 其它平台 / API 失败：std::thread::hardware_concurrency()（为 0 时兜底 1）
// 保证返回值 > 0，线程池可直接作为默认线程数与主核心上限。
DSWY_API std::uint32_t logical_thread_count();

namespace detail {

// 纯函数（仅标准库，可在 Windows 上单测）：从 /proc/cpuinfo 文本统计物理核数。
//
// 口径：按处理器块解析 "physical id" 与 "core id" 两个字段（冒号后的数值，
// 允许 tab/空格分隔与前导冒号），统计去重后的 (physical id, core id) 组合数。
// 这正是旧实现（atol(line + 11) 遇 ':' 即停 → 两者恒为 0 → 恒返回 1）的修复点。
// 字段缺失 / 无任何组合 → 返回 0（表示未知，不再是错误的 1）。
DSWY_API std::uint32_t parse_linux_cpuinfo_physical_cores(std::string_view text);

}  // namespace detail

}  // namespace runtime::device
