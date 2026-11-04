// cpu_topology.cpp - CPU 拓扑查询实现
//
// 平台分支：
//   Windows：GetLogicalProcessorInformationEx(RelationProcessorCore / RelationNumaNode)
//            + GetActiveProcessorGroupCount / GetActiveProcessorCount
//   非 Windows：valid=false，仅保留 logical_threads 回退口径（本期不做拓扑，见 TODO）
//
// 依赖：仅标准库 + Windows SDK。

#include "runtime/device/cpu_topology.hpp"

#include <algorithm>
#include <cstddef>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace runtime::device {

// ==============================================================================
// detail：纯文本解析（跨平台，便于在 Windows 上单测）
// ==============================================================================

namespace detail {

namespace {

bool starts_with(std::string_view text, std::string_view prefix) {
    return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
}

// 取一行 "key : value" 的 value 数值；无冒号 / 无数字 → -1
long long parse_value_after_colon(std::string_view line) {
    const std::size_t colon = line.find(':');
    if (colon == std::string_view::npos) return -1;
    std::string_view value = line.substr(colon + 1);
    // 去掉 tab / 空格 / CR 等空白（前导冒号后通常紧跟空白）
    while (!value.empty() && (value.front() == ' ' || value.front() == '\t' || value.front() == '\r')) {
        value.remove_prefix(1);
    }
    while (!value.empty() && (value.back() == ' ' || value.back() == '\t' || value.back() == '\r')) {
        value.remove_suffix(1);
    }
    long long parsed = 0;
    bool has_digit = false;
    for (char c : value) {
        if (c < '0' || c > '9') break;
        // 数值溢出保护：physical id / core id 不可能这么大，直接截断
        if (parsed > (1LL << 40)) return -1;
        parsed = parsed * 10 + (c - '0');
        has_digit = true;
    }
    return has_digit ? parsed : -1;
}

}  // namespace

std::uint32_t parse_linux_cpuinfo_physical_cores(std::string_view text) {
    std::vector<std::pair<long long, long long>> seen;  // (physical id, core id)
    long long physical_id = -1;
    long long core_id = -1;

    // 一个处理器块解析完（空行或新的 processor 行）时结算
    const auto flush = [&]() {
        if (physical_id >= 0 && core_id >= 0) {
            seen.emplace_back(physical_id, core_id);
        }
        physical_id = -1;
        core_id = -1;
    };

    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t newline = text.find('\n', pos);
        std::string_view line = (newline == std::string_view::npos)
                                    ? text.substr(pos)
                                    : text.substr(pos, newline - pos);
        pos = (newline == std::string_view::npos) ? text.size() : newline + 1;

        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);

        // 空行 = 处理器块结束
        if (line.find_first_not_of(" \t") == std::string_view::npos) {
            flush();
            continue;
        }

        if (starts_with(line, "physical id")) {
            physical_id = parse_value_after_colon(line);
        } else if (starts_with(line, "core id")) {
            core_id = parse_value_after_colon(line);
        } else if (starts_with(line, "processor")) {
            // 某些 cpuinfo 不以空行分隔块：新的 processor 行开始即结算上一块
            flush();
        }
    }
    flush();  // 文件末尾无空行时补结算

    // 去重：(physical id, core id) 相同的超线程 LP 只算一个物理核
    std::sort(seen.begin(), seen.end());
    seen.erase(std::unique(seen.begin(), seen.end()), seen.end());

    return static_cast<std::uint32_t>(seen.size());
}

}  // namespace detail

// ==============================================================================
// 平台实现
// ==============================================================================

namespace {

// 逻辑处理器总数兜底：hardware_concurrency() 为 0 时返回 1（保证 > 0）
std::uint32_t fallback_logical_threads() {
    const unsigned hc = std::thread::hardware_concurrency();
    return hc > 0 ? static_cast<std::uint32_t>(hc) : 1u;
}

#if defined(_WIN32)

// Windows 处理器组固定 64 个 LP：全局 LP 键 = group * 64 + 组内下标
constexpr std::uint32_t k_lp_per_group = 64;

// SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX 的通用头：{ Relationship(DWORD), Size(DWORD) }
// 记录体大小按 Relationship 不同而不同（核记录 48 字节 < sizeof(结构体)），
// 因此遍历只以 8 字节头为最小步进，并用记录内 Size 字段做边界校验。
constexpr std::size_t k_record_header_size = sizeof(DWORD) + sizeof(DWORD);

std::uint32_t global_lp(std::uint16_t group, std::uint32_t lp_in_group) {
    return (static_cast<std::uint32_t>(group) * k_lp_per_group) + lp_in_group;
}

struct lpex_buffer {
    std::vector<std::byte> data;
};

// 两次调用 GetLogicalProcessorInformationEx：先取长度再取内容。
// 首次调用返回的错误必须是 ERROR_INSUFFICIENT_BUFFER，其它错误视为失败。
bool query_lpex(LOGICAL_PROCESSOR_RELATIONSHIP relationship, lpex_buffer& out) {
    DWORD length = 0;
    if (!GetLogicalProcessorInformationEx(relationship, nullptr, &length)) {
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) return false;
    }
    if (length < k_record_header_size) return false;

    out.data.assign(static_cast<std::size_t>(length), std::byte{0});
    return GetLogicalProcessorInformationEx(
        relationship,
        reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(out.data.data()),
        &length) != FALSE;
}

// 枚举一个 (组, 掩码) 中的组内 LP 下标（升序）
void append_mask_lps(const GROUP_AFFINITY& affinity, std::vector<std::uint32_t>& lps) {
    constexpr std::uint32_t k_bits = static_cast<std::uint32_t>(sizeof(KAFFINITY) * 8);
    for (std::uint32_t bit = 0; bit < k_bits; ++bit) {
        if ((affinity.Mask & (static_cast<KAFFINITY>(1) << bit)) != 0) {
            lps.push_back(bit);
        }
    }
}

cpu_topology query_topology_windows() {
    cpu_topology topo;

    const DWORD active_groups = GetActiveProcessorGroupCount();
    if (active_groups > 0 && active_groups <= 0xFFFF) {
        topo.processor_groups = static_cast<std::uint16_t>(active_groups);
    }

    const DWORD active_lps = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    topo.logical_threads = (active_lps > 0) ? static_cast<std::uint32_t>(active_lps)
                                            : fallback_logical_threads();

    // ---- 物理核：RelationProcessorCore（每个记录含 EfficiencyClass + 组亲和掩码）----
    lpex_buffer core_buffer;
    if (!query_lpex(RelationProcessorCore, core_buffer) || core_buffer.data.empty()) {
        return topo;  // valid = false
    }

    std::vector<cpu_core_info> cores;
    std::size_t offset = 0;
    while (offset + k_record_header_size <= core_buffer.data.size()) {
        const auto* info = reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(
            core_buffer.data.data() + offset);
        if (info->Size < k_record_header_size || offset + info->Size > core_buffer.data.size()) break;
        if (info->Relationship == RelationProcessorCore && info->Processor.GroupCount > 0) {
            // 物理核不会跨处理器组：取第一条组亲和记录即可
            const GROUP_AFFINITY& affinity = info->Processor.GroupMask[0];
            cpu_core_info core;
            core.group = affinity.Group;
            core.efficiency_class = info->Processor.EfficiencyClass;
            append_mask_lps(affinity, core.lps);
            if (!core.lps.empty()) cores.push_back(std::move(core));
        }
        offset += info->Size;
    }
    if (cores.empty()) return topo;  // valid = false

    // ---- NUMA：RelationNumaNode（节点号 + 组亲和掩码 → 每个 LP 的节点）----
    std::vector<std::pair<std::uint32_t, std::uint32_t>> numa_of_lp;  // (全局 LP, 节点号)
    lpex_buffer numa_buffer;
    if (query_lpex(RelationNumaNode, numa_buffer) && !numa_buffer.data.empty()) {
        std::size_t numa_offset = 0;
        while (numa_offset + k_record_header_size <= numa_buffer.data.size()) {
            const auto* info = reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(
                numa_buffer.data.data() + numa_offset);
            if (info->Size < k_record_header_size ||
                numa_offset + info->Size > numa_buffer.data.size()) {
                break;
            }
            if (info->Relationship == RelationNumaNode) {
                const std::uint32_t node = static_cast<std::uint32_t>(info->NumaNode.NodeNumber);
                for (WORD i = 0; i < info->NumaNode.GroupCount; ++i) {
                    // NUMA_NODE_RELATIONSHIP 的组掩码数组字段名为 GroupMasks（GroupMask 是单值别名）
                    const GROUP_AFFINITY& affinity = info->NumaNode.GroupMasks[i];
                    std::vector<std::uint32_t> lps;
                    append_mask_lps(affinity, lps);
                    for (std::uint32_t lp : lps) {
                        numa_of_lp.emplace_back(global_lp(affinity.Group, lp), node);
                    }
                }
            }
            numa_offset += info->Size;
        }
    }
    const auto numa_lookup = [&numa_of_lp](std::uint32_t key) -> std::uint32_t {
        for (const auto& entry : numa_of_lp) {
            if (entry.first == key) return entry.second;
        }
        return 0xFFFFFFFFu;
    };

    // ---- 排序：核按最小 LP（跨组用 group*64+lp 作为全局键）升序 ----
    std::sort(cores.begin(), cores.end(), [](const cpu_core_info& lhs, const cpu_core_info& rhs) {
        return global_lp(lhs.group, lhs.lps.front()) < global_lp(rhs.group, rhs.lps.front());
    });

    // ---- 编号 + NUMA 关联 + 异构判定 ----
    std::uint8_t first_efficiency = 0;
    bool have_efficiency = false;
    bool heterogeneous = false;
    for (std::size_t i = 0; i < cores.size(); ++i) {
        cores[i].core_id = static_cast<std::uint32_t>(i);
        cores[i].numa_node = numa_lookup(global_lp(cores[i].group, cores[i].lps.front()));

        if (!have_efficiency) {
            first_efficiency = cores[i].efficiency_class;
            have_efficiency = true;
        } else if (cores[i].efficiency_class != first_efficiency) {
            heterogeneous = true;
        }
    }

    topo.cores = std::move(cores);
    topo.physical_cores = static_cast<std::uint32_t>(topo.cores.size());
    topo.heterogeneous = heterogeneous;
    topo.valid = topo.logical_threads > 0 && topo.physical_cores > 0;
    return topo;
}

#else  // !_WIN32

cpu_topology query_topology_unsupported() {
    cpu_topology topo;
    topo.valid = false;
    topo.processor_groups = 1;
    topo.logical_threads = fallback_logical_threads();
    // TODO(Linux)：解析 /sys/devices/system/cpu/cpuN/topology/thread_siblings_list
    //               + physical_package_id / core_id，填充 cores（组内 LP 下标）。
    // TODO(macOS)：sysctlbyname("hw.physicalcpu") 取物理核数；
    //              hw.logicalcpu 取逻辑线程数；无处理器组概念（group 恒 0）。
    return topo;
}

#endif  // _WIN32

cpu_topology query_topology_uncached() {
#if defined(_WIN32)
    return query_topology_windows();
#else
    return query_topology_unsupported();
#endif
}

}  // namespace

// ==============================================================================
// 对外接口
// ==============================================================================

cpu_topology query_topology() {
    // 进程内缓存：拓扑在整个进程生命周期内不变，只查询一次（线程安全初始化）
    static const cpu_topology cached = query_topology_uncached();
    return cached;
}

std::uint32_t logical_thread_count() {
#if defined(_WIN32)
    const DWORD n = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    if (n > 0) return static_cast<std::uint32_t>(n);
#endif
    return fallback_logical_threads();
}

}  // namespace runtime::device
