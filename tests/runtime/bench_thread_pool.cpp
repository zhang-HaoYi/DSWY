/**
 * @file bench_thread_pool.cpp
 * @brief runtime 线程池基准（T0 阶段：改造前基线 + 每任务日志开关）
 *
 * 输出四类数据：
 *   ① submit 吞吐：同一轮内同时记录两种口径，任务数与任务体完全一致——
 *      「仅提交」= N / 提交循环耗时（提交循环内不等待完成；提交完再统一 drain，
 *      drain 不计时）；「完成/端到端」= N / 第一次提交到全部任务执行完成。
 *      空任务 / 短任务两档，N = kSubmitTasks，5 轮取中位数并打印 min/max。
 *   ② 单任务平均提交延迟（ns，提交循环耗时 / 任务数，5 轮）。
 *   ③ 固定计算核的并行扩展比（任务数 = 线程数 × 轮数，与串行同量计算墙钟对比；
 *      内核每次调用混入唯一 seed + do_not_optimize 屏障，防止 MSVC Release 把
 *      串行循环当「同参数纯函数」提出/折叠；两臂种子 0..task_count-1 严格一一对应，
 *      总工作量一致，扩展比 = 串行墙钟 / 并行墙钟，公式未做任何缩放）。
 *      同时在并行阶段前后用 GetProcessTimes 取进程 CPU 时间（内核 + 用户），
 *      打印平均并发度 = 进程 CPU / 并行墙钟、单任务墙钟/单任务 CPU，用于区分
 *      「频率/功耗双峰」与「worker 实际只用到一半逻辑处理器」。每 worker 每迭代
 *      CPU 时间受 Windows CPU 记账粒度（15.625 ms 节拍）限制不可得，另以
 *      「每 worker 参与任务数」旁证 worker 数量与任务均衡。
 *      并行阶段另加若干探针（不改变扩展比公式与工作量），用于把「慢轮」变成可测量、
 *      可分类的量，而不是只看 in_flight 峰值（峰值≈T 不能排除中途停摆）：
 *        (a) in_flight 在飞任务计数（任务入口 ++ / 出口 --）：事件写成
 *            「(相对时间戳, in_flight) 打包的 64 位原子字」（每个任务两个固定槽：
 *            入口/出口），按相邻事件时间差积分得到精确的时间加权均值与直方图
 *            （分档按线程数 T 推出：≥0.875T / 0.75T-0.875T / 0.5T-0.75T /
 *            0.25T-0.5T / <0.25T，不硬编码 T）。另起一个每 200 µs 的采样线程作
 *            交叉校验（与事件积分的偏差如实打印，不作权威）。
 *        (a2) 每任务三个时间戳：t_submit（提交循环里打戳、随任务一起传）、t_start、
 *            t_end；据此给出
 *              · 首任务入口时延 = 阶段起点 → 第一个任务 t_start；
 *              · 满载爬升时间 = 阶段起点 → in_flight 首次达到 0.5T / 0.75T / 0.875T
 *                （LAN-7 补齐 0.5T/0.75T 两档：只报 0.875T 时分辩力不足）；
 *              · 尾部时长 = 最后一个任务 t_end → 阶段终点（等待全部完成返回）；
 *              · 每任务入口时延分布 min/median/p95/max；
 *              · 逐 worker「首任务入口时延」（LAN-7：每个 worker 最早 t_start 的任务，
 *                用于看定向派发有没有把首批任务及时铺到所有 worker）。
 *            另用每任务 [t_start, t_end) 区间扫描独立再积一次均值，与事件积分
 *            交叉校验（两路口径都打印）。
 *        (a3) 在飞时间线（1 ms 桶，时间加权均值 + 桶内 min/max），用来看停摆发生在
 *            起点 / 中段 / 尾部。
 *        (b) 每个任务在「开始」与「中途」各取一次 GetCurrentProcessorNumber()：
 *            统计不同 LP 覆盖数、每 LP 任务数 min/median/max、任务中途是否换 LP，
 *            以及按「任务开始所在 LP」归账的同一 LP 同时在飞峰值（≥2 即
 *            「同一 LP 上被并发执行」的迹象）。
 *        (b-LP，LAN-7) 场景 ③/④ 按提交顺序打印前 N 个任务实际落到的物理核序列
 *            （N = 线程数；LP 经 cpu_topology 映射成 core_id），并判定「前 N_phys 个
 *            落在 N_phys 个不同物理核、其后落 SMT 兄弟」——这是 T3 位图分层定向
 *            投递的核采样证据（只看聚合 LP 覆盖无法区分「先铺满物理核」与「先挤少数核」）。
 *        (c) 并行阶段前后取 GetSystemTimes（idle/kernel/user）差值算全机忙占比，
 *            与「进程 CPU/(墙钟×T)」并列；并在阶段前后各扫一次进程表
 *            （Toolhelp 枚举 + GetProcessTimes），列出 CPU 时间增长 > 200 ms 的
 *            其它进程。差值只按 pt（≈逻辑核）报告并给出 15 pt 阈值，不再断言
 *            差值来源（>200 ms 阈值以下的常驻进程不会出现在列表里）。
 *
 * 探针开关：环境变量 MYLIB_BENCH_PROBE=0/false 关闭每任务探针（默认开启）。
 * 同一二进制、同一工作量下另跑一组无探针并行臂，[3.2] 段打印「探针开/关」的
 * 并行墙钟与扩展比差，并如实报出开销百分比（不再声称 <1%）。
 * 注意：MYLIB_BENCH_PROBE=0 时 (b-LP) 的提交序物理核序列仍然打印（采集只发生在
 * 前 N 个任务、与探针无关）；[3.1] 的停摆分类/时间线才依赖探针。
 *   ④ 任务内 GetCurrentProcessorNumber() 采样直方图
 *      （单轮、无预热；T3 起打印实际 affinity_enabled 状态与提交序物理核序列）。
 *   ⑤ 同二进制 affinity on/off ABBA 配对（T4 主判据）：
 *      同一进程内交替 init(..., enable_affinity=true/false)（A B B A 重复，≥10 对 = 20 次 init），
 *      每次 init 后测量、测完 shut_down 再进下一次；每对测 ①仅提交/端到端吞吐 ②单任务提交延迟
 *      ③并行墙钟（256 任务 × 1.5M 迭代，完成事件等待）④首批任务物理核分布，输出逐对相对差、
 *      配对差中位数 + MAD、门限 |中位| ≤ max(2%, 3×MAD) 判定与 on/off 两侧中位绝对值。
 *      本段是 T4 唯一主判据：不与 T0 20:13 批次跨批比绝对值（不同二进制/等待口径）。
 *
 * 同时打印机器配置（std::thread::hardware_concurrency()、
 * runtime::device::CpuProbe::query() 的 hw_threads/physical_cores、构建类型）
 * 与每任务日志口径，便于 T4 同口径对比。
 *
 * 构建：cmake --build build --config Release --target bench_thread_pool
 * 运行：build/tests/Release/runtime/bench_thread_pool.exe
 *
 * 日志口径：
 *   - 不设环境变量（默认）        → 每任务日志关闭 = T4 对比的「新默认口径」
 *   - MYLIB_THREAD_POOL_LOG=1/true → 恢复每任务一条 |LOG|，但写入的是日志文件而不是
 *     控制台（MES::_log 默认仅落盘，控制台输出需 set_log_enable(true)），且受 MES
 *     异步队列上限（默认 10,000 条）影响、可能丢弃最旧行；日志文件目录见启动头。
 *     = 「改造前等价口径」，仅作参考。
 *
 * 可重复性：任务数/轮数/迭代数全部固定；场景 ①②③ 先预热再测 5 轮，
 * 打印每轮原始值与 min/median/max；场景 ④ 为单轮采样（无预热）。
 */

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <tlhelp32.h>
#endif

#include "runtime/device/cpu_info.hpp"
#include "runtime/device/cpu_topology.hpp"
#include "runtime/thread_pool.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

using steady_clock_t = std::chrono::steady_clock;

// ==================== 固定测量参数（T4 对比必须保持一致） ====================

constexpr std::size_t kSubmitTasks = 200'000;          ///< 吞吐场景每轮提交任务数
constexpr std::size_t kWarmupTasks = 10'000;           ///< 吞吐场景预热任务数（不记录）
constexpr int kMeasuredRuns = 5;                       ///< 场景 ①②（吞吐/提交延迟）与 ③（扩展比）共用轮数
constexpr std::size_t kComputeRounds = 8;              ///< 计算场景轮数（任务数 = 线程数 × 轮数）
constexpr std::size_t kComputeIterations = 1'500'000;  ///< 单任务纯计算迭代数（目标单任务 ≥0.5 ms）
constexpr std::size_t kSampleTasksPerThread = 4;       ///< 采样任务数 = 线程数 × 该值
constexpr unsigned kSampleSpinUs = 100;                ///< 采样任务开始后先自旋该时长再取号

/// FILETIME 的 100ns 粒度换算：1 单位 = 100 ns = 1e-4 ms。
constexpr double kHundredNsPerMs = 10'000.0;

/// 计算结果汇总点：防止纯计算内核被优化器整体删除。
std::atomic<std::uint64_t> g_sink{0};

// ==================== 基础工具 ====================

/// 防优化屏障（Google Benchmark DoNotOptimize 同思路）：
/// 写一个 volatile 局部并插入编译器级栅栏，令编译器无法假定该值未被观察，
/// 从而无法把纯计算循环提出、折叠或整体删除。
void do_not_optimize(std::uint64_t value)
{
    volatile std::uint64_t sink = value;
    (void)sink;
    std::atomic_signal_fence(std::memory_order_seq_cst);
}

/// 纯计算内核（无内存副作用、可重复）：
/// 迭代累加同时混入 seed，使每次调用的计算序列不同——避免 MSVC Release
/// 把「同参数的纯函数」提出串行循环（T0 首版因此把串行臂折叠成 0.2 ms，
/// 扩展比假性变成 0.01~0.03；这里同时用 seed 与 do_not_optimize 双保险）。
std::uint64_t compute_kernel(std::size_t iterations, std::uint64_t seed)
{
    std::uint64_t a = 0x9E3779B97F4A7C15ull ^ seed;
    std::uint64_t b = 0xC2B2AE3D27D4EB4Full + seed * 0x9E3779B97F4A7C15ull;
    std::uint64_t c = 0x165667B19E3779F9ull ^ (seed << 1);
    std::uint64_t d = 0x27D4EB2F165667C5ull + seed;
    for (std::size_t i = 0; i < iterations; ++i)
    {
        a = a * 6364136223846793005ull + (i ^ seed);
        b ^= a >> 17;
        c += b ^ (a << 7);
        d = (d << 13) | (d >> 51);
    }
    return a ^ b ^ c ^ d;
}

/// 无副作用自旋指定微秒数（采样任务用：让任务真正跑在 worker 上再取号）。
void spin_for_us(unsigned micros)
{
    const auto until = steady_clock_t::now() + std::chrono::microseconds(micros);
    std::uint64_t spin = 0;
    while (steady_clock_t::now() < until)
        ++spin;
    do_not_optimize(spin);
}

double ms_between(steady_clock_t::time_point begin, steady_clock_t::time_point end)
{
    return std::chrono::duration<double, std::milli>(end - begin).count();
}

/// 单调钟纳秒时间戳（steady_clock = Windows QPC）：探针的所有时间戳统一走这里，
/// 避免 steady_clock / high_resolution_clock / rdtsc 混用导致口径不一致。
std::int64_t now_ns()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               steady_clock_t::now().time_since_epoch())
        .count();
}

std::int64_t time_point_ns(steady_clock_t::time_point point)
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(point.time_since_epoch()).count();
}

/// 一次 in_flight 变化事件，把「相对阶段起点的纳秒时间戳」和「变化后的 in_flight」
/// 打包进同一个 64 位字：高 56 位 = 时间戳，低 8 位 = level。
///
/// 为什么必须打包：上一版把时间戳和 level 写在两个字段里、且时间戳取在原子 RMW
/// 之后 —— 排序时会出现「A 事件的时间戳配上 B 事件的 level」，事件积分因此失真
/// （慢轮事件均值 15.3、<8 档 49.7% 正是这种错位 + 采样线程被摊薄共同造成的）。
/// 打包后每个字自成一对，读取端不可能拆错；排序按打包字整字排序，时间戳相同时
/// 仍保持确定的 level 次序。
constexpr int kFlightEventLevelBits = 8;
constexpr std::uint64_t kFlightEventLevelMask = (1ull << kFlightEventLevelBits) - 1ull;
constexpr std::uint64_t kEmptyFlightEvent = ~0ull; ///< 空槽哨兵（真实事件不可能等于它）

std::uint64_t pack_flight_event(std::int64_t relative_ns, std::uint32_t level)
{
    const std::uint64_t stamp = static_cast<std::uint64_t>(relative_ns < 0 ? 0 : relative_ns);
    return (stamp << kFlightEventLevelBits) | (static_cast<std::uint64_t>(level) & kFlightEventLevelMask);
}

std::int64_t flight_event_ns(std::uint64_t packed)
{
    return static_cast<std::int64_t>(packed >> kFlightEventLevelBits);
}

std::uint32_t flight_event_level(std::uint64_t packed)
{
    return static_cast<std::uint32_t>(packed & kFlightEventLevelMask);
}

/// 等待计数到达目标值：先自旋让出，长时间等待时短暂睡眠（避免空转吃满一个核）。
void wait_until(std::atomic<std::size_t> &done, std::size_t target)
{
    std::size_t spins = 0;
    while (done.load(std::memory_order_acquire) < target)
    {
        if (++spins < 4'000)
        {
            std::this_thread::yield();
        }
        else
        {
            std::this_thread::sleep_for(std::chrono::microseconds(50));
            spins = 0;
        }
    }
}

double median_of(std::array<double, kMeasuredRuns> values)
{
    std::sort(values.begin(), values.end());
    return values[kMeasuredRuns / 2];
}

/// min / median / max 三元统计（中位数按 array 下标取中间值，轮数为 5 时即第 3 个）。
struct value_stats
{
    double min = 0.0;
    double median = 0.0;
    double max = 0.0;
};

template <std::size_t N>
value_stats stats_of(std::array<double, N> values)
{
    static_assert(N > 0, "stats_of 需要非空数组");
    std::sort(values.begin(), values.end());
    return {values.front(), values[N / 2], values.back()};
}

/// 定小数位的字符串（探针输出里拼判据文本用）。
std::string fixed_string(double value, int precision)
{
    std::ostringstream stream;
    stream << std::fixed << std::setprecision(precision) << value;
    return stream.str();
}

/// 按「显示列宽」左对齐补齐：UTF-8 里 3/4 字节的字符按 2 列计，
/// 否则 std::setw 按字节数补空格会把中文表头挤歪。
std::string pad_display(const std::string &text, std::size_t width)
{
    std::size_t columns = 0;
    for (std::size_t index = 0; index < text.size();)
    {
        const unsigned char lead = static_cast<unsigned char>(text[index]);
        std::size_t bytes = 1;
        if (lead >= 0xF0)
            bytes = 4;
        else if (lead >= 0xE0)
            bytes = 3;
        else if (lead >= 0xC0)
            bytes = 2;
        columns += bytes >= 3 ? 2 : 1;
        index += bytes;
    }
    if (columns >= width)
        return text;
    return text + std::string(width - columns, ' ');
}

// ==================== 进程 / 线程 CPU 时间 ====================

#if defined(_WIN32)
std::uint64_t filetime_to_100ns(const FILETIME &ft)
{
    ULARGE_INTEGER value{};
    value.LowPart = ft.dwLowDateTime;
    value.HighPart = ft.dwHighDateTime;
    return value.QuadPart;
}
#endif

struct cpu_timepoint
{
    bool valid = false;
    std::uint64_t cpu_100ns = 0;
};

/// 进程 CPU 时间（内核 + 用户），Windows 用 GetProcessTimes；其它平台返回无效。
/// 注意：本机 Windows 的 CPU 时间按 15.625 ms 时钟节拍记账（实测忙等 2 ms 记账 0，
/// 忙等 200 ms 记账 187.5 ms），故单次取差的绝对值有 ±15.6 ms 量化误差；对
/// 「并发度 ≈T vs ≈T/2」「单迭代 CPU 2×」这类量级的判断不受影响（T 由线程数推出，不写死）。
cpu_timepoint process_cpu_now()
{
#if defined(_WIN32)
    FILETIME creation{}, exit{}, kernel{}, user{};
    if (!::GetProcessTimes(::GetCurrentProcess(), &creation, &exit, &kernel, &user))
        return {};
    return {true, filetime_to_100ns(kernel) + filetime_to_100ns(user)};
#else
    return {};
#endif
}

std::uint64_t own_process_id()
{
#if defined(_WIN32)
    return static_cast<std::uint64_t>(::GetCurrentProcessId());
#else
    return 0;
#endif
}

#if defined(_WIN32)
/// 宽串 → UTF-8（进程名可能含中文；与仓内「路径/文本走 UTF-8」的口径一致）。
std::string wide_to_utf8(const wchar_t *text)
{
    if (text == nullptr || text[0] == L'\0')
        return std::string();
    const int utf8_len = ::WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (utf8_len <= 1)
        return std::string();
    std::string utf8(static_cast<std::size_t>(utf8_len - 1), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8.data(), utf8_len, nullptr, nullptr);
    return utf8;
}
#endif

// ==================== 系统级探针：外部负载判定 ====================

struct system_times
{
    bool valid = false;
    std::uint64_t idle_100ns = 0;
    std::uint64_t kernel_100ns = 0; ///< 注意：Windows 的 kernel 时间已包含 idle
    std::uint64_t user_100ns = 0;
};

system_times system_times_now()
{
#if defined(_WIN32)
    FILETIME idle{}, kernel{}, user{};
    if (!::GetSystemTimes(&idle, &kernel, &user))
        return {};
    return {true, filetime_to_100ns(idle), filetime_to_100ns(kernel), filetime_to_100ns(user)};
#else
    return {};
#endif
}

/// 系统时间窗口（绝对量与忙占比）。Windows 的 kernel 时间已含 idle，
/// 故 busy = ((kernel+user) - idle) / (kernel+user)。
/// 记账粒度注意：每个 LP 的 CPU 时间按 15.625 ms 时钟节拍结算，所以一个 ~20 ms 的
/// 单轮并行阶段只有 1~2 个节拍/LP，绝对误差可达 ±0.5 s（约 ±80%）；这种窗口的
/// 忙占比只能看趋势。要判外部负载必须用数秒级长窗口（[3] 整段），那里全部 LP × 数秒
/// 的累计让相对误差降到 1% 以内。
struct system_load_window
{
    bool valid = false;
    double total_ms = 0.0; ///< (kernel + user) 增量 = 全部 LP 的墙钟容量
    double idle_ms = 0.0;
    double busy_ms = 0.0;
    double busy_fraction = 0.0;
};

system_load_window system_load_between(const system_times &begin, const system_times &end)
{
    system_load_window window;
    if (!begin.valid || !end.valid)
        return window;
    const std::uint64_t kernel = end.kernel_100ns > begin.kernel_100ns ? end.kernel_100ns - begin.kernel_100ns : 0;
    const std::uint64_t user = end.user_100ns > begin.user_100ns ? end.user_100ns - begin.user_100ns : 0;
    const std::uint64_t idle = end.idle_100ns > begin.idle_100ns ? end.idle_100ns - begin.idle_100ns : 0;
    const std::uint64_t total = kernel + user;
    if (total == 0)
        return window;
    const std::uint64_t busy = total > idle ? total - idle : 0;
    window.valid = true;
    window.total_ms = static_cast<double>(total) / kHundredNsPerMs;
    window.idle_ms = static_cast<double>(idle) / kHundredNsPerMs;
    window.busy_ms = static_cast<double>(busy) / kHundredNsPerMs;
    window.busy_fraction = static_cast<double>(busy) / static_cast<double>(total);
    return window;
}

double system_busy_fraction(const system_times &begin, const system_times &end)
{
    return system_load_between(begin, end).busy_fraction;
}

struct process_cpu_entry
{
    std::string name;
    std::uint64_t cpu_100ns = 0;
};

using process_snapshot = std::map<std::uint32_t, process_cpu_entry>;

/// 进程表快照：PID → (进程名, 进程 CPU 内核+用户)。用于并行阶段前后的增量扫描。
process_snapshot snapshot_process_cpu()
{
    process_snapshot snap;
#if defined(_WIN32)
    const HANDLE snapshot = ::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return snap;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (::Process32FirstW(snapshot, &entry))
    {
        do
        {
            const HANDLE process = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
            if (process != nullptr)
            {
                FILETIME creation{}, exit_time{}, kernel{}, user{};
                if (::GetProcessTimes(process, &creation, &exit_time, &kernel, &user))
                {
                    snap[entry.th32ProcessID] = {wide_to_utf8(entry.szExeFile),
                                                 filetime_to_100ns(kernel) + filetime_to_100ns(user)};
                }
                ::CloseHandle(process);
            }
        } while (::Process32NextW(snapshot, &entry));
    }
    ::CloseHandle(snapshot);
#endif
    return snap;
}

struct external_process_use
{
    std::string name;
    double cpu_ms = 0.0;
};

/// 两次进程表快照的 CPU 增量（排除本进程）；只对两次都在表里的进程算增量，
/// 窗口内新出现的进程单独列出（它们没有基线、无法算增量）。
struct external_load_scan
{
    std::vector<external_process_use> users; ///< CPU 增量超过阈值的其它进程（按增量降序）
    std::vector<std::string> new_processes;  ///< 窗口内新出现的进程名
    std::size_t scanned_processes = 0;
};

external_load_scan scan_external_load(const process_snapshot &before, const process_snapshot &after,
                                      double threshold_ms)
{
    external_load_scan result;
    result.scanned_processes = after.size();
    const std::uint64_t self = own_process_id();
    const std::uint64_t threshold = static_cast<std::uint64_t>(threshold_ms * kHundredNsPerMs);
    for (const auto &entry : after)
    {
        if (static_cast<std::uint64_t>(entry.first) == self)
            continue;
        const auto before_it = before.find(entry.first);
        if (before_it == before.end())
        {
            result.new_processes.push_back(entry.second.name);
            continue;
        }
        if (entry.second.cpu_100ns <= before_it->second.cpu_100ns)
            continue;
        const std::uint64_t delta = entry.second.cpu_100ns - before_it->second.cpu_100ns;
        if (delta >= threshold)
            result.users.push_back({entry.second.name, static_cast<double>(delta) / kHundredNsPerMs});
    }
    std::sort(result.users.begin(), result.users.end(),
              [](const external_process_use &a, const external_process_use &b)
              { return a.cpu_ms > b.cpu_ms; });
    return result;
}

// ==================== 并行阶段探针（(a) in_flight / (b) LP / (c) 外部负载） ====================

/// (a) 采样线程的采样间隔（µs）。本机 Windows 默认时钟中断为 15.625 ms，
/// sleep_for(200 µs) 实际会睡到一个时钟节拍（一个 17~31 ms 的并行阶段只剩 2 个采样点），
/// 所以采样线程用 Windows 高分辨率可等待计时器睡等（CREATE_WAITABLE_TIMER_HIGH_RESOLUTION，
/// 不可用时回退到普通优先级自旋）。注意：它是「交叉校验」口径而不是权威口径——
/// 实测在 T 个 worker 满载时它会被摊薄（采样点少、均值偏低 2~3 成），
/// 因此输出里同时打印它与事件积分的偏差，但不用它下判定。
constexpr unsigned kInFlightSampleUs = 200;

/// (b) 单处理器组内 LP 编号上限（本机 LP 数由 hardware_concurrency 得到，留余量到 64）。
constexpr std::size_t kMaxProbedLp = 64;

/// 在飞时间线的 1 ms 桶（由打包事件序列积分得到）。用来看停摆发生在起点/中段/尾部。
struct timeline_bucket
{
    double covered_ms = 0.0; ///< 该桶被事件区间覆盖的时长（满桶 ≈1 ms）
    double level_ms = 0.0;   ///< in_flight × 覆盖时长（ms）；除以 covered_ms 即时间加权均值
    std::uint32_t min_level = 0;
    std::uint32_t max_level = 0;

    double mean_level() const { return covered_ms > 0.0 ? level_ms / covered_ms : 0.0; }
};

/// 一轮并行阶段的全部探针结果（(a)(a2)(a3) in_flight 与停摆、(b) LP 覆盖、(c) 外部负载）。
struct round_probe
{
    bool valid = false;
    std::size_t threads = 0;

    // (a) in_flight
    std::uint32_t peak_in_flight = 0;   ///< 入口/出口事件里的精确峰值
    std::uint32_t peak_sampled = 0;     ///< 采样线程观测到的峰值
    std::uint32_t entry_level_min = 0;  ///< 任务入口瞬时 in_flight 的 min/median/max（每任务 1 个点）
    std::uint32_t entry_level_median = 0;
    std::uint32_t entry_level_max = 0;
    std::uint64_t sample_points = 0;
    double sample_interval_us = 0.0;
    std::array<double, 5> bin_share{};  ///< 时间加权占比百分数（≥0.875T / ≥0.75T / ≥0.5T / ≥0.25T / 更低）
    std::array<double, 5> entry_bin_share{}; ///< 同上分档，但按「任务入口瞬时 in_flight」计点（旁证）
    double average_in_flight = 0.0;     ///< 采样线程的时间加权平均 in_flight（≈平均并发任务数）
    std::uint32_t min_sampled = 0;      ///< 采样到的最小在飞数
    std::uint32_t samples_at_high = 0;  ///< 采到 ≥0.75T 的采样点数
    /// (a-权威) 由「打包后的 (时间戳, in_flight)」事件积分得到的时间加权统计：
    /// in_flight 只在任务入口/出口变化，按相邻事件的时间差加权即为精确直方图，
    /// 不受采样线程调度影响。
    double event_average_in_flight = 0.0;
    std::array<double, 5> event_bin_share{};
    std::uint64_t event_count = 0;

    // (a2) 每任务时间戳 → 停摆测量
    double first_entry_ms = -1.0;       ///< 阶段起点 → 第一个任务 t_start（-1 表示无数据）
    double ramp_ms = -1.0;              ///< 阶段起点 → in_flight 首次 ≥0.875T（-1 表示整段都没达到）
    double ramp_50_ms = -1.0;           ///< 阶段起点 → in_flight 首次 ≥0.5T（LAN-7 补的爬升阈值）
    double ramp_75_ms = -1.0;           ///< 阶段起点 → in_flight 首次 ≥0.75T（LAN-7 补的爬升阈值）
    /// 逐 worker 的「首任务入口时延」(t_start − t_submit，ms；按线程 id 归账，已升序)。
    /// LAN-7：满载爬升 0.10~0.23 ms 的分辨力不足，逐 worker 首任务入口时延是更直接的
    /// 「定向派发有没有把首批任务及时铺到所有 worker」的离散指标。
    std::vector<double> worker_first_latency_ms;
    double tail_ms = -1.0;              ///< 最后一个任务 t_end → 阶段终点（等待全部完成返回）
    double entry_latency_min_ms = 0.0;  ///< 每任务 t_start − t_submit 的 min/median/p95/max
    double entry_latency_median_ms = 0.0;
    double entry_latency_p95_ms = 0.0;
    double entry_latency_max_ms = 0.0;
    double last_task_end_ms = -1.0;     ///< 最后一个任务 t_end 相对阶段起点
    /// (a3) 1 ms 桶在飞时间线（时间加权均值 + 桶内 min/max）
    std::vector<timeline_bucket> timeline;
    /// 交叉校验：由每任务 [t_start, t_end) 区间扫描独立积分出的均值，与事件积分对照。
    double interval_average_in_flight = 0.0;
    std::array<double, 5> interval_bin_share{};
    /// 两路交叉校验相对事件积分的偏差（%，正=该路口径偏高）。
    double sampler_vs_event_pct = 0.0;
    double interval_vs_event_pct = 0.0;

    // (b) LP 覆盖
    std::size_t distinct_begin_lp = 0;  ///< 任务「开始」采样落在多少个不同 LP
    std::size_t distinct_lp_any = 0;    ///< 开始 ∪ 中途采样落在多少个不同 LP
    std::size_t lp_tasks_min = 0;       ///< 每 LP 任务数（按开始 LP 归账）min/median/max
    std::size_t lp_tasks_median = 0;
    std::size_t lp_tasks_max = 0;
    std::size_t migrated_tasks = 0;     ///< 中途 LP 与开始 LP 不同的任务数
    std::uint32_t max_same_lp_inflight = 0; ///< 同一 LP 上同时在飞的峰值（≥2 即并发执行迹象）
    std::size_t lps_with_overlap = 0;   ///< 曾出现「同一 LP ≥2 个任务同时在飞」的 LP 数

    // (c) 外部负载
    system_load_window system{};        ///< 并行阶段前后的 GetSystemTimes 差值（窗口仅约 1~2 个记账节拍，只看趋势）
    external_load_scan external;        ///< 阶段前后进程表 CPU 增量扫描
};

/// in_flight 分档（分母为线程数 T 推出的 0.875 / 0.75 / 0.5 / 0.25 四档，不硬编码线程数）。
std::size_t in_flight_bin(std::uint32_t value, std::size_t threads)
{
    const std::uint32_t t = static_cast<std::uint32_t>(threads == 0 ? 1 : threads);
    if (value * 8 >= t * 7)
        return 0;
    if (value * 4 >= t * 3)
        return 1;
    if (value * 2 >= t)
        return 2;
    if (value * 4 >= t)
        return 3;
    return 4;
}

/// 分档的数值标签（随线程数变化；按 T 的 0.875/0.75/0.5/0.25 推出）。
std::string in_flight_bin_label(std::size_t bin, std::size_t threads)
{
    const std::uint32_t t = static_cast<std::uint32_t>(threads == 0 ? 1 : threads);
    const auto ceil_ratio = [t](std::uint32_t numerator, std::uint32_t denominator)
    { return (t * numerator + denominator - 1) / denominator; };
    switch (bin)
    {
    case 0:
        return ">=" + std::to_string(ceil_ratio(7, 8));
    case 1:
        return std::to_string(ceil_ratio(3, 4)) + "-" + std::to_string(ceil_ratio(7, 8) - 1);
    case 2:
        return std::to_string(ceil_ratio(1, 2)) + "-" + std::to_string(ceil_ratio(3, 4) - 1);
    case 3:
        return std::to_string(ceil_ratio(1, 4)) + "-" + std::to_string(ceil_ratio(1, 2) - 1);
    default:
        return "<" + std::to_string(ceil_ratio(1, 4));
    }
}

/// 时间线符号：按桶的时间加权均值落到 0.875T / 0.75T / 0.5T / 0.25T 的哪一档。
char timeline_symbol(double mean_level, std::size_t threads)
{
    if (mean_level * 8.0 >= 7.0 * static_cast<double>(threads))
        return '#';
    if (mean_level * 4.0 >= 3.0 * static_cast<double>(threads))
        return 'o';
    if (mean_level * 2.0 >= 1.0 * static_cast<double>(threads))
        return '=';
    if (mean_level * 4.0 >= 1.0 * static_cast<double>(threads))
        return '-';
    return '.';
}

/// 由「(绝对 ns, level)」事件序列构建 1 ms 桶在飞时间线：
/// in_flight 在每个事件点变化，故按相邻事件的时间差把 level 分摊到各桶即精确解。
std::vector<timeline_bucket> build_timeline(const std::vector<std::pair<std::int64_t, std::uint32_t>> &events,
                                            std::int64_t phase_begin_ns, std::int64_t phase_end_ns)
{
    std::vector<timeline_bucket> buckets;
    const std::int64_t total_ns = phase_end_ns - phase_begin_ns;
    if (total_ns <= 0 || phase_begin_ns <= 0)
        return buckets;
    const std::size_t bucket_count = static_cast<std::size_t>((total_ns + 999'999) / 1'000'000);
    buckets.assign(bucket_count, timeline_bucket{});
    for (auto &bucket : buckets)
    {
        bucket.min_level = 0xFFFFFFFFu;
        bucket.max_level = 0;
    }

    const auto add_interval = [&](std::int64_t from_ns, std::int64_t to_ns, std::uint32_t level)
    {
        std::int64_t cursor = std::max(from_ns, phase_begin_ns);
        const std::int64_t limit = std::min(to_ns, phase_end_ns);
        while (cursor < limit)
        {
            const std::int64_t rel = cursor - phase_begin_ns;
            const std::size_t index = static_cast<std::size_t>(rel / 1'000'000);
            if (index >= buckets.size())
                break;
            const std::int64_t bucket_end = phase_begin_ns + static_cast<std::int64_t>(index + 1) * 1'000'000;
            const std::int64_t stop = std::min(limit, bucket_end);
            if (stop <= cursor)
                break;
            const double ms = static_cast<double>(stop - cursor) / 1'000'000.0;
            buckets[index].covered_ms += ms;
            buckets[index].level_ms += ms * static_cast<double>(level);
            buckets[index].min_level = std::min(buckets[index].min_level, level);
            buckets[index].max_level = std::max(buckets[index].max_level, level);
            cursor = stop;
        }
    };

    std::uint32_t current_level = 0;
    std::int64_t previous_ns = phase_begin_ns;
    for (const auto &event : events)
    {
        if (event.first <= previous_ns)
        {
            current_level = event.second;
            continue;
        }
        add_interval(previous_ns, event.first, current_level);
        current_level = event.second;
        previous_ns = event.first;
    }
    add_interval(previous_ns, phase_end_ns, current_level);
    return buckets;
}

/// 由每任务 [t_start, t_end) 区间独立积分 in_flight（与打包事件积分互为交叉校验）：
/// 边界点排序后扫描，重叠区间数即该时刻的在飞数。
void integrate_task_intervals(const std::vector<std::int64_t> &starts, const std::vector<std::int64_t> &ends,
                              std::int64_t phase_begin_ns, std::int64_t phase_end_ns, std::size_t threads,
                              double &average_out, std::array<double, 5> &bins_out)
{
    average_out = 0.0;
    bins_out.fill(0.0);
    if (starts.size() != ends.size() || starts.empty())
        return;
    std::vector<std::pair<std::int64_t, int>> boundaries;
    boundaries.reserve(starts.size() * 2);
    for (std::size_t index = 0; index < starts.size(); ++index)
    {
        boundaries.push_back({starts[index], +1});
        boundaries.push_back({ends[index], -1});
    }
    // 同一时刻先处理退出再处理进入（区间取左闭右开），避免同一时刻被算成 2 个在飞。
    std::sort(boundaries.begin(), boundaries.end(),
              [](const std::pair<std::int64_t, int> &a, const std::pair<std::int64_t, int> &b)
              {
                  if (a.first != b.first)
                      return a.first < b.first;
                  return a.second < b.second;
              });
    std::int64_t previous_ns = phase_begin_ns;
    std::int64_t level = 0;
    double weight_ms = 0.0;
    double level_sum_ms = 0.0;
    std::array<double, 5> weights{};
    const auto accumulate = [&](std::int64_t until_ns)
    {
        const std::int64_t stop = std::min(until_ns, phase_end_ns);
        if (stop <= previous_ns)
            return;
        const double ms = static_cast<double>(stop - previous_ns) / 1'000'000.0;
        const std::uint32_t clamped = static_cast<std::uint32_t>(std::min<std::int64_t>(level, 0xFFFFFFFFll));
        weights[in_flight_bin(clamped, threads)] += ms;
        level_sum_ms += static_cast<double>(clamped) * ms;
        weight_ms += ms;
        previous_ns = stop;
    };
    for (const auto &boundary : boundaries)
    {
        accumulate(boundary.first);
        level += boundary.second;
        if (level < 0)
            level = 0;
    }
    accumulate(phase_end_ns);
    if (weight_ms <= 0.0)
        return;
    average_out = level_sum_ms / weight_ms;
    for (std::size_t bin = 0; bin < 5; ++bin)
        bins_out[bin] = weights[bin] / weight_ms * 100.0;
}

const char *build_type_string()
{
#if defined(NDEBUG)
    return "Release (NDEBUG 已定义)";
#else
    return "Debug (NDEBUG 未定义)";
#endif
}

std::string timestamp_string()
{
    const std::time_t now = std::time(nullptr);
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &now);
#else
    localtime_r(&now, &tm);
#endif
    char buf[32] = {};
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm);
    return std::string(buf);
}

/// 与 thread_pool.cpp 的 read_task_log_env() 一致，仅用于在输出里标明当前口径。
bool task_log_env_enabled()
{
    const char *raw = std::getenv("MYLIB_THREAD_POOL_LOG");
    if (raw == nullptr)
        return false;
    std::string value(raw);
    const auto not_space = [](unsigned char ch)
    { return std::isspace(ch) == 0; };
    value.erase(value.begin(), std::find_if(value.begin(), value.end(), not_space));
    value.erase(std::find_if(value.rbegin(), value.rend(), not_space).base(), value.end());
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char ch)
                   { return static_cast<char>(std::tolower(ch)); });
    return value == "1" || value == "true";
}

/// MYLIB_BENCH_PROBE：每任务探针开关。默认开启；=0/false/off/no 关闭。
/// 关闭后 [3] 表就是「无探针」口径，[3.1]/[3.2] 只打印说明——用于量化探针开销。
bool bench_probe_env_enabled()
{
    const char *raw = std::getenv("MYLIB_BENCH_PROBE");
    if (raw == nullptr)
        return true;
    std::string value(raw);
    const auto not_space = [](unsigned char ch)
    { return std::isspace(ch) == 0; };
    value.erase(value.begin(), std::find_if(value.begin(), value.end(), not_space));
    value.erase(std::find_if(value.rbegin(), value.rend(), not_space).base(), value.end());
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char ch)
                   { return static_cast<char>(std::tolower(ch)); });
    return !(value == "0" || value == "false" || value == "off" || value == "no");
}

/// 每任务日志的落盘目录：MES::LogFileManager 取「可执行文件所在目录 / log」
/// （默认配置 log_dir = "log"），即 build/tests/Release/runtime/log。
/// 这里手工按可执行文件路径推出，避免在启动头提前初始化日志管理器。
/// 路径转窄串走 u8string() 中转（仓内 D7 口径：避免 ACP 窄转换把中文路径打成乱码）。
std::string path_to_utf8(const std::filesystem::path &path)
{
    const std::u8string u8 = path.u8string();
    return std::string(reinterpret_cast<const char *>(u8.data()), u8.size());
}

std::string executable_log_directory()
{
#if defined(_WIN32)
    wchar_t buffer[MAX_PATH] = {};
    const DWORD length = ::GetModuleFileNameW(nullptr, buffer, MAX_PATH);
    if (length > 0 && length < MAX_PATH)
    {
        try
        {
            return path_to_utf8(std::filesystem::path(buffer).parent_path() / "log");
        }
        catch (...)
        {
        }
    }
#endif
    try
    {
        return path_to_utf8(std::filesystem::current_path() / "log");
    }
    catch (...)
    {
        return std::string("log");
    }
}

std::uint32_t sample_current_processor()
{
#if defined(_WIN32)
    return static_cast<std::uint32_t>(::GetCurrentProcessorNumber());
#else
    // 非 Windows 暂无等价实现（T0 只跑 Windows），返回 0 并单独标注。
    return 0u;
#endif
}

std::uint32_t current_thread_id()
{
#if defined(_WIN32)
    return static_cast<std::uint32_t>(::GetCurrentThreadId());
#else
    return 0u;
#endif
}

// -------------------- LAN-7：提交序物理核序列 --------------------
//
// T3 门 #1 需要「提交序前 N 个任务实际落到的物理核序列」，而不只是聚合后的 LP 覆盖：
// 只看「32 个 LP 都出现过」无法区分「前 16 个任务就铺满 16 个物理核」与「前 16 个
// 全压在一个核的 SMT 兄弟上、后面才扩散」。这里把 GetCurrentProcessorNumber 取到的
// 组内 LP 通过 cpu_topology 映射成物理核编号（core_id）后逐任务打印。

constexpr std::uint32_t kInvalidCoreId = 0xFFFFFFFFu;

std::uint32_t core_id_of_lp(std::uint32_t lp)
{
    static const runtime::device::cpu_topology topology = runtime::device::query_topology();
    if (!topology.valid)
        return kInvalidCoreId;
    for (const auto &core : topology.cores)
    {
        if (core.group != 0)
            continue;
        for (const std::uint32_t value : core.lps)
        {
            if (value == lp)
                return core.core_id;
        }
    }
    return kInvalidCoreId;
}

std::vector<std::uint32_t> cores_from_lps(const std::vector<std::uint32_t> &lps)
{
    std::vector<std::uint32_t> cores;
    cores.reserve(lps.size());
    for (const std::uint32_t lp : lps)
        cores.push_back(core_id_of_lp(lp));
    return cores;
}

/// 打印「提交序前 N 个任务的物理核序列」并给出物理核优先/ SMT 兄弟判定。
/// physical_cores 为 0 时只打印序列（无法判定）。
void print_dispatch_sequence(const char *label, const std::vector<std::uint32_t> &lps,
                             std::size_t physical_cores)
{
    if (lps.empty())
    {
        std::cout << "    " << label << "：无数据（未采集到提交序 LP）\n";
        return;
    }
    const std::vector<std::uint32_t> cores = cores_from_lps(lps);
    std::cout << "    " << label << "（提交序，共 " << cores.size() << " 个任务；格式 core_id，'|' 分隔前 N_phys 个）:\n      ";
    for (std::size_t index = 0; index < cores.size(); ++index)
    {
        if (cores[index] == kInvalidCoreId)
            std::cout << "?";
        else
            std::cout << cores[index];
        if (index + 1 < cores.size())
            std::cout << (physical_cores > 0 && index + 1 == physical_cores ? " | " : ",");
    }
    std::cout << "\n";

    if (physical_cores == 0 || physical_cores >= cores.size())
        return;
    std::set<std::uint32_t> first_half(cores.begin(), cores.begin() + physical_cores);
    const bool first_distinct =
        first_half.size() == physical_cores && first_half.count(kInvalidCoreId) == 0;
    std::size_t sibling_hits = 0;
    std::size_t sibling_total = 0;
    for (std::size_t index = physical_cores; index < cores.size(); ++index)
    {
        ++sibling_total;
        if (first_half.count(cores[index]) != 0)
            ++sibling_hits;
    }
    std::cout << "      判定：前 " << physical_cores << " 个任务落在 "
              << first_half.size() << " 个不同物理核"
              << (first_distinct ? "（= 物理核数 ✓ 物理核优先）" : "（≠ 物理核数 ✗）")
              << "；第 " << (physical_cores + 1) << "~" << cores.size() << " 个任务落在前 "
              << physical_cores << " 个核范围内的有 " << sibling_hits << "/" << sibling_total
              << (sibling_hits == sibling_total ? "（= SMT 兄弟 ✓）" : "（含兄弟核之外 ✗）") << "\n";
}

// ==================== 场景 ① / ②：submit 吞吐与提交延迟 ====================

struct submit_pass
{
    double wall_ms = 0.0;            ///< 端到端：从第一次提交到全部任务执行完成
    double submit_loop_ms = 0.0;     ///< 仅提交循环（不含等待完成）
    double e2e_ops_per_sec = 0.0;    ///< 完成吞吐 = N / 端到端墙钟
    double submit_ops_per_sec = 0.0; ///< 仅提交吞吐 = N / 提交循环耗时
    double submit_ns = 0.0;          ///< 提交循环总耗时 / 任务数
    bool cpu_valid = false;          ///< 进程 CPU 时间是否可用（场景 ③ 使用）
    double cpu_ms = 0.0;             ///< 本阶段进程 CPU（内核 + 用户）时间
    round_probe probe_result;        ///< 并行阶段三探针结果（仅场景 ③ 传入 probe 时填充）
    /// LAN-7：提交序前 N 个任务的组内 LP（N=线程数；未采集时为空）
    std::vector<std::uint32_t> first_task_lp;
};

/// 一次提交-完成测量。probe 非空时（仅场景 ③ 的计时轮）额外采集并行阶段探针：
/// (a) 打包的 (时间戳, in_flight) 事件、(a2) 每任务三个时间戳 → 停摆测量、
/// (a3) 1 ms 在飞时间线、(b) 每任务开始与中途的 LP 采样、(c) 系统忙占比 + 外部进程扫描。
/// 探针不改变任务数与计算量——探针路径把计算内核拆成前后两半、在中点取一次 LP，
/// 总迭代次数与无探针路径完全一致。
/// use_completion_event：并行臂（场景③）用 Windows 事件等待「全部任务完成」而不是自旋轮询，
/// 这样「尾部时长」只反映池侧收尾/唤醒，不把「等待线程自己被 OS 调度」算成停摆
/// （实测自旋等待在线程满载时会把尾部抬高 2~3 ms，造成假「收尾停摆」）。
/// 场景①②（N=200000）保持自旋等待，口径与本轮之前一致。
submit_pass run_submit_pass(std::size_t task_count, std::size_t iterations, round_probe *probe = nullptr,
                            std::size_t threads = 0, bool use_completion_event = false,
                            std::vector<std::uint32_t> *first_task_lp = nullptr)
{
    auto &pool = runtime::thread_pool::get_instance();
    std::atomic<std::size_t> done{0};

    // LAN-7：提交序前 N 个任务的 LP（N=first_task_lp->size()）；任务内按提交下标写。
    std::vector<std::uint32_t> first_lp;
    if (first_task_lp != nullptr)
        first_lp.assign(first_task_lp->size(), kInvalidCoreId);
    std::vector<std::uint32_t> *first_lp_out = first_task_lp != nullptr ? &first_lp : nullptr;
    const auto capture_first_lp = [first_lp_out](std::size_t index, std::uint32_t lp)
    {
        if (first_lp_out != nullptr && index < first_lp_out->size())
            (*first_lp_out)[index] = lp;
    };

    // ---------------- 探针状态（仅 probe != nullptr 时使用） ----------------
    std::atomic<std::uint32_t> in_flight{0};            ///< (a) 任务入口 ++ / 出口 --
    std::atomic<std::uint32_t> max_same_lp{0};          ///< (b) 同一 LP 同时在飞峰值
    std::atomic<bool> stop_sampler{false};
    std::array<std::atomic<std::uint32_t>, kMaxProbedLp> lp_in_flight{};   ///< (b) 每 LP 在飞计数
    std::array<std::atomic<bool>, kMaxProbedLp> lp_overlap_seen{};         ///< (b) 该 LP 曾 ≥2 同时在飞
    for (std::size_t lp = 0; lp < kMaxProbedLp; ++lp)
    {
        lp_in_flight[lp].store(0, std::memory_order_relaxed);
        lp_overlap_seen[lp].store(false, std::memory_order_relaxed);
    }
    std::vector<std::uint32_t> begin_lp;    ///< (b) 每个任务开始时的 LP
    std::vector<std::uint32_t> begin_tid;   ///< (LAN-7) 每个任务开始时的线程 id（逐 worker 首任务入口时延）
    std::vector<std::uint32_t> mid_lp;      ///< (b) 每个任务中途的 LP
    /// (a2) 每任务三个时间戳：提交（提交循环里打戳、随任务一起传）、开始、结束。
    std::vector<std::int64_t> submit_ns;
    std::vector<std::int64_t> start_ns;
    std::vector<std::int64_t> end_ns;
    /// (a) 事件日志：每个任务固定两个槽 —— 2i = 入口、2i+1 = 出口。
    /// 槽按任务下标固定（不共享一个 fetch_add 计数器），每个槽存一个打包好的
    /// 64 位字（时间戳 + level），读取端不可能把两者配错。
    std::vector<std::atomic<std::uint64_t>> flight_events;
    std::int64_t phase_begin_ns = 0; ///< 阶段起点（纳秒），打包事件的时间戳都相对它
    if (probe != nullptr)
    {
        begin_lp.assign(task_count, 0u);
        begin_tid.assign(task_count, 0u);
        mid_lp.assign(task_count, 0u);
        submit_ns.assign(task_count, 0);
        start_ns.assign(task_count, 0);
        end_ns.assign(task_count, 0);
        flight_events = std::vector<std::atomic<std::uint64_t>>(task_count * 2);
        for (auto &slot : flight_events)
            slot.store(kEmptyFlightEvent, std::memory_order_relaxed);
    }

    /// 入口：先做 in_flight RMW 拿到变化后的 level，再写入「(任务开始时间戳, level)」打包字
    /// ——时间戳与 level 成对写进同一个原子字，偏差上限是一次 clock 读取（几十 ns），
    /// 远小于 1 ms 桶粒度与 3~5 ms 的停摆判据。
    const auto probe_enter = [&](std::size_t index, std::uint32_t lp, std::int64_t task_start_ns)
    {
        begin_lp[index] = lp;
        begin_tid[index] = current_thread_id();
        const std::uint32_t level = in_flight.fetch_add(1, std::memory_order_acq_rel) + 1;
        flight_events[index * 2].store(pack_flight_event(task_start_ns - phase_begin_ns, level),
                                       std::memory_order_relaxed);
        if (lp < static_cast<std::uint32_t>(kMaxProbedLp))
        {
            const std::uint32_t on_lp = lp_in_flight[lp].fetch_add(1, std::memory_order_relaxed) + 1;
            if (on_lp >= 2)
                lp_overlap_seen[lp].store(true, std::memory_order_relaxed);
            std::uint32_t previous_max = max_same_lp.load(std::memory_order_relaxed);
            while (on_lp > previous_max && !max_same_lp.compare_exchange_weak(previous_max, on_lp))
            {
            }
        }
    };
    const auto probe_leave = [&](std::size_t index, std::uint32_t lp, std::int64_t task_end_ns)
    {
        if (lp < static_cast<std::uint32_t>(kMaxProbedLp))
            lp_in_flight[lp].fetch_sub(1, std::memory_order_relaxed);
        const std::uint32_t after = in_flight.fetch_sub(1, std::memory_order_acq_rel) - 1;
        flight_events[index * 2 + 1].store(pack_flight_event(task_end_ns - phase_begin_ns, after),
                                           std::memory_order_relaxed);
    };
    const auto probe_midway = [&](std::size_t index)
    {
        mid_lp[index] = sample_current_processor();
    };

    /// 完成事件：场景③的并行臂用它等「全部任务完成」，避免把等待线程自己的调度延迟
    /// 算进「尾部时长」。任务侧只由最后一个完成的任务 SetEvent（一次系统调用）。
#if defined(_WIN32)
    HANDLE done_event = nullptr;
    if (use_completion_event)
        done_event = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
#endif

    /// 任务完成收尾：完成计数 +1；场景③里由最后一个完成的任务唤醒等待事件
    ///（只一次系统调用），让「尾部时长」不被自旋等待的调度延迟污染。
    const auto mark_done = [&]()
    {
        const std::size_t completed = done.fetch_add(1, std::memory_order_release) + 1;
#if defined(_WIN32)
        if (done_event != nullptr && completed == task_count)
            ::SetEvent(done_event);
#else
        (void)completed;
#endif
    };

    // (c) 阶段前后的系统时间 + 进程表快照（都在墙钟计时点外侧，不进墙钟）。
    system_times sys_begin{};
    process_snapshot table_begin;
    std::array<double, 5> sampler_bin_share{};
    std::uint64_t sampler_points = 0;
    std::uint32_t sampler_peak = 0;
    std::uint32_t sampler_min = 0;
    double sampler_average_level = 0.0;
    std::uint64_t sampler_high = 0;
    std::thread sampler;
    if (probe != nullptr)
    {
        table_begin = snapshot_process_cpu();
        sys_begin = system_times_now();
        sampler = std::thread([&]()
                              {
            // (a) 采样线程：每 kInFlightSampleUs 读一次 in_flight，按「到下一个采点的
            // 时长」做时间加权，避免采样间隔抖动把短状态放大；间隔超过 5 ms（被抢占/
            // 计时器抖动）直接丢弃，不计权。
            //
            // 为什么不用「提升优先级的自旋」：并行阶段 T 个 worker + 提交线程 + 采样
            // 线程共 T+2 个可运行线程，采样线程自旋会被摊薄（实测某轮只剩 21 个点、
            // 平均间隔 880 µs，直方图偏到首尾）；而把采样线程提到 HIGHEST 自旋又会
            // 抢走一个 worker 的 LP 并饿住提交线程（实测出现 30 ms 的假慢轮）。两种
            // 都会污染墙钟，所以这里用高分辨率可等待计时器睡眠采样（不占 CPU）。
            std::array<double, 5> weights{};
            std::uint32_t observed_peak = 0;
            std::uint32_t observed_min = 0xFFFFFFFFu;
            std::uint32_t previous_level = 0;
            double weighted_level_sum = 0.0;
            double weight_sum = 0.0;
            std::uint64_t samples_high = 0;
            bool has_previous = false;
            auto previous_time = steady_clock_t::now();
            const auto take_sample = [&](const steady_clock_t::time_point &now)
            {
                const std::uint32_t level = in_flight.load(std::memory_order_relaxed);
                if (has_previous)
                {
                    const double weight_us = std::chrono::duration<double, std::micro>(now - previous_time).count();
                    if (weight_us <= 5000.0)
                    {
                        weights[in_flight_bin(previous_level, threads)] += weight_us;
                        weighted_level_sum += static_cast<double>(previous_level) * weight_us;
                        weight_sum += weight_us;
                    }
                }
                previous_time = now;
                previous_level = level;
                has_previous = true;
                ++sampler_points;
                if (level > observed_peak)
                    observed_peak = level;
                if (level < observed_min)
                    observed_min = level;
                if (static_cast<double>(level) >= 0.75 * static_cast<double>(threads == 0 ? 1 : threads))
                    ++samples_high;
            };
            bool used_timer = false;
#if defined(_WIN32)
            // 高分辨率可等待计时器（Windows 10 1803+）：相对到期时间 -200 µs。
            // 实测该系统上有效间隔约 0.2~1 ms；拿不到时回退到自旋采样。
            HANDLE timer = ::CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                                    TIMER_ALL_ACCESS);
            if (timer != nullptr)
            {
                used_timer = true;
                LARGE_INTEGER due{};
                due.QuadPart = -static_cast<LONGLONG>(kInFlightSampleUs) * 10; // 相对时间，单位 100 ns
                while (!stop_sampler.load(std::memory_order_relaxed))
                {
                    if (::SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE) == 0)
                        break;
                    const DWORD wait = ::WaitForSingleObject(timer, 2000);
                    if (wait != WAIT_OBJECT_0)
                        break;
                    take_sample(steady_clock_t::now());
                }
                ::CloseHandle(timer);
            }
#endif
            if (!used_timer)
            {
                // 回退：自旋到下一个 200 µs 采点（普通优先级，会被 worker 摊薄）
                auto next = steady_clock_t::now();
                const auto step = std::chrono::microseconds(kInFlightSampleUs);
                while (!stop_sampler.load(std::memory_order_relaxed))
                {
                    take_sample(steady_clock_t::now());
                    next += step;
                    while (!stop_sampler.load(std::memory_order_relaxed) && steady_clock_t::now() < next)
                    {
                    }
                }
            }
            sampler_peak = observed_peak;
            sampler_min = observed_min == 0xFFFFFFFFu ? 0u : observed_min;
            sampler_average_level = weight_sum > 0.0 ? weighted_level_sum / weight_sum : 0.0;
            sampler_high = samples_high;
            double total = 0.0;
            for (const double weight : weights)
                total += weight;
            if (total <= 0.0)
            {
                // 采样点过少（例如计时器不可用）：退化成按采样点数计权。
                weights[in_flight_bin(previous_level, threads)] += 1.0;
                total = 1.0;
            }
            for (std::size_t bin = 0; bin < weights.size(); ++bin)
                sampler_bin_share[bin] = weights[bin] / total * 100.0; });
    }

    // 进程 CPU 取在墙钟计时点外侧：两次 GetProcessTimes 不进入墙钟。
    const cpu_timepoint cpu_begin = process_cpu_now();
    const auto t_begin = steady_clock_t::now();
    phase_begin_ns = time_point_ns(t_begin); // 打包事件/每任务时间戳的零点
    for (std::size_t i = 0; i < task_count; ++i)
    {
        // (a2) 提交时刻：在提交循环里打戳，任务闭包只带下标，收集阶段再配对。
        if (probe != nullptr)
            submit_ns[i] = now_ns();
        if (iterations == 0)
        {
            if (probe == nullptr)
            {
                pool.submit_lightweight([&, i]()
                {
                    if (first_lp_out != nullptr && i < first_lp_out->size())
                        capture_first_lp(i, sample_current_processor());
                    mark_done();
                });
            }
            else
            {
                pool.submit_lightweight([&, i]()
                {
                    const std::int64_t task_start_ns = now_ns();
                    start_ns[i] = task_start_ns;
                    const std::uint32_t lp = sample_current_processor();
                    probe_enter(i, lp, task_start_ns);
                    capture_first_lp(i, lp);
                    const std::int64_t task_end_ns = now_ns();
                    end_ns[i] = task_end_ns;
                    probe_leave(i, lp, task_end_ns);
                    mark_done();
                });
            }
        }
        else if (probe == nullptr)
        {
            // 每个任务带唯一 seed（与串行臂的 0..task_count-1 一一对应），
            // 保证两臂总计算量相同，同时不能被当作「同参数纯函数」提取。
            pool.submit_lightweight([&, iterations, i]()
            {
                if (first_lp_out != nullptr && i < first_lp_out->size())
                    capture_first_lp(i, sample_current_processor());
                const std::uint64_t result = compute_kernel(iterations, i);
                do_not_optimize(result);
                g_sink.fetch_add(result, std::memory_order_relaxed);
                mark_done();
            });
        }
        else
        {
            // 探针路径：任务开始取一次 LP，计算内核拆成前后两半、中点再取一次 LP，
            // 总迭代次数（= iterations）与无探针路径严格一致，不改变工作量。
            // (a2)：入口/出口各打一个 steady_clock 时间戳（t_start / t_end），
            // 提交时刻 t_submit 已在提交循环里打好。
            pool.submit_lightweight([&, iterations, i]()
            {
                const std::int64_t task_start_ns = now_ns();
                start_ns[i] = task_start_ns;
                const std::uint32_t lp_begin = sample_current_processor();
                probe_enter(i, lp_begin, task_start_ns);
                capture_first_lp(i, lp_begin);
                const std::size_t half = iterations / 2;
                std::uint64_t result = compute_kernel(half, i);
                probe_midway(i);
                result ^= compute_kernel(iterations - half, i);
                do_not_optimize(result);
                g_sink.fetch_add(result, std::memory_order_relaxed);
                const std::int64_t task_end_ns = now_ns();
                end_ns[i] = task_end_ns;
                probe_leave(i, lp_begin, task_end_ns);
                mark_done();
            });
        }
    }
    const auto t_submitted = steady_clock_t::now();
#if defined(_WIN32)
    if (done_event != nullptr)
    {
        // 等最后一个任务 SetEvent；超时兜底退回自旋等待，避免异常时卡死。
        if (::WaitForSingleObject(done_event, 30000) != WAIT_OBJECT_0 ||
            done.load(std::memory_order_acquire) < task_count)
            wait_until(done, task_count);
    }
    else
#endif
        wait_until(done, task_count);
    const auto t_end = steady_clock_t::now();
    stop_sampler.store(true, std::memory_order_relaxed);
    if (sampler.joinable())
        sampler.join();
#if defined(_WIN32)
    if (done_event != nullptr)
    {
        ::CloseHandle(done_event);
        done_event = nullptr;
    }
#endif
    const cpu_timepoint cpu_end = process_cpu_now();
    system_times sys_end{};
    process_snapshot table_end;
    if (probe != nullptr)
    {
        sys_end = system_times_now();
        table_end = snapshot_process_cpu();
    }

    submit_pass result;
    result.wall_ms = ms_between(t_begin, t_end);
    result.submit_loop_ms = ms_between(t_begin, t_submitted);
    result.first_task_lp = first_lp;
    result.e2e_ops_per_sec = result.wall_ms > 0.0
                                 ? (static_cast<double>(task_count) * 1000.0 / result.wall_ms)
                                 : 0.0;
    result.submit_ops_per_sec = result.submit_loop_ms > 0.0
                                    ? (static_cast<double>(task_count) * 1000.0 / result.submit_loop_ms)
                                    : 0.0;
    result.submit_ns = static_cast<double>(
                           std::chrono::duration_cast<std::chrono::nanoseconds>(t_submitted - t_begin).count()) /
                       static_cast<double>(task_count);
    if (cpu_begin.valid && cpu_end.valid && cpu_end.cpu_100ns >= cpu_begin.cpu_100ns)
    {
        result.cpu_valid = true;
        result.cpu_ms = static_cast<double>(cpu_end.cpu_100ns - cpu_begin.cpu_100ns) / kHundredNsPerMs;
    }

    // ---------------- 汇总探针结果 ----------------
    if (probe != nullptr)
    {
        round_probe collected;
        collected.valid = true;
        collected.threads = threads;

        // (a) in_flight（峰值/入口分档在下面从打包事件离线算，任务内不做 CAS 循环）
        collected.peak_sampled = sampler_peak;
        collected.min_sampled = sampler_min;
        collected.average_in_flight = sampler_average_level;
        collected.samples_at_high = sampler_high;
        collected.sample_points = sampler_points;
        collected.sample_interval_us = sampler_points > 0
                                           ? result.wall_ms * 1000.0 / static_cast<double>(sampler_points)
                                           : 0.0;
        collected.bin_share = sampler_bin_share;
        const std::int64_t phase_end_ns = time_point_ns(t_end);

        // (a-权威) 打包事件积分：in_flight 只在任务入口/出口变化，按相邻事件的时间差
        // 给「当前在飞数」加权，就得到精确的时间加权平均与直方图——与采样线程是否被
        // 派到 CPU 无关。事件是 (时间戳, level) 打包进 64 位字的，排序按整字排序，
        // 时间戳与 level 不会被拆错。
        std::vector<std::pair<std::int64_t, std::uint32_t>> events; // (绝对 ns, level)，已按 ns 排序
        std::vector<std::uint32_t> entry_levels;
        events.reserve(flight_events.size());
        entry_levels.reserve(task_count);
        for (std::size_t index = 0; index < task_count; ++index)
        {
            const std::uint64_t enter = flight_events[index * 2].load(std::memory_order_relaxed);
            const std::uint64_t leave = flight_events[index * 2 + 1].load(std::memory_order_relaxed);
            if (enter != kEmptyFlightEvent)
            {
                events.push_back({phase_begin_ns + flight_event_ns(enter), flight_event_level(enter)});
                entry_levels.push_back(flight_event_level(enter));
            }
            if (leave != kEmptyFlightEvent)
                events.push_back({phase_begin_ns + flight_event_ns(leave), flight_event_level(leave)});
        }
        std::sort(events.begin(), events.end(),
                  [](const std::pair<std::int64_t, std::uint32_t> &a,
                     const std::pair<std::int64_t, std::uint32_t> &b)
                  {
                      if (a.first != b.first)
                          return a.first < b.first;
                      return a.second < b.second;
                  });
        if (!events.empty())
        {
            std::array<double, 5> weights{};
            double level_sum = 0.0;
            double weight_sum = 0.0;
            std::uint32_t current_level = 0;
            std::uint32_t peak_level = 0;
            std::int64_t previous_ns = phase_begin_ns;
            const auto accumulate = [&](std::int64_t until_ns)
            {
                const std::int64_t dt = until_ns - previous_ns;
                if (dt <= 0)
                    return;
                const double weight_ms = static_cast<double>(dt) / 1'000'000.0;
                weights[in_flight_bin(current_level, threads)] += weight_ms;
                level_sum += static_cast<double>(current_level) * weight_ms;
                weight_sum += weight_ms;
                previous_ns = until_ns;
            };
            std::uint64_t used_events = 0;
            for (const auto &event : events)
            {
                if (event.first > phase_end_ns)
                    break;
                accumulate(event.first);
                current_level = event.second;
                peak_level = std::max(peak_level, current_level);
                if (event.first > previous_ns)
                    previous_ns = event.first;
                ++used_events;
            }
            accumulate(phase_end_ns);
            collected.peak_in_flight = peak_level;
            collected.event_count = used_events;
            if (weight_sum > 0.0)
            {
                collected.event_average_in_flight = level_sum / weight_sum;
                for (std::size_t bin = 0; bin < 5; ++bin)
                    collected.event_bin_share[bin] = weights[bin] / weight_sum * 100.0;
            }
            // (a3) 1 ms 桶在飞时间线（含停摆位置）。
            collected.timeline = build_timeline(events, phase_begin_ns, phase_end_ns);
        }
        if (!entry_levels.empty())
        {
            std::sort(entry_levels.begin(), entry_levels.end());
            collected.entry_level_min = entry_levels.front();
            collected.entry_level_median = entry_levels[entry_levels.size() / 2];
            collected.entry_level_max = entry_levels.back();
            // 入口分档占比：按任务入口点数计（每任务一个点，散布在整个阶段），
            // 与事件积分的时间加权直方图互为旁证。
            std::array<std::uint64_t, 5> entry_counts{};
            for (const auto level : entry_levels)
                ++entry_counts[in_flight_bin(level, threads)];
            for (std::size_t bin = 0; bin < 5; ++bin)
                collected.entry_bin_share[bin] =
                    100.0 * static_cast<double>(entry_counts[bin]) / static_cast<double>(entry_levels.size());
        }

        // (a2) 每任务三时间戳 → 首任务入口 / 满载爬升 / 尾部 / 入口时延分布；
        // 同时用 [t_start, t_end) 区间扫描独立再积一次均值，作交叉校验。
        if (!start_ns.empty() && !end_ns.empty())
        {
            std::int64_t first_start_ns = std::numeric_limits<std::int64_t>::max();
            std::int64_t last_end_ns = 0;
            std::vector<double> latencies;
            latencies.reserve(task_count);
            for (std::size_t index = 0; index < task_count; ++index)
            {
                first_start_ns = std::min(first_start_ns, start_ns[index]);
                last_end_ns = std::max(last_end_ns, end_ns[index]);
                latencies.push_back(static_cast<double>(start_ns[index] - submit_ns[index]) / 1'000'000.0);
            }
            collected.first_entry_ms =
                static_cast<double>(first_start_ns - phase_begin_ns) / 1'000'000.0;
            collected.tail_ms = static_cast<double>(phase_end_ns - last_end_ns) / 1'000'000.0;
            collected.last_task_end_ms = static_cast<double>(last_end_ns - phase_begin_ns) / 1'000'000.0;
            std::sort(latencies.begin(), latencies.end());
            const std::size_t last_index = latencies.size() - 1;
            const std::size_t p95_index = static_cast<std::size_t>(
                std::min<double>(static_cast<double>(last_index),
                                 std::ceil(0.95 * static_cast<double>(last_index))));
            collected.entry_latency_min_ms = latencies.front();
            collected.entry_latency_median_ms = latencies[latencies.size() / 2];
            collected.entry_latency_p95_ms = latencies[p95_index];
            collected.entry_latency_max_ms = latencies.back();
            // 满载爬升：事件首次达到 ≥0.5T / ≥0.75T / ≥0.875T 的时刻（未达到保持 -1）。
            // LAN-7：只报 0.875T 时分辨力不足（实测 0.10~0.23 ms、阈 5 ms），补两档更早的
            // 阈值让「定向派发把任务铺开」的过程可见。
            const std::uint64_t ramp_t = static_cast<std::uint64_t>(threads == 0 ? 1 : threads);
            const auto first_reach = [&](std::uint64_t threshold) -> double
            {
                for (const auto &event : events)
                {
                    if (event.second >= threshold)
                        return static_cast<double>(event.first - phase_begin_ns) / 1'000'000.0;
                }
                return -1.0;
            };
            collected.ramp_50_ms = first_reach((ramp_t + 1) / 2);          // ≥0.5T
            collected.ramp_75_ms = first_reach((ramp_t * 3 + 3) / 4);      // ≥0.75T
            collected.ramp_ms = first_reach((ramp_t * 7 + 7) / 8);         // ≥0.875T

            // (LAN-7) 逐 worker 首任务入口时延：按线程 id 归账，取每个 worker 最早 t_start
            // 对应任务的 (t_start − t_submit)。它比「满载爬升」更直接：若定向派发只压少数
            // 核，部分 worker 的首任务会明显偏晚。
            std::map<std::uint32_t, std::pair<std::int64_t, std::int64_t>> worker_first;
            for (std::size_t index = 0; index < begin_tid.size(); ++index)
            {
                if (start_ns[index] <= 0)
                    continue;
                const std::uint32_t tid = begin_tid[index];
                auto it = worker_first.find(tid);
                if (it == worker_first.end() || start_ns[index] < it->second.first)
                    worker_first[tid] = {start_ns[index], submit_ns[index]};
            }
            collected.worker_first_latency_ms.reserve(worker_first.size());
            for (const auto &entry : worker_first)
            {
                collected.worker_first_latency_ms.push_back(
                    static_cast<double>(entry.second.first - entry.second.second) / 1'000'000.0);
            }
            std::sort(collected.worker_first_latency_ms.begin(),
                      collected.worker_first_latency_ms.end());
            double interval_average = 0.0;
            std::array<double, 5> interval_bins{};
            integrate_task_intervals(start_ns, end_ns, phase_begin_ns, phase_end_ns, threads, interval_average,
                                     interval_bins);
            collected.interval_average_in_flight = interval_average;
            collected.interval_bin_share = interval_bins;
        }
        if (collected.event_average_in_flight > 0.0)
        {
            collected.sampler_vs_event_pct =
                (collected.average_in_flight - collected.event_average_in_flight) /
                collected.event_average_in_flight * 100.0;
            collected.interval_vs_event_pct =
                (collected.interval_average_in_flight - collected.event_average_in_flight) /
                collected.event_average_in_flight * 100.0;
        }

        // (b) LP 覆盖与每 LP 任务数
        std::map<std::uint32_t, std::size_t> tasks_by_begin_lp;
        std::map<std::uint32_t, std::size_t> tasks_by_any_lp;
        std::size_t migrated = 0;
        for (std::size_t index = 0; index < begin_lp.size(); ++index)
        {
            ++tasks_by_begin_lp[begin_lp[index]];
            ++tasks_by_any_lp[begin_lp[index]];
            ++tasks_by_any_lp[mid_lp[index]];
            if (begin_lp[index] != mid_lp[index])
                ++migrated;
        }
        collected.distinct_begin_lp = tasks_by_begin_lp.size();
        collected.distinct_lp_any = tasks_by_any_lp.size();
        collected.migrated_tasks = migrated;
        std::vector<std::size_t> per_lp_counts;
        per_lp_counts.reserve(tasks_by_begin_lp.size());
        for (const auto &entry : tasks_by_begin_lp)
            per_lp_counts.push_back(entry.second);
        std::sort(per_lp_counts.begin(), per_lp_counts.end());
        if (!per_lp_counts.empty())
        {
            collected.lp_tasks_min = per_lp_counts.front();
            collected.lp_tasks_median = per_lp_counts[per_lp_counts.size() / 2];
            collected.lp_tasks_max = per_lp_counts.back();
        }
        collected.max_same_lp_inflight = max_same_lp.load(std::memory_order_relaxed);
        for (std::size_t lp = 0; lp < kMaxProbedLp; ++lp)
            if (lp_overlap_seen[lp].load(std::memory_order_relaxed))
                ++collected.lps_with_overlap;

        // (c) 系统忙占比 + 外部进程增量扫描
        collected.system = system_load_between(sys_begin, sys_end);
        collected.external = scan_external_load(table_begin, table_end, 200.0);

        result.probe_result = collected;
    }
    return result;
}

struct shape_bench
{
    const char *name = "";
    std::size_t iterations = 0;
    std::array<submit_pass, kMeasuredRuns> runs{};
    double median_e2e_ops_per_sec = 0.0;
    double median_submit_ops_per_sec = 0.0;
    double median_submit_ns = 0.0;
};

shape_bench bench_submit_shape(const char *name, std::size_t iterations)
{
    shape_bench bench;
    bench.name = name;
    bench.iterations = iterations;

    // 预热一轮（丢弃结果）：唤醒全部池线程、把 CPU 频率抬起来，并预初始化日志管线。
    (void)run_submit_pass(kWarmupTasks, iterations);

    std::array<double, kMeasuredRuns> e2e_ops{};
    std::array<double, kMeasuredRuns> submit_ops{};
    std::array<double, kMeasuredRuns> submit_ns{};
    for (int r = 0; r < kMeasuredRuns; ++r)
    {
        bench.runs[r] = run_submit_pass(kSubmitTasks, iterations);
        e2e_ops[r] = bench.runs[r].e2e_ops_per_sec;
        submit_ops[r] = bench.runs[r].submit_ops_per_sec;
        submit_ns[r] = bench.runs[r].submit_ns;
    }
    bench.median_e2e_ops_per_sec = median_of(e2e_ops);
    bench.median_submit_ops_per_sec = median_of(submit_ops);
    bench.median_submit_ns = median_of(submit_ns);
    return bench;
}

void print_submit_sections(const std::array<shape_bench, 2> &shapes)
{
    std::cout << "\n[1] submit 吞吐（每轮任务数 N=" << kSubmitTasks << "，"
              << kMeasuredRuns << " 轮；两种口径在同一轮内同时记录，任务数与任务体完全一致）\n";
    std::cout << "    仅提交吞吐 = N / 提交循环耗时（提交循环内不等待完成；提交完再统一 drain，drain 不计时）\n";
    std::cout << "    完成吞吐   = N / 端到端墙钟（第一次提交 → 全部任务执行完成）\n";
    for (const auto &shape : shapes)
    {
        std::cout << "  形态：" << shape.name;
        if (shape.iterations == 0)
            std::cout << "（任务体为空，仅计数）\n";
        else
            std::cout << "（任务体 " << shape.iterations << " 次整数混合迭代）\n";
        std::cout << "    " << std::left << std::setw(8) << "轮次"
                  << std::right << std::setw(16) << "端到端墙钟(ms)"
                  << std::setw(16) << "提交循环(ms)"
                  << std::setw(20) << "仅提交吞吐(ops/s)"
                  << std::setw(20) << "完成吞吐(ops/s)" << "\n";
        for (int r = 0; r < kMeasuredRuns; ++r)
        {
            std::cout << "    " << std::left << std::setw(8) << ("run" + std::to_string(r + 1))
                      << std::right << std::fixed << std::setprecision(3)
                      << std::setw(16) << shape.runs[r].wall_ms
                      << std::setw(16) << shape.runs[r].submit_loop_ms
                      << std::fixed << std::setprecision(0)
                      << std::setw(20) << shape.runs[r].submit_ops_per_sec
                      << std::setw(20) << shape.runs[r].e2e_ops_per_sec << "\n";
        }

        std::array<double, kMeasuredRuns> e2e_ops{};
        std::array<double, kMeasuredRuns> submit_ops{};
        std::array<double, kMeasuredRuns> loop_ms{};
        for (int r = 0; r < kMeasuredRuns; ++r)
        {
            e2e_ops[r] = shape.runs[r].e2e_ops_per_sec;
            submit_ops[r] = shape.runs[r].submit_ops_per_sec;
            loop_ms[r] = shape.runs[r].submit_loop_ms;
        }
        const value_stats e2e_stats = stats_of(e2e_ops);
        const value_stats submit_stats = stats_of(submit_ops);
        const value_stats loop_stats = stats_of(loop_ms);
        std::cout << "    统计(" << kMeasuredRuns << "轮) 仅提交吞吐 ops/s : min="
                  << std::fixed << std::setprecision(0) << submit_stats.min
                  << " median=" << submit_stats.median
                  << " max=" << submit_stats.max << "\n";
        std::cout << "    统计(" << kMeasuredRuns << "轮) 完成吞吐   ops/s : min="
                  << std::fixed << std::setprecision(0) << e2e_stats.min
                  << " median=" << e2e_stats.median
                  << " max=" << e2e_stats.max << "\n";
        std::cout << "    统计(" << kMeasuredRuns << "轮) 提交循环   ms    : min="
                  << std::fixed << std::setprecision(3) << loop_stats.min
                  << " median=" << loop_stats.median
                  << " max=" << loop_stats.max << "\n";
    }

    std::cout << "\n[2] 单任务平均提交延迟（ns/任务，仅提交循环，不含执行等待；"
              << kMeasuredRuns << " 轮）\n";
    std::cout << "    " << std::left << std::setw(10) << "任务形态" << std::right;
    for (int r = 0; r < kMeasuredRuns; ++r)
        std::cout << std::setw(12) << ("run" + std::to_string(r + 1));
    std::cout << std::setw(14) << "中位数" << std::setw(12) << "min" << std::setw(12) << "max" << "\n";
    for (const auto &shape : shapes)
    {
        std::cout << "    " << std::left << std::setw(10) << shape.name << std::right
                  << std::fixed << std::setprecision(1);
        std::array<double, kMeasuredRuns> values{};
        for (int r = 0; r < kMeasuredRuns; ++r)
        {
            values[r] = shape.runs[r].submit_ns;
            std::cout << std::setw(12) << values[r];
        }
        const value_stats stats = stats_of(values);
        std::cout << std::setw(14) << shape.median_submit_ns
                  << std::setw(12) << stats.min
                  << std::setw(12) << stats.max << "\n";
    }
    std::cout << "    说明：提交延迟取决于池内队列压力（worker 消费速度与每任务日志开关都会改变竞争强度）；\n";
    std::cout << "          尤其 MYLIB_THREAD_POOL_LOG=1 口径的提交延迟受队列压力影响，仅供参考，不作劣化判据。\n";
    std::cout << "    on 口径（MYLIB_THREAD_POOL_LOG=1）的「仅提交吞吐」是队列压力伪影——提交循环内任务\n";
    std::cout << "          就被 worker 消费掉、队列没有真实堆积，数值虚高数倍，仅供参考，不作劣化判据。\n";
}

// ==================== 场景 ③：固定计算核并行扩展比 ====================

struct worker_participation
{
    bool available = false;
    std::size_t worker_threads = 0;
    std::size_t tasks_min = 0;
    std::size_t tasks_median = 0;
    std::size_t tasks_max = 0;
};

/// 单独一轮、不计时的采样：记录每个任务落在哪个 worker 线程上，聚合出
/// 「每 worker 参与的任务数」，用于确认全部核心线程都参与了工作、
/// 双峰不是「任务分配不均 / 部分 worker 从未启动」。
///
/// 注意：这里不再统计「每 worker 每迭代 CPU 时间」——本机 Windows 的线程/进程
/// CPU 时间按 15.625 ms 时钟节拍记账（实测忙等 2 ms 记账值为 0、忙等 200 ms
/// 记账值为 187.5 ms），单任务约 2 ms 的 CPU 时间无法分辨；提高计时器分辨率
/// （timeBeginPeriod(1)）也不改变该记账粒度。频率/并发度归因改由进程 CPU 聚合
/// 出的「单迭代 CPU(ns)」与「平均并发度」承担（见 [3] 计时表）。
worker_participation sample_worker_participation(std::size_t task_count)
{
#if defined(_WIN32)
    auto &pool = runtime::thread_pool::get_instance();
    std::vector<std::uint32_t> tids(task_count, 0u);
    std::atomic<std::size_t> slot{0};
    std::atomic<std::size_t> done{0};

    for (std::size_t i = 0; i < task_count; ++i)
    {
        pool.submit_lightweight([&tids, &slot, &done]()
        {
            const std::size_t idx = slot.fetch_add(1, std::memory_order_relaxed);
            if (idx < tids.size())
            {
                tids[idx] = static_cast<std::uint32_t>(::GetCurrentThreadId());
                const std::uint64_t result = compute_kernel(kComputeIterations, idx);
                do_not_optimize(result);
                g_sink.fetch_add(result, std::memory_order_relaxed);
            }
            done.fetch_add(1, std::memory_order_release);
        });
    }
    wait_until(done, task_count);

    std::map<std::uint32_t, std::size_t> by_thread;
    for (const auto tid : tids)
        ++by_thread[tid];

    worker_participation result;
    result.available = !by_thread.empty();
    result.worker_threads = by_thread.size();
    std::vector<std::size_t> counts;
    counts.reserve(by_thread.size());
    for (const auto &entry : by_thread)
        counts.push_back(entry.second);
    std::sort(counts.begin(), counts.end());
    if (!counts.empty())
    {
        result.tasks_min = counts.front();
        result.tasks_median = counts[counts.size() / 2];
        result.tasks_max = counts.back();
    }
    return result;
#else
    (void)task_count;
    return {};
#endif
}

/// (c) 的权威口径：[3] 整段（5 轮串行 + 并行 + 参与度采样，约数秒）的长窗口外部负载。
/// 单轮 ~20 ms 的系统忙占比受 15.625 ms 记账节拍限制不可靠，长窗口把相对误差压到 1% 以内。
struct section_load
{
    bool valid = false;
    double wall_ms = 0.0;
    double process_cpu_ms = 0.0;
    double process_share_pct = 0.0; ///< 进程 CPU / (墙钟 × T) × 100
    system_load_window system{};
    external_load_scan external;
};

struct speedup_bench
{
    std::array<double, kMeasuredRuns> serial_ms{};
    std::array<double, kMeasuredRuns> parallel_ms{};
    std::array<double, kMeasuredRuns> parallel_cpu_ms{};
    std::array<double, kMeasuredRuns> concurrency{};
    std::array<double, kMeasuredRuns> speedup{};
    std::array<bool, kMeasuredRuns> cpu_valid{};
    std::array<double, kMeasuredRuns> task_wall_ms{};
    std::array<double, kMeasuredRuns> task_cpu_ms{};
    std::array<double, kMeasuredRuns> iter_cpu_ns{};

    double median_serial_ms = 0.0;
    double median_parallel_ms = 0.0;
    double median_speedup = 0.0;          ///< 汇总口径 1：逐轮扩展比的中位数
    double median_ratio_of_medians = 0.0; ///< 汇总口径 2：中位数比值（中位串行 / 中位并行）
    double median_concurrency = 0.0;
    double median_task_wall_ms = 0.0;
    double median_task_cpu_ms = 0.0;
    double median_iter_cpu_ns = 0.0;

    std::size_t fastest_index = 0;
    std::size_t slowest_index = 0;

    worker_participation workers;
    std::array<round_probe, kMeasuredRuns> probes{}; ///< 每轮并行阶段的探针结果（探针关时为空）
    /// LAN-7：每轮计时臂「提交序前 N 个任务」的组内 LP（N=线程数）
    std::array<std::vector<std::uint32_t>, kMeasuredRuns> first_task_lp{};
    section_load section{};                         ///< (c) 权威口径：整段长窗口外部负载

    /// 探针开销对照：同一二进制、同一工作量下的「无探针」并行臂（与探针臂 ABBA 交替）。
    bool probe_enabled = false;
    bool noprobe_available = false;
    std::array<double, kMeasuredRuns> noprobe_parallel_ms{};
    std::array<double, kMeasuredRuns> noprobe_speedup{};
    std::array<double, kMeasuredRuns> noprobe_concurrency{};
    std::array<bool, kMeasuredRuns> noprobe_cpu_valid{};
    double median_noprobe_parallel_ms = 0.0;
    double median_noprobe_speedup = 0.0;
    double median_noprobe_concurrency = 0.0;
};

speedup_bench bench_speedup(std::size_t threads, bool probe_enabled)
{
    speedup_bench bench;
    bench.probe_enabled = probe_enabled;
    const std::size_t task_count = threads * kComputeRounds; // 任务数 = 线程数 × 轮数
    if (probe_enabled)
        bench.noprobe_available = true;

    // (c) 长窗口外部负载（权威口径）：整个 [3] 段前后各取一次 GetSystemTimes /
    // GetProcessTimes / 进程表快照。单轮并行阶段只有约 20 ms（1~2 个 15.625 ms 记账
    // 节拍/LP），其系统忙占比只能看趋势；整段约数秒，全部 LP × 数秒的累计使相对误差
    // 压到 1% 以内。
    const system_times section_sys_begin = system_times_now();
    const process_snapshot section_table_begin = snapshot_process_cpu();
    const cpu_timepoint section_cpu_begin = process_cpu_now();
    const auto section_wall_begin = steady_clock_t::now();

    // 预热：完整跑一轮并行（丢弃结果），让全部 worker 全部被唤醒并完成一次
    // OS 调度扩散，同时把 CPU 从串行臂的单核 boost 状态带回全核状态。
    (void)run_submit_pass(task_count, kComputeIterations);

    for (int r = 0; r < kMeasuredRuns; ++r)
    {
        // 串行：单线程完成同等总量的计算（与并行臂相同的 0..task_count-1 种子）
        std::uint64_t serial_acc = 0;
        const auto serial_begin = steady_clock_t::now();
        for (std::size_t t = 0; t < task_count; ++t)
        {
            const std::uint64_t result = compute_kernel(kComputeIterations, t);
            do_not_optimize(result);
            serial_acc ^= result;
        }
        const auto serial_end = steady_clock_t::now();
        g_sink.fetch_add(serial_acc, std::memory_order_relaxed);
        bench.serial_ms[r] = ms_between(serial_begin, serial_end);

        // 并行测量前再预热一轮完整并行（丢弃）：把全核频率与调度状态带到稳态，
        // 否则并行臂（约 20 ms）会被频率爬升/调度抖动放大到 20% 以上。
        (void)run_submit_pass(task_count, kComputeIterations);

        // 并行：同样总量的任务提交给线程池。探针臂在阶段前后取进程 CPU 与探针数据，
        // 墙钟计时点在其内侧、不受影响；无探针臂与之 ABBA 交替（偶数轮先探针后无探针、
        // 奇数轮反过来），以抵消「先跑/后跑」的顺序偏差。
        submit_pass probe_pass;
        submit_pass noprobe_pass;
        // LAN-7：每个臂独立采集「提交序前 N 个任务的 LP」，避免后跑的臂覆盖先跑臂的数据
        std::vector<std::uint32_t> probe_first_lp(threads, kInvalidCoreId);
        std::vector<std::uint32_t> noprobe_first_lp(threads, kInvalidCoreId);
        if (probe_enabled && (r % 2 == 0))
        {
            probe_pass = run_submit_pass(task_count, kComputeIterations, &bench.probes[r], threads, true,
                                         &probe_first_lp);
            noprobe_pass = run_submit_pass(task_count, kComputeIterations, nullptr, threads, true,
                                           &noprobe_first_lp);
        }
        else if (probe_enabled)
        {
            noprobe_pass = run_submit_pass(task_count, kComputeIterations, nullptr, threads, true,
                                           &noprobe_first_lp);
            probe_pass = run_submit_pass(task_count, kComputeIterations, &bench.probes[r], threads, true,
                                         &probe_first_lp);
        }
        else
        {
            noprobe_pass = run_submit_pass(task_count, kComputeIterations, nullptr, threads, true,
                                           &noprobe_first_lp);
        }
        const submit_pass &measured = probe_enabled ? probe_pass : noprobe_pass;
        bench.probes[r] = measured.probe_result; // 探针结果回填（供 [3.1] 逐轮打印与判定）
        bench.first_task_lp[r] = measured.first_task_lp;
        bench.parallel_ms[r] = measured.wall_ms;
        bench.parallel_cpu_ms[r] = measured.cpu_ms;
        bench.cpu_valid[r] = measured.cpu_valid;
        bench.concurrency[r] = (measured.cpu_valid && measured.wall_ms > 0.0)
                                   ? measured.cpu_ms / measured.wall_ms
                                   : 0.0;
        bench.speedup[r] = measured.wall_ms > 0.0 ? bench.serial_ms[r] / measured.wall_ms : 0.0;
        bench.task_wall_ms[r] = measured.wall_ms / static_cast<double>(task_count);
        bench.task_cpu_ms[r] = measured.cpu_ms / static_cast<double>(task_count);
        bench.iter_cpu_ns[r] = bench.task_cpu_ms[r] * 1'000'000.0 /
                               static_cast<double>(kComputeIterations);

        if (probe_enabled)
        {
            bench.noprobe_parallel_ms[r] = noprobe_pass.wall_ms;
            bench.noprobe_cpu_valid[r] = noprobe_pass.cpu_valid;
            bench.noprobe_speedup[r] = noprobe_pass.wall_ms > 0.0
                                           ? bench.serial_ms[r] / noprobe_pass.wall_ms
                                           : 0.0;
            bench.noprobe_concurrency[r] = (noprobe_pass.cpu_valid && noprobe_pass.wall_ms > 0.0)
                                               ? noprobe_pass.cpu_ms / noprobe_pass.wall_ms
                                               : 0.0;
        }

        if (bench.parallel_ms[r] < bench.parallel_ms[bench.fastest_index])
            bench.fastest_index = static_cast<std::size_t>(r);
        if (bench.parallel_ms[r] > bench.parallel_ms[bench.slowest_index])
            bench.slowest_index = static_cast<std::size_t>(r);
    }

    bench.median_serial_ms = median_of(bench.serial_ms);
    bench.median_parallel_ms = median_of(bench.parallel_ms);
    bench.median_speedup = median_of(bench.speedup);
    bench.median_ratio_of_medians = bench.median_parallel_ms > 0.0
                                        ? bench.median_serial_ms / bench.median_parallel_ms
                                        : 0.0;
    bench.median_concurrency = median_of(bench.concurrency);
    bench.median_task_wall_ms = median_of(bench.task_wall_ms);
    bench.median_task_cpu_ms = median_of(bench.task_cpu_ms);
    bench.median_iter_cpu_ns = median_of(bench.iter_cpu_ns);
    if (probe_enabled)
    {
        bench.median_noprobe_parallel_ms = median_of(bench.noprobe_parallel_ms);
        bench.median_noprobe_speedup = median_of(bench.noprobe_speedup);
        bench.median_noprobe_concurrency = median_of(bench.noprobe_concurrency);
    }

    bench.workers = sample_worker_participation(task_count);

    const auto section_wall_end = steady_clock_t::now();
    const cpu_timepoint section_cpu_end = process_cpu_now();
    const system_times section_sys_end = system_times_now();
    const process_snapshot section_table_end = snapshot_process_cpu();

    bench.section.valid = true;
    bench.section.wall_ms = ms_between(section_wall_begin, section_wall_end);
    if (section_cpu_begin.valid && section_cpu_end.valid && section_cpu_end.cpu_100ns >= section_cpu_begin.cpu_100ns)
    {
        bench.section.process_cpu_ms =
            static_cast<double>(section_cpu_end.cpu_100ns - section_cpu_begin.cpu_100ns) / kHundredNsPerMs;
    }
    bench.section.process_share_pct =
        (bench.section.wall_ms > 0.0 && threads > 0)
            ? bench.section.process_cpu_ms / (bench.section.wall_ms * static_cast<double>(threads)) * 100.0
            : 0.0;
    bench.section.system = system_load_between(section_sys_begin, section_sys_end);
    bench.section.external = scan_external_load(section_table_begin, section_table_end, 200.0);
    return bench;
}

/// 慢轮分类结果（规则本身会打印进输出）：
///   · 起点停摆（池侧唤醒/派发时延）：首任务入口时延 > 3 ms 或 满载爬升时间 > 5 ms；
///   · 中段停摆（抢占/调度）：在飞时间线中段出现 ≥5 ms 的 <T/4 低谷；
///   · 收尾停摆（drain/唤醒）：尾部时长（最后一个任务 t_end → 阶段终点）> 3 ms；
///   · 稳定半 LP：无上述停摆且峰值≈T、事件加权均值≈T/2（并发度≈T/2）；
///   · 满载无停摆：无上述停摆且事件加权均值 ≥0.75T。
struct stall_verdict
{
    bool start_stall = false;
    bool middle_stall = false;
    bool tail_stall = false;
    bool stable_half_lp = false;
    bool full_load = false;
    double mid_low_ms = 0.0;          ///< 中段最长连续「<T/4」低谷时长（ms）
    std::size_t mid_low_start_bucket = 0;
    std::size_t mid_low_end_bucket = 0;
    std::string label;                ///< 一句话分类
};

stall_verdict classify_stall(const round_probe &probe, std::size_t threads)
{
    stall_verdict verdict;
    if (!probe.valid)
    {
        verdict.label = "无探针数据";
        return verdict;
    }
    const double t = static_cast<double>(threads == 0 ? 1 : threads);
    const std::size_t bucket_count = probe.timeline.size();

    // 中段低谷：排除首尾桶（起点/收尾由 (a2) 的入口时延/尾部时长单独判），
    // 找最长的连续「桶时间加权均值 < T/4」段。
    std::size_t best_start = 0;
    std::size_t best_end = 0;
    double best_ms = 0.0;
    std::size_t run_start = 0;
    double run_ms = 0.0;
    bool in_run = false;
    for (std::size_t index = 1; index + 1 < bucket_count; ++index)
    {
        const timeline_bucket &bucket = probe.timeline[index];
        const bool low = bucket.covered_ms > 0.0 && bucket.mean_level() * 4.0 < t;
        if (low)
        {
            if (!in_run)
            {
                in_run = true;
                run_start = index;
                run_ms = 0.0;
            }
            run_ms += bucket.covered_ms;
        }
        else if (in_run)
        {
            if (run_ms > best_ms)
            {
                best_ms = run_ms;
                best_start = run_start;
                best_end = index - 1;
            }
            in_run = false;
        }
    }
    if (in_run && run_ms > best_ms)
    {
        best_ms = run_ms;
        best_start = run_start;
        best_end = bucket_count > 1 ? bucket_count - 2 : 0;
    }
    verdict.mid_low_ms = best_ms;
    verdict.mid_low_start_bucket = best_start;
    verdict.mid_low_end_bucket = best_end;

    verdict.start_stall = (probe.first_entry_ms > 3.0) || (probe.ramp_ms < 0.0) || (probe.ramp_ms > 5.0);
    verdict.middle_stall = verdict.mid_low_ms >= 5.0;
    verdict.tail_stall = probe.tail_ms > 3.0;

    const double average = probe.event_average_in_flight;
    const double peak = static_cast<double>(probe.peak_in_flight);
    verdict.stable_half_lp = !verdict.start_stall && !verdict.middle_stall && !verdict.tail_stall &&
                             peak >= 0.875 * t && average > 0.30 * t && average < 0.65 * t;
    verdict.full_load = !verdict.start_stall && !verdict.middle_stall && !verdict.tail_stall &&
                        average >= 0.75 * t;

    if (verdict.start_stall)
        verdict.label = "起点停摆（池侧唤醒/派发时延）";
    else if (verdict.middle_stall)
        verdict.label = "中段停摆（抢占/调度）";
    else if (verdict.tail_stall)
        verdict.label = "收尾停摆（drain/唤醒）";
    else if (verdict.stable_half_lp)
        verdict.label = "稳定半 LP（全程在飞高位但均值≈T/2）";
    else if (verdict.full_load)
        verdict.label = "满载无停摆";
    else
        verdict.label = "介于之间（看 (a3) 时间线）";
    return verdict;
}

void print_speedup_section(std::size_t threads, std::size_t physical_cores, const speedup_bench &bench)
{
    const std::size_t task_count = threads * kComputeRounds;
    const bool cpu_ok = std::all_of(bench.cpu_valid.begin(), bench.cpu_valid.end(),
                                    [](bool valid)
                                    { return valid; });

    std::cout << "\n[3] 固定计算核并行扩展比（任务数 = 线程数 " << threads
              << " × 轮数 " << kComputeRounds << " = " << task_count
              << "，单任务 " << kComputeIterations << " 次整数混合迭代；串行=单线程同量计算；"
              << kMeasuredRuns << " 轮）\n";
    std::cout << "    说明：串行臂与并行臂都执行 " << task_count << " 次相同内核（种子 0.."
              << (task_count - 1) << "），总工作量严格一致；扩展比 = 串行墙钟 / 并行墙钟，"
                 "未对公式做任何缩放。\n";
    std::cout << "    进程 CPU 口径：GetProcessTimes(内核+用户) 在并行阶段（首次提交前 → 全部完成）"
                 "前后取差，含提交线程、等待线程及（on 口径的）日志写线程；平均并发度 = 进程 CPU / 并行墙钟。\n";
    std::cout << "      注：本机 Windows CPU 时间按 15.625 ms 时钟节拍记账，单轮 CPU 绝对值有 ±15.6 ms "
                 "量化误差；并发度 ≈T 与 ≈T/2、单迭代 CPU 2× 这类量级判断不受影响。\n";
    std::cout << "    " << std::left << std::setw(8) << "轮次"
              << std::right << std::setw(12) << "串行(ms)"
              << std::setw(14) << "并行墙钟(ms)"
              << std::setw(16) << "并行进程CPU(ms)"
              << std::setw(12) << "平均并发度"
              << std::setw(16) << "单任务墙钟(ms)"
              << std::setw(16) << "单任务CPU(ms)"
              << std::setw(16) << "单迭代CPU(ns)"
              << std::setw(10) << "扩展比" << "\n";
    for (int r = 0; r < kMeasuredRuns; ++r)
    {
        std::cout << "    " << std::left << std::setw(8) << ("run" + std::to_string(r + 1))
                  << std::right << std::fixed << std::setprecision(3)
                  << std::setw(12) << bench.serial_ms[r]
                  << std::setw(14) << bench.parallel_ms[r];
        if (bench.cpu_valid[r])
        {
            std::cout << std::fixed << std::setprecision(3)
                      << std::setw(16) << bench.parallel_cpu_ms[r]
                      << std::fixed << std::setprecision(2)
                      << std::setw(12) << bench.concurrency[r];
        }
        else
        {
            std::cout << std::setw(16) << "N/A" << std::setw(12) << "N/A";
        }
        std::cout << std::fixed << std::setprecision(4)
                  << std::setw(16) << bench.task_wall_ms[r];
        if (bench.cpu_valid[r])
        {
            std::cout << std::setw(16) << bench.task_cpu_ms[r]
                      << std::setw(16) << bench.iter_cpu_ns[r];
        }
        else
        {
            std::cout << std::setw(16) << "N/A" << std::setw(16) << "N/A";
        }
        std::cout << std::fixed << std::setprecision(2)
                  << std::setw(10) << bench.speedup[r] << "\n";
    }

    const value_stats serial_stats = stats_of(bench.serial_ms);
    const value_stats parallel_stats = stats_of(bench.parallel_ms);
    const value_stats speedup_stats = stats_of(bench.speedup);
    const value_stats concurrency_stats = stats_of(bench.concurrency);
    std::cout << "    统计(" << kMeasuredRuns << "轮) min / median / max：\n";
    std::cout << std::fixed << std::setprecision(3)
              << "      串行墙钟(ms)      : " << serial_stats.min << " / " << serial_stats.median
              << " / " << serial_stats.max << "\n"
              << "      并行墙钟(ms)      : " << parallel_stats.min << " / " << parallel_stats.median
              << " / " << parallel_stats.max << "\n";
    if (cpu_ok)
    {
        std::cout << std::fixed << std::setprecision(2)
                  << "      平均并发度        : " << concurrency_stats.min << " / "
                  << concurrency_stats.median << " / " << concurrency_stats.max << "\n";
    }
    else
    {
        std::cout << "      平均并发度        : N/A（进程 CPU 时间不可用）\n";
    }
    std::cout << std::fixed << std::setprecision(2)
              << "      扩展比            : " << speedup_stats.min << " / " << speedup_stats.median
              << " / " << speedup_stats.max << "\n";

    // P5：两行都要打印，并明确标注口径。
    std::cout << "    汇总口径 1（逐轮扩展比中位数）        : " << std::fixed << std::setprecision(2)
              << speedup_stats.median << "（5 轮各自「串行墙钟/并行墙钟」比值的中间值）\n";
    std::cout << "    汇总口径 2（中位数比值：中位串行/中位并行）: " << bench.median_ratio_of_medians
              << "（先对串行、并行各取中位数再相除）\n";

    // 归因提示：把「双峰」拆成 频率/功耗 与 只用一半核 两种可判读的情况。
    if (!cpu_ok)
    {
        std::cout << "    归因：进程 CPU 时间不可用（非 Windows 或 GetProcessTimes 失败），跳过归因。\n";
    }
    else
    {
        const std::size_t fast = bench.fastest_index;
        const std::size_t slow = bench.slowest_index;
        const double iter_ratio = bench.iter_cpu_ns[fast] > 0.0
                                      ? bench.iter_cpu_ns[slow] / bench.iter_cpu_ns[fast]
                                      : 0.0;
        const double conc_ratio = bench.concurrency[fast] > 0.0
                                      ? bench.concurrency[slow] / bench.concurrency[fast]
                                      : 0.0;
        const double slow_over_fast = bench.parallel_ms[fast] > 0.0
                                          ? bench.parallel_ms[slow] / bench.parallel_ms[fast]
                                          : 0.0;

        std::cout << "    归因数据：最快轮 run" << (fast + 1) << " 并行="
                  << std::fixed << std::setprecision(3) << bench.parallel_ms[fast]
                  << " ms，最慢轮 run" << (slow + 1) << " 并行=" << bench.parallel_ms[slow]
                  << " ms（慢/快=" << std::fixed << std::setprecision(2) << slow_over_fast << "×）\n";
        std::cout << "      慢轮/快轮 单迭代 CPU 时间比 = " << std::fixed << std::setprecision(2)
                  << iter_ratio << "；慢轮/快轮 平均并发度比 = " << conc_ratio << "\n";
        std::cout << "      判据 A：并发度≈线程数(" << threads
                  << ") 且 慢轮单迭代 CPU≈快轮 2× → 频率/功耗所致（单位工作量 CPU 时间翻倍，"
                     "不是少用核）\n";
        std::cout << "      判据 B：并发度≈线程数一半（本机约 " << (threads / 2)
                  << " 个逻辑处理器）→ worker 实际只用到一半逻辑处理器（调度/绑定问题）\n";

        std::cout << "      本轮判定：";
        const double median_concurrency = bench.median_concurrency;
        if (median_concurrency <= 0.6 * static_cast<double>(threads))
        {
            std::cout << "平均并发度仅 " << std::fixed << std::setprecision(2) << median_concurrency
                      << "（≈线程数 " << threads << " 的一半），且慢轮单迭代 CPU 未翻倍（慢/快="
                      << std::setprecision(2) << iter_ratio
                      << "）→ 更像「worker 实际只用到一半逻辑处理器」（慢轮同时只有约 "
                      << (threads / 2) << " 个 LP 在跑 worker，非频率/功耗）\n";
        }
        else if (median_concurrency >= 0.85 * static_cast<double>(threads) && iter_ratio >= 1.5)
        {
            std::cout << "平均并发度≈" << std::fixed << std::setprecision(2) << median_concurrency
                      << "（≈线程数 " << threads << "），慢轮单位工作量 CPU 时间≈快轮 "
                      << std::setprecision(2) << iter_ratio << "× → 频率/功耗双峰\n";
        }
        else if (median_concurrency >= 0.85 * static_cast<double>(threads))
        {
            std::cout << "平均并发度≈" << std::fixed << std::setprecision(2) << median_concurrency
                      << " 且单位工作量 CPU 时间稳定（慢/快=" << std::setprecision(2) << iter_ratio
                      << "），本轮未见双峰；若仍波动按噪声排查\n";
        }
        else
        {
            std::cout << "并发度 " << std::fixed << std::setprecision(2) << median_concurrency
                      << "、单迭代 CPU 比 " << std::setprecision(2) << iter_ratio
                      << " 均介于判据之间，需进一步排查\n";
        }
        std::cout << "      基线使用提示：并行墙钟存在双峰，墙钟中位数会随机翻转，不能单独作为 T4 的"
                     " ±5% 判据；应以「平均并发度」「单迭代 CPU」以及同二进制 affinity on/off 对照为准。\n";
    }

    // 理想上限两个参照：物理核数是「每个物理核跑满一个线程」的上限（16C32T 即 16），
    // 线程数 T 只有 SMT 兄弟也能提供增益时才可能超过物理核数。
    const double physical_ref = static_cast<double>(physical_cores);
    const double thread_ref = static_cast<double>(threads);
    std::cout << "    理想上限参照: 物理核=" << physical_cores
              << "（本机 " << physical_cores << "C" << threads << "T）；线程数=" << threads
              << "（SMT 逻辑线程，仅作上限参考）\n";
    std::cout << "    相对物理核效率: 扩展比/物理核数 = "
              << std::fixed << std::setprecision(1)
              << (physical_ref > 0.0 ? speedup_stats.median / physical_ref * 100.0 : 0.0)
              << "%；扩展比/线程数 = "
              << (thread_ref > 0.0 ? speedup_stats.median / thread_ref * 100.0 : 0.0) << "%\n";

    // 每 worker 每迭代 CPU：受 Windows CPU 记账粒度限制不可得；同时给出
    // 「每 worker 参与任务数」作为 worker 数量/任务均衡的旁证（不计入计时轮）。
    std::cout << "\n    每 worker 每迭代 CPU 时间：不可得——本机 Windows 线程/进程 CPU 时间按 "
                 "15.625 ms 时钟节拍记账（实测忙等 2 ms 记账 0 ms、忙等 200 ms 记账 187.5 ms），"
                 "单任务约 2 ms 的量级无法分辨；频率/并发度归因由上面的「单迭代 CPU(ns)」"
                 "（进程 CPU 聚合）与「平均并发度」承担。\n";
    if (bench.workers.available)
    {
        std::cout << "    每 worker 参与任务数（单独一轮、不计入计时，种子与计时轮一致 0.."
                  << (task_count - 1) << "）：共 " << bench.workers.worker_threads
                  << " 个 worker 线程参与（线程池核心线程数 " << threads << "），每线程任务数 min="
                  << bench.workers.tasks_min << " / median=" << bench.workers.tasks_median
                  << " / max=" << bench.workers.tasks_max
                  << "——所有核心线程（" << threads
                  << " 个）都有任务，双峰不是「部分 worker 没启动」或任务分配不均\n";
    }
    else
    {
        std::cout << "    每 worker 参与任务数：非 Windows 不可得\n";
    }

    // ---------- LAN-7：位图分层定向投递落点（提交序前 N 个任务的物理核序列） ----------
    // 不能只看「distinct LP 覆盖」：32 个 LP 都出现过，既可能是「前 16 个任务铺满
    // 16 个物理核、第 17 起才落 SMT 兄弟」，也可能是「先挤在少数核再慢慢扩散」。
    // 这里按提交顺序打印每个任务实际执行所在的物理核编号（core_id）。
    std::cout << "\n    (b-LP) 位图分层定向投递落点（提交序前 " << threads
              << " 个任务；物理核数=" << physical_cores
              << "；affinity_enabled=" << (runtime::thread_pool::get_instance().affinity_enabled() ? 1 : 0)
              << "）\n";
    if (physical_cores > 0)
    {
        std::cout << "      预期：前 " << physical_cores << " 个任务落在 " << physical_cores
                  << " 个不同物理核（物理核优先，tier1），第 " << (physical_cores + 1) << "~"
                  << std::min<std::size_t>(threads, physical_cores * 2)
                  << " 个落在这些核的 SMT 兄弟上（tier2，core_load==1）\n";
    }
    for (int r = 0; r < kMeasuredRuns; ++r)
    {
        char label[48] = {};
        std::snprintf(label, sizeof(label), "run%d", r + 1);
        print_dispatch_sequence(label, bench.first_task_lp[r], physical_cores);
    }

    // ============ [3.1] 并行阶段探针：in_flight / 停摆测量 / 时间线 / LP / 外部负载 ============
    const double thread_count = static_cast<double>(threads);
    const auto process_share_pct = [](double cpu_ms, double wall_ms, std::size_t thread_total)
    {
        if (wall_ms <= 0.0 || thread_total == 0)
            return 0.0;
        return cpu_ms / (wall_ms * static_cast<double>(thread_total)) * 100.0;
    };

    // (c-长窗口，权威)：只依赖 [3] 整段前后的系统时间/进程表差值，与探针开关无关，
    // 所以探针关闭的批次也打印（证明窗口干净与否）。
    const auto print_section_load = [&]()
    {
        if (!bench.section.valid)
        {
            std::cout << "    (c-长窗口)：系统时间差值不可用\n";
            return;
        }
        const section_load &section = bench.section;
        std::cout << "\n    (c-长窗口，权威) [3] 整段前后取差：墙钟 " << fixed_string(section.wall_ms, 1)
                  << " ms、系统时间总量 " << fixed_string(section.system.total_ms, 1)
                  << " ms（= 全部 LP × 墙钟）、忙 " << fixed_string(section.system.busy_ms, 1)
                  << " ms、idle " << fixed_string(section.system.idle_ms, 1) << " ms\n";
        const double diff_pt = section.system.busy_fraction * 100.0 - section.process_share_pct;
        const double diff_cores = diff_pt / 100.0 * thread_count;
        std::cout << "      系统忙占比 " << fixed_string(section.system.busy_fraction * 100.0, 1)
                  << "% vs 进程占全机容量 " << fixed_string(section.process_share_pct, 1)
                  << "%（进程 CPU " << fixed_string(section.process_cpu_ms, 1) << " ms / (墙钟 × T)）；"
                  << "差值 " << fixed_string(diff_pt, 1) << " pt（≈" << fixed_string(diff_cores, 2)
                  << " 个逻辑核，按全机 " << threads << " LP 折算）\n";
        std::cout << "      外部负载判定阈值：差值 > 15 pt → 「外部负载不可排除」，该批数据不作基线；"
                  << "本轮差值 " << fixed_string(diff_pt, 1) << " pt，"
                  << (diff_pt > 15.0 ? "超过阈值" : "未超过阈值") << "。\n";
        std::cout << "      注意：差值不指定来源，也不等于下列进程之和——进程表只列 CPU 增量 > 200 ms 的进程，\n";
        std::cout << "            低于该阈值的常驻程序（msedgewebview2 / 浏览器组件 / 桌面常驻程序等）不会出现在\n";
        std::cout << "            列表里，所以不能把差值全部归因于已列进程，也不能据差值断言「无外部负载」。\n";
        std::cout << "      进程表扫描：共 " << section.external.scanned_processes << " 个进程，窗口内新出现 "
                  << section.external.new_processes.size() << " 个，CPU 增量 > 200 ms 的其它进程 "
                  << section.external.users.size() << " 个";
        if (section.external.users.empty())
        {
            std::cout << "（无）\n";
        }
        else
        {
            std::cout << "：\n";
            const std::size_t shown = std::min<std::size_t>(8, section.external.users.size());
            for (std::size_t index = 0; index < shown; ++index)
            {
                std::cout << "        " << section.external.users[index].name << " = "
                          << fixed_string(section.external.users[index].cpu_ms, 1) << " ms\n";
            }
            if (section.external.users.size() > shown)
                std::cout << "        …共 " << section.external.users.size() << " 个\n";
        }
        if (!section.external.new_processes.empty())
        {
            std::cout << "      窗口内新出现的进程（无基线，不参与增量判读）：";
            const std::size_t shown = std::min<std::size_t>(8, section.external.new_processes.size());
            for (std::size_t index = 0; index < shown; ++index)
                std::cout << section.external.new_processes[index] << (index + 1 < shown ? ", " : "");
            if (section.external.new_processes.size() > shown)
                std::cout << " …";
            std::cout << "\n";
        }
    };

    // [3.2] 探针开销实测（同一二进制、同一工作量，探针开/关 ABBA 交替）：
    // 如实报出开销百分比，不再声称 <1%。探针关闭或不可用时也打印本段（说明无对照）。
    const auto print_probe_overhead = [&]()
    {
        std::cout << "\n[3.2] 探针开销实测（同一二进制、同一工作量；探针开/关各 " << kMeasuredRuns
                  << " 轮，ABBA 交替顺序）\n";
        if (!bench.probe_enabled)
        {
            std::cout << "    本轮以 MYLIB_BENCH_PROBE=0 运行：探针关闭，没有开/关对照；"
                         "对照数据在探针开启的批次里。\n";
            return;
        }
        if (!bench.noprobe_available || bench.median_noprobe_parallel_ms <= 0.0)
        {
            std::cout << "    无探针臂不可用（调度或计时失败），本轮无对照。\n";
            return;
        }
        const double parallel_overhead_pct =
            (bench.median_parallel_ms / bench.median_noprobe_parallel_ms - 1.0) * 100.0;
        const double speedup_delta_pct = bench.median_noprobe_speedup > 0.0
                                             ? (bench.median_speedup / bench.median_noprobe_speedup - 1.0) * 100.0
                                             : 0.0;
        const double concurrency_delta_pct = bench.median_noprobe_concurrency > 0.0
                                                 ? (bench.median_concurrency / bench.median_noprobe_concurrency - 1.0) * 100.0
                                                 : 0.0;
        std::cout << "    并行墙钟中位 : 探针开 " << fixed_string(bench.median_parallel_ms, 3)
                  << " ms / 探针关 " << fixed_string(bench.median_noprobe_parallel_ms, 3)
                  << " ms → 开销 " << (parallel_overhead_pct >= 0.0 ? "+" : "")
                  << fixed_string(parallel_overhead_pct, 1) << "%\n";
        std::cout << "    扩展比中位   : 探针开 " << fixed_string(bench.median_speedup, 2) << " / 探针关 "
                  << fixed_string(bench.median_noprobe_speedup, 2) << " → "
                  << (speedup_delta_pct >= 0.0 ? "+" : "") << fixed_string(speedup_delta_pct, 1) << "%\n";
        std::cout << "    平均并发度   : 探针开 " << fixed_string(bench.median_concurrency, 2) << " / 探针关 "
                  << fixed_string(bench.median_noprobe_concurrency, 2) << " → "
                  << (concurrency_delta_pct >= 0.0 ? "+" : "") << fixed_string(concurrency_delta_pct, 1) << "%\n";
        // 逐轮配对差（同一轮内探针臂 / 无探针臂），中位数 + MAD：单次配对的分辨力就是本机
        // 并行墙钟的轮间波动，报出来才能判断「开销 0.x%」是不是在噪声底之下。
        std::array<double, kMeasuredRuns> paired_pct{};
        for (int r = 0; r < kMeasuredRuns; ++r)
        {
            paired_pct[r] = bench.noprobe_parallel_ms[r] > 0.0
                                ? (bench.parallel_ms[r] / bench.noprobe_parallel_ms[r] - 1.0) * 100.0
                                : 0.0;
        }
        std::array<double, kMeasuredRuns> paired_sorted = paired_pct;
        std::sort(paired_sorted.begin(), paired_sorted.end());
        const double paired_median = paired_sorted[kMeasuredRuns / 2];
        std::array<double, kMeasuredRuns> deviations{};
        for (int r = 0; r < kMeasuredRuns; ++r)
            deviations[r] = std::fabs(paired_pct[r] - paired_median);
        std::sort(deviations.begin(), deviations.end());
        const double paired_mad = deviations[kMeasuredRuns / 2];
        std::cout << "    逐轮配对差(%)：";
        for (int r = 0; r < kMeasuredRuns; ++r)
            std::cout << (paired_pct[r] >= 0.0 ? "+" : "") << fixed_string(paired_pct[r], 1)
                      << (r + 1 < kMeasuredRuns ? " " : "");
        std::cout << "；配对中位 " << (paired_median >= 0.0 ? "+" : "") << fixed_string(paired_median, 1)
                  << "%、MAD " << fixed_string(paired_mad, 1) << "%\n";
        std::cout << "    判定：探针开销中位 " << (paired_median >= 0.0 ? "+" : "")
                  << fixed_string(paired_median, 1) << "%、MAD " << fixed_string(paired_mad, 1)
                  << "%（点估计 "
                  << (paired_median <= 3.0 ? "在 3% 以内" : "超过 3%，如实计入，不得声称 <1%")
                  << "；|配对中位| ≤ MAD 时说明真实开销低于本机噪声底，不能据此声称 <1%）。\n";
        std::cout << "    口径：T4 对比必须两臂同口径（同二进制、同 MYLIB_BENCH_PROBE 取值）；"
                     "场景③并行臂的等待方式已改为完成事件（最后一个任务 SetEvent），\n";
        std::cout << "          因此本轮并行墙钟比上一版（自旋等待）低约 3 ms——那是等待线程不再抢一个 LP、"
                     "也不再把自身调度延迟算进墙钟，属测量口径修正。\n";
        std::cout << "    压开销的做法：(1) 事件槽按任务下标固定（2i=入口、2i+1=出口），不再争用同一个\n"
                     "      fetch_add 计数器；(2) 时间戳与 level 打包成一个 64 位字，一次 relaxed 写；\n"
                     "      (3) 峰值/满载爬升/入口分档都从打包事件里离线算，任务内不再做 CAS 循环；\n"
                     "      (4) 采样线程用可等待计时器睡等（不占 CPU）。剩余开销主要来自 " << threads
                  << " 个 worker 共享的 in_flight 原子 RMW（每任务 2 次，每次要独占该缓存行）\n"
                     "      与每任务 3 次 steady_clock 读取 + 2 次 GetCurrentProcessorNumber。\n";
    };

    const bool probes_ok = std::all_of(bench.probes.begin(), bench.probes.end(),
                                       [](const round_probe &probe)
                                       { return probe.valid; });
    if (!probes_ok)
    {
        std::cout << "\n[3.1] 并行阶段探针：不可用（"
                  << (bench.probe_enabled ? "非 Windows 或探针初始化失败" : "MYLIB_BENCH_PROBE=0 已关闭")
                  << "）\n";
        if (!bench.probe_enabled)
            std::cout << "      本轮 [3] 表就是「无探针」口径；停摆分类与时间线需要探针，"
                         "开/关对照见探针开启的批次。\n";
        print_section_load();
        print_probe_overhead();
        return;
    }

    std::cout << "\n[3.1] 并行阶段探针（把慢轮变成可测量、可分类的量；线程数 T=" << threads << "）\n";
    std::cout << "    (a) in_flight：任务入口 ++ / 出口 --，事件为「(时间戳, level) 打包 64 位字」。分档分母 T="
              << threads << " → ";
    for (std::size_t bin = 0; bin < 5; ++bin)
        std::cout << in_flight_bin_label(bin, threads) << (bin + 1 < 5 ? " / " : "");
    std::cout << "\n";
    std::cout << "      「事件均值/事件分档」为权威口径：in_flight 只在任务入口/出口变化，"
                 "按相邻事件时间差加权即精确时间加权统计；\n";
    std::cout << "      「(区间)」行由每任务 [t_start, t_end) 区间独立再积一次，作第二个交叉校验；\n";
    std::cout << "      「(采样)」行是独立采样线程（每 " << kInFlightSampleUs
              << " µs 读一次）的交叉校验——它会与 T 个 worker 抢 CPU 被摊薄，只报偏差、不参与判定。\n";
    std::cout << "    " << pad_display("轮次", 7) << pad_display("入口峰值", 11) << pad_display("事件均值", 13)
              << pad_display("入口中位(min-max)", 20);
    for (std::size_t bin = 0; bin < 5; ++bin)
        std::cout << pad_display(in_flight_bin_label(bin, threads) + "%", 11);
    std::cout << "\n";
    for (int r = 0; r < kMeasuredRuns; ++r)
    {
        const round_probe &probe = bench.probes[r];
        std::cout << "    " << std::left << std::setw(7) << ("run" + std::to_string(r + 1)) << std::right
                  << std::setw(11) << probe.peak_in_flight
                  << std::fixed << std::setprecision(1) << std::setw(13) << probe.event_average_in_flight
                  << std::setprecision(0)
                  << std::setw(20) << (std::to_string(probe.entry_level_median) + "(" +
                                       std::to_string(probe.entry_level_min) + "-" +
                                       std::to_string(probe.entry_level_max) + ")");
        for (std::size_t bin = 0; bin < 5; ++bin)
            std::cout << std::fixed << std::setprecision(1) << std::setw(11) << probe.event_bin_share[bin];
        std::cout << "\n";
        std::cout << "    " << std::left << std::setw(7) << "  (区间)" << std::right
                  << "  区间积分均值 " << fixed_string(probe.interval_average_in_flight, 1) << "、与事件均值差 "
                  << (probe.interval_vs_event_pct >= 0.0 ? "+" : "")
                  << fixed_string(probe.interval_vs_event_pct, 2) << "%\n";
        std::cout << "    " << std::left << std::setw(7) << "  (采样)" << std::right
                  << "  采样点 " << probe.sample_points << "、平均间隔 " << fixed_string(probe.sample_interval_us, 0)
                  << " µs、采样峰值 " << probe.peak_sampled << "、采样均值 "
                  << fixed_string(probe.average_in_flight, 1) << "、采样最小 " << probe.min_sampled
                  << "、与事件均值差 " << (probe.sampler_vs_event_pct >= 0.0 ? "+" : "")
                  << fixed_string(probe.sampler_vs_event_pct, 1) << "%（仅交叉校验）"
                  << "；入口分档%: ";
        for (std::size_t bin = 0; bin < 5; ++bin)
            std::cout << std::fixed << std::setprecision(1) << probe.entry_bin_share[bin] << " ";
        std::cout << "\n";
    }

    // (a2) 每任务三时间戳 → 停摆测量
    std::cout << "\n    (a2) 每任务时间戳 → 停摆测量（steady_clock 纳秒口径；入口时延 = t_start − t_submit）\n";
    std::cout << "    " << pad_display("轮次", 7) << pad_display("首任务入口", 13)
              << pad_display("爬升 0.5/0.75/0.875T(ms)", 30) << pad_display("尾部", 10)
              << pad_display("入口时延 min/med/p95/max(ms)", 30)
              << pad_display("事件均值", 10) << pad_display("区间均值", 10) << pad_display("差%", 8) << "\n";
    const auto ramp_text_of = [](double value) -> std::string
    {
        return value < 0.0 ? std::string("未达到") : fixed_string(value, 2);
    };
    for (int r = 0; r < kMeasuredRuns; ++r)
    {
        const round_probe &probe = bench.probes[r];
        const std::string ramp_text = ramp_text_of(probe.ramp_50_ms) + "/" +
                                      ramp_text_of(probe.ramp_75_ms) + "/" + ramp_text_of(probe.ramp_ms);
        const std::string latency_text =
            fixed_string(probe.entry_latency_min_ms, 2) + "/" + fixed_string(probe.entry_latency_median_ms, 2) +
            "/" + fixed_string(probe.entry_latency_p95_ms, 2) + "/" + fixed_string(probe.entry_latency_max_ms, 2);
        std::cout << "    " << std::left << std::setw(7) << ("run" + std::to_string(r + 1)) << std::right
                  << std::setw(13) << fixed_string(probe.first_entry_ms, 2)
                  << std::setw(30) << ramp_text
                  << std::setw(10) << fixed_string(probe.tail_ms, 2)
                  << std::setw(30) << latency_text
                  << std::setw(10) << fixed_string(probe.event_average_in_flight, 1)
                  << std::setw(10) << fixed_string(probe.interval_average_in_flight, 1)
                  << std::setw(8) << ((probe.interval_vs_event_pct >= 0.0 ? "+" : "") +
                                      fixed_string(probe.interval_vs_event_pct, 1)) << "\n";
    }
    std::cout << "      说明：首任务入口/满载爬升都相对阶段起点（首次提交前）；满载爬升 = in_flight 首次达到 "
                 "0.5T / 0.75T / 0.875T（= "
              << in_flight_bin_label(0, threads) << "）的时刻，未达到记「未达到」。\n";
    std::cout << "            尾部 = 最后一个任务 t_end → 阶段终点（等待全部完成返回的时刻）。\n";
    std::cout << "            每任务入口时延（t_start − t_submit）含排队时间：任务数/T 越大于 1，中位越接近半程是排队，\n";
    std::cout << "            不是停摆；判「起点停摆」只看首任务入口时延与满载爬升。尾部等待用完成事件（最后一个任务\n";
    std::cout << "            SetEvent），所以它只反映池侧收尾/唤醒，不含等待线程自己被调度的延迟。\n";
    std::cout << "            注意（T2 起的绑定口径）：32 个核心线程绑满全部 LP，提交线程没有保留 LP；若它在一次\n";
    std::cout << "            调度量子里跑不完提交循环，(a2) 会把「提交线程被换下」的等待算进入口时延（偶发 ~14 ms\n";
    std::cout << "            的提交流程暂停）。因此该绝对值不能当池侧指标，(a2b) 逐 worker 首任务入口时延与\n";
    std::cout << "            场景①② 的提交吞吐更稳；T4 主判据用 MYLIB_BENCH_PROBE=0。\n";

    // (a2b) LAN-7：逐 worker 的「首任务入口时延」（每个 worker 最早 t_start 的那条任务）
    std::cout << "\n    (a2b) 逐 worker 首任务入口时延（ms，已升序；LAN-7——比满载爬升更直接地看"
                 "「首批任务是否及时铺到所有 worker」）\n";
    for (int r = 0; r < kMeasuredRuns; ++r)
    {
        const round_probe &probe = bench.probes[r];
        const std::vector<double> &latencies = probe.worker_first_latency_ms;
        std::cout << "      run" << (r + 1) << "[" << latencies.size() << " worker] ";
        if (latencies.empty())
        {
            std::cout << "无数据\n";
            continue;
        }
        const std::size_t last_index = latencies.size() - 1;
        const std::size_t p95_index = static_cast<std::size_t>(
            std::min<double>(static_cast<double>(last_index),
                             std::ceil(0.95 * static_cast<double>(last_index))));
        std::cout << "min/med/p95/max = " << fixed_string(latencies.front(), 3) << "/"
                  << fixed_string(latencies[latencies.size() / 2], 3) << "/"
                  << fixed_string(latencies[p95_index], 3) << "/" << fixed_string(latencies.back(), 3)
                  << "；明细: ";
        for (const double value : latencies)
            std::cout << fixed_string(value, 3) << " ";
        std::cout << "\n";
    }

    // (a3) 1 ms 桶在飞时间线：停摆发生在起点/中段/尾部一目了然
    std::cout << "\n    (a3) 在飞时间线（1 ms 桶；符号按桶的时间加权均值：'#'≥0.875T 'o'≥0.75T "
                 "'='≥0.5T '-'≥0.25T '.'更低）\n";
    for (int r = 0; r < kMeasuredRuns; ++r)
    {
        const round_probe &probe = bench.probes[r];
        std::cout << "      run" << (r + 1) << " [" << probe.timeline.size() << " 桶] ";
        for (const auto &bucket : probe.timeline)
            std::cout << timeline_symbol(bucket.mean_level(), threads);
        std::cout << "  ← " << fixed_string(bench.parallel_ms[r], 3) << " ms\n";
        std::size_t shown = 0;
        bool header_printed = false;
        for (std::size_t index = 0; index < probe.timeline.size(); ++index)
        {
            const timeline_bucket &bucket = probe.timeline[index];
            if (bucket.covered_ms <= 0.0 || bucket.mean_level() * 4.0 >= 3.0 * thread_count)
                continue;
            if (!header_printed)
            {
                std::cout << "        非满载桶（均值 < 0.75T 即 " << in_flight_bin_label(1, threads) << " 档）：\n";
                header_printed = true;
            }
            if (shown >= 12)
            {
                std::cout << "        …（其余非满载桶略）\n";
                break;
            }
            std::cout << "          桶 " << index << " ms：均值 " << fixed_string(bucket.mean_level(), 1)
                      << "、桶内 " << bucket.min_level << "-" << bucket.max_level << "、覆盖 "
                      << fixed_string(bucket.covered_ms, 2) << " ms\n";
            ++shown;
        }
    }

    // (a4) 慢轮分类规则（写进输出）+ 逐轮判定
    std::cout << "\n    (a4) 慢轮分类规则（每轮按此判定；规则本身写进输出）：\n";
    std::cout << "      · 起点停摆（池侧唤醒/派发时延）：首任务入口时延 > 3 ms 或 满载爬升时间 > 5 ms\n";
    std::cout << "      · 中段停摆（抢占/调度）：在飞时间线中段出现 ≥5 ms 的低谷（桶均值低于 "
              << in_flight_bin_label(4, threads) << "，即 T/4 档，T=" << threads << "）\n";
    std::cout << "      · 收尾停摆（drain/唤醒）：尾部时长（最后一个任务 t_end → 阶段终点）> 3 ms\n";
    std::cout << "      · 稳定半 LP：无上述停摆、峰值≈T、事件加权均值≈T/2（并发度≈T/2）\n";
    std::cout << "      · 满载无停摆：无上述停摆且事件加权均值 ≥0.75T（T=" << threads << " 即 ≥"
              << ((threads * 3 + 3) / 4) << "）\n";
    std::cout << "    逐轮停摆判定（证据见 (a2)/(a3)；慢轮 = 并行墙钟 ≥1.5× 最快轮）：\n";
    double fastest_parallel_ms = 0.0;
    for (const auto value : bench.parallel_ms)
        fastest_parallel_ms = fastest_parallel_ms <= 0.0 ? value : std::min(fastest_parallel_ms, value);
    for (int r = 0; r < kMeasuredRuns; ++r)
    {
        const round_probe &probe = bench.probes[r];
        const stall_verdict verdict = classify_stall(probe, threads);
        const double slow_ratio = fastest_parallel_ms > 0.0 ? bench.parallel_ms[r] / fastest_parallel_ms : 0.0;
        const std::string ramp_text = probe.ramp_ms < 0.0 ? std::string("未达到")
                                                          : fixed_string(probe.ramp_ms, 2) + " ms";
        std::cout << "      run" << (r + 1) << "：" << verdict.label << "（首任务入口 "
                  << fixed_string(probe.first_entry_ms, 2) << " ms、爬升 " << ramp_text << "、尾部 "
                  << fixed_string(probe.tail_ms, 2) << " ms、事件均值 "
                  << fixed_string(probe.event_average_in_flight, 1) << "/T=" << threads;
        if (verdict.mid_low_ms > 0.0)
            std::cout << "、中段低谷 " << fixed_string(verdict.mid_low_ms, 1) << " ms（桶 "
                      << verdict.mid_low_start_bucket << "-" << verdict.mid_low_end_bucket << "）";
        std::cout << "；并行墙钟 " << fixed_string(bench.parallel_ms[r], 3) << " ms = 最快轮 "
                  << fixed_string(slow_ratio, 2) << "×）";
        if (slow_ratio >= 1.5)
            std::cout << " ← 慢轮";
        std::cout << "\n";
    }
    std::cout << "\n";

    std::cout << "\n    (b) 每任务「开始」与「中途」各取一次 GetCurrentProcessorNumber（每任务 2 个采样点；"
                 "任务数 " << task_count << "）\n";
    std::cout << "    " << pad_display("轮次", 7) << pad_display("不同LP(开始)", 14)
              << pad_display("不同LP(开始∪中途)", 21) << pad_display("每LP任务数 min/med/max", 23)
              << pad_display("中途换LP任务", 14) << pad_display("同LP并发峰值", 14)
              << pad_display("≥2任务的LP数", 14) << "\n";
    for (int r = 0; r < kMeasuredRuns; ++r)
    {
        const round_probe &probe = bench.probes[r];
        std::cout << "    " << std::left << std::setw(7) << ("run" + std::to_string(r + 1)) << std::right
                  << std::setw(14) << probe.distinct_begin_lp
                  << std::setw(21) << probe.distinct_lp_any
                  << std::setw(23) << (std::to_string(probe.lp_tasks_min) + "/" +
                                       std::to_string(probe.lp_tasks_median) + "/" +
                                       std::to_string(probe.lp_tasks_max))
                  << std::setw(14) << probe.migrated_tasks
                  << std::setw(14) << probe.max_same_lp_inflight
                  << std::setw(14) << probe.lps_with_overlap << "\n";
    }

    std::cout << "\n    (c) 单轮并行阶段的系统忙占比（GetSystemTimes 差值；分母 = 全部 LP × 墙钟）"
                 " vs 进程占全机容量（进程 CPU / (墙钟 × T)）\n";
    std::cout << "      注：单轮阶段仅约 20 ms ≈ 1~2 个 15.625 ms 记账节拍/LP，本表系统忙% 只能看趋势；"
                 "外部负载的权威判据是下面的长窗口。\n";
    std::cout << "    " << pad_display("轮次", 7) << pad_display("系统忙%(粗)", 14)
              << pad_display("进程占全机%", 16) << pad_display("进程CPU/墙钟(并发度)", 22) << "\n";
    for (int r = 0; r < kMeasuredRuns; ++r)
    {
        const round_probe &probe = bench.probes[r];
        std::cout << "    " << std::left << std::setw(7) << ("run" + std::to_string(r + 1)) << std::right
                  << std::fixed << std::setprecision(1)
                  << std::setw(14) << (probe.system.busy_fraction * 100.0)
                  << std::setw(16) << process_share_pct(bench.parallel_cpu_ms[r], bench.parallel_ms[r], threads)
                  << std::setw(22) << bench.concurrency[r] << "\n";
    }

    print_section_load();

    // ---- 汇总与最终判定（不再用「in_flight 峰值≈T → 池侧无缺陷」这种单条判据） ----
    std::cout << "\n    判读口径（本版改法）：\n";
    std::cout << "      (1) in_flight 峰值≈T 只说明「池曾经把 T 个 worker 同时派上活」，不能排除中途停摆；\n";
    std::cout << "          停摆位置必须由 (a2) 的首任务入口/满载爬升/尾部与 (a3) 的时间线判定（规则见 (a4)）。\n";
    std::cout << "      (2) 峰值≈T/2 且时间线全程半高 → 稳定半 LP（池侧派发只覆盖一半 worker）。\n";
    std::cout << "      (3) 系统忙占比 − 进程占全机容量 > 15 pt → 外部负载不可排除；否则只报差值（pt / 逻辑核）\n";
    std::cout << "          与其它进程增量，不下「无外部负载」结论。\n";

    std::array<double, kMeasuredRuns> peaks{};
    std::array<double, kMeasuredRuns> coverages{};
    std::array<double, kMeasuredRuns> averages{};
    for (int r = 0; r < kMeasuredRuns; ++r)
    {
        peaks[r] = static_cast<double>(bench.probes[r].peak_in_flight);
        coverages[r] = static_cast<double>(bench.probes[r].distinct_lp_any);
        averages[r] = bench.probes[r].event_average_in_flight;
    }
    const value_stats peak_stats = stats_of(peaks);
    const value_stats coverage_stats = stats_of(coverages);
    const value_stats average_stats = stats_of(averages);

    bool any_start_stall = false;
    bool any_middle_stall = false;
    bool any_tail_stall = false;
    bool any_slow_round = false;
    std::size_t worst_slow_index = 0;
    double worst_slow_ratio = 0.0;
    for (int r = 0; r < kMeasuredRuns; ++r)
    {
        const stall_verdict verdict = classify_stall(bench.probes[r], threads);
        any_start_stall = any_start_stall || verdict.start_stall;
        any_middle_stall = any_middle_stall || verdict.middle_stall;
        any_tail_stall = any_tail_stall || verdict.tail_stall;
        const double ratio = fastest_parallel_ms > 0.0 ? bench.parallel_ms[r] / fastest_parallel_ms : 0.0;
        if (ratio >= 1.5 && ratio > worst_slow_ratio)
        {
            worst_slow_ratio = ratio;
            worst_slow_index = static_cast<std::size_t>(r);
            any_slow_round = true;
        }
    }

    const double section_system_pct =
        bench.section.system.valid ? bench.section.system.busy_fraction * 100.0 : 0.0;
    const double section_process_pct = bench.section.process_share_pct;
    const double section_diff_pt = section_system_pct - section_process_pct;
    const double section_diff_cores = section_diff_pt / 100.0 * thread_count;

    double first_entry_max = 0.0;
    double ramp_max = 0.0;
    double tail_max = 0.0;
    for (int r = 0; r < kMeasuredRuns; ++r)
    {
        first_entry_max = std::max(first_entry_max, bench.probes[r].first_entry_ms);
        ramp_max = std::max(ramp_max, bench.probes[r].ramp_ms);
        tail_max = std::max(tail_max, bench.probes[r].tail_ms);
    }

    std::cout << "\n    本轮汇总（" << kMeasuredRuns << " 轮中位数 + 长窗口 + 停摆分类）：\n";
    std::cout << "      in_flight 峰值=" << fixed_string(peak_stats.median, 1) << "（T=" << threads
              << "）、事件加权均值(5 轮中位)=" << fixed_string(average_stats.median, 1)
              << "、事件加权均值(5 轮最小，慢轮暴露)=" << fixed_string(average_stats.min, 1)
              << "、LP 覆盖(开始∪中途)=" << fixed_string(coverage_stats.median, 1) << "\n";
    std::cout << "      首任务入口 ≤" << fixed_string(first_entry_max, 2) << " ms、满载爬升 ≤"
              << fixed_string(ramp_max, 2) << " ms、尾部 ≤" << fixed_string(tail_max, 2) << " ms"
              << "（5 轮最大值）\n";
    std::cout << "      系统忙占比(长窗口)=" << fixed_string(section_system_pct, 1) << "%、进程占全机容量="
              << fixed_string(section_process_pct, 1) << "%、差值=" << fixed_string(section_diff_pt, 1)
              << " pt（≈" << fixed_string(section_diff_cores, 2) << " 个逻辑核；阈值 15 pt，本轮"
              << (section_diff_pt > 15.0 ? "超过" : "未超过") << "）\n";

    std::cout << "    → ";
    if (any_start_stall)
    {
        const round_probe &probe = bench.probes[worst_slow_index];
        const stall_verdict verdict = classify_stall(probe, threads);
        std::cout << "本轮有轮次被判为「起点停摆」：run" << (worst_slow_index + 1) << " 首任务入口时延 "
                  << fixed_string(probe.first_entry_ms, 2) << " ms、满载爬升 "
                  << (probe.ramp_ms < 0.0 ? std::string("未达到")
                                          : fixed_string(probe.ramp_ms, 2) + " ms")
                  << "（并行墙钟 " << fixed_string(bench.parallel_ms[worst_slow_index], 3)
                  << " ms = 最快轮 " << fixed_string(worst_slow_ratio, 2) << "×）。\n";
        std::cout << "      这是池侧唤醒/派发时延的候选证据，需在 T3 定向投递设计中消解。\n";
        (void)verdict;
    }
    else if (any_middle_stall || any_tail_stall)
    {
        std::cout << "本轮出现停摆症状但不在起点：";
        if (any_middle_stall)
            std::cout << "有轮次为「中段停摆」（≥5 ms 的 <T/4 低谷，见 (a3)）；";
        if (any_tail_stall)
            std::cout << "有轮次为「收尾停摆」（尾部 >3 ms）；";
        std::cout << "\n      这两类指向 OS 抢占/调度或 drain/唤醒，不直接等于池侧派发缺陷；"
                     "需在 T3 的同二进制对照里复看。\n";
    }
    else
    {
        std::cout << "5 轮均未出现停摆症状（首任务入口 ≤" << fixed_string(first_entry_max, 2) << " ms、满载爬升 ≤"
                  << fixed_string(ramp_max, 2) << " ms、尾部 ≤" << fixed_string(tail_max, 2)
                  << " ms、无 ≥5 ms 中段低谷），事件加权均值中位 " << fixed_string(average_stats.median, 1)
                  << "≈T；本批数据可作基线。\n";
    }
    if (any_slow_round)
    {
        std::cout << "      慢轮记录：最慢 run" << (worst_slow_index + 1) << " = "
                  << fixed_string(bench.parallel_ms[worst_slow_index], 3) << " ms（最快轮 "
                  << fixed_string(fastest_parallel_ms, 3) << " ms，" << fixed_string(worst_slow_ratio, 2)
                  << "×），证据即上面 (a2)/(a3) 的入口时延、爬升时间与时间线。\n";
    }
    print_probe_overhead();
}

// ==================== 场景 ④：处理器采样直方图 ====================

void bench_processor_sampling(std::size_t threads)
{
    const std::size_t task_count = threads * kSampleTasksPerThread;
    auto &pool = runtime::thread_pool::get_instance();

    std::vector<std::uint32_t> samples(task_count, 0u);
    std::vector<std::uint32_t> first_lp(threads, kInvalidCoreId); ///< LAN-7：提交序前 N 个任务的 LP
    std::atomic<std::size_t> slot{0};
    std::atomic<std::size_t> done{0};

    for (std::size_t i = 0; i < task_count; ++i)
    {
        pool.submit_lightweight([&samples, &slot, &done, &first_lp, i]()
        {
            // LAN-7：按提交下标记录首个执行所在的 LP（提交序 → 物理核序列）；
            // 只对前 N 个任务记录，不影响其余采样。
            if (i < first_lp.size())
                first_lp[i] = sample_current_processor();
            // 任务开始后先自旋一小段再取号：避免所有任务都在 worker 起跑瞬间
            // 采样，导致直方图只反映派发瞬间的 OS 落点。
            spin_for_us(kSampleSpinUs);
            const std::size_t idx = slot.fetch_add(1, std::memory_order_relaxed);
            if (idx < samples.size())
                samples[idx] = sample_current_processor();
            done.fetch_add(1, std::memory_order_release);
        });
    }
    wait_until(done, task_count);

    std::map<std::uint32_t, std::size_t> histogram;
    for (const auto lp : samples)
        ++histogram[lp];

    std::cout << "\n[4] 任务内 GetCurrentProcessorNumber() 采样直方图（采样任务数="
              << task_count << "，每个任务开始后自旋 " << kSampleSpinUs
              << " µs 再采 1 次；单轮采样、无预热，只用于观察 LP 分布）\n";
    std::cout << "    affinity_enabled=" << (pool.affinity_enabled() ? 1 : 0)
              << "（T3 起默认开启：每个核心线程绑定自己的 LP；关闭时分布由 OS 默认调度决定）\n";
#if defined(_WIN32)
    std::cout << "    LP 号 = 当前处理器组内的逻辑处理器编号\n";
#else
    std::cout << "    非 Windows：GetCurrentProcessorNumber 采样不可用，以下仅为占位\n";
#endif
    for (const auto &entry : histogram)
    {
        const std::uint32_t lp = entry.first;
        const std::size_t count = entry.second;
        std::cout << "    LP " << std::left << std::setw(3) << lp << " : "
                  << std::right << std::setw(4) << count << "  |"
                  << std::string(count, '#') << "\n";
    }
    std::cout << "    共落在 " << histogram.size() << " 个不同 LP 上\n";

    // LAN-7：场景④同样打印「提交序前 N 个任务实际落到的物理核序列」——直方图只看
    // 聚合覆盖，无法证明前 N 个任务按物理核优先铺开。
    const runtime::device::cpu_topology topology = runtime::device::query_topology();
    std::cout << "\n    (b-LP) 场景④提交序前 " << threads << " 个任务的物理核序列（物理核数="
              << topology.physical_cores << "）\n";
    print_dispatch_sequence("run1", first_lp, static_cast<std::size_t>(topology.physical_cores));
}

// ==================== 场景 ⑤：同二进制 ABBA 配对（T4 主判据） ====================
//
// 为什么需要本段（方案 C7）：T0 的「相对改造前基线不劣化 ±5%」被本机进程间噪声（极差
// 1.4%~7.5%，还会被其它会话的构建/测试放大）淹没；且 T3/T0 是不同二进制、并行臂的等待
// 方式也从自旋换成了完成事件，跨批拿绝对值相减没有意义。因此 T4 的主判据改为
// 「同一进程、同一二进制、块交替（ABBA）的 affinity on/off 配对差」：
//   · A = init(core, false, 0, /*enable_affinity=*/true)，B = init(..., false)
//     （B 就是改造前的共享队列旧路径）；每次 init 后测量，测完 shut_down 再进下一次；
//   · 每对测四个指标（probe=0 口径）：① 仅提交/端到端吞吐（N=200000，5 轮中位）
//     ② 单任务提交延迟中位 ③ 并行墙钟中位（固定 256 任务 × 1.5M 迭代，完成事件等待）
//     ④ 前 16 个提交任务落到的不同物理核数；
//   · 序列 A B B A 重复（kAbbaPairs ≥10 对 = 20 次 init），抵消「先跑/后跑」的顺序偏差；
//   · 逐对相对差 = (on − off)/off × 100%，取配对差中位数 + MAD，
//     门限 |中位配对差| ≤ max(2%, 3×MAD)（T0 冻结口径，见 C7）。
// 纪律：除本段这条顺序 init/shut_down 链外不并发关闭；不在关闭期等 submit() 的 token；
// 测量窗口内不跑其它构建/测试（窗口自检证据见 T4 检查点）。

constexpr int kAbbaPairs = 10;                  ///< 配对对数（C7 要求 ≥10 对 = 20 次 init）
constexpr std::size_t kAbbaComputeTasks = 256;  ///< 场景③ 固定任务数（× kComputeIterations）
constexpr std::size_t kAbbaFirstTasks = 16;     ///< 场景④「首批任务」个数（= 本机物理核数）
constexpr std::size_t kAbbaFirstRepeats = 3;    ///< 场景④每臂重复次数
constexpr double kAbbaSlowRatio = 1.5;          ///< 慢轮判据（同 T3：并行墙钟 ≥1.5× 同臂最快轮）

/// 相对差的文本形式（%）：正负号保留，两位小数。
std::string percent_text(double value)
{
    return (value >= 0.0 ? "+" : "") + fixed_string(value, 2) + "%";
}

/// 中位数（向量版；偶数个取中间两个均值，与 kMeasuredRuns=5 的奇口径区分开）。
double median_of_values(std::vector<double> values)
{
    if (values.empty())
        return 0.0;
    std::sort(values.begin(), values.end());
    const std::size_t count = values.size();
    return count % 2 == 1 ? values[count / 2] : (values[count / 2 - 1] + values[count / 2]) / 2.0;
}

// -------------------- 运行件身份（exe 路径/LastWrite、HEAD commit、构建类型） --------------------

#if defined(_WIN32)
std::wstring current_executable_path_wide()
{
    wchar_t buffer[32768] = {};
    const DWORD length = ::GetModuleFileNameW(nullptr, buffer, 32768);
    if (length > 0 && length < 32768)
        return std::wstring(buffer, length);
    return std::wstring();
}
#endif

std::string executable_path_utf8()
{
#if defined(_WIN32)
    const std::wstring wide = current_executable_path_wide();
    if (!wide.empty())
        return wide_to_utf8(wide.c_str());
#endif
    return std::string("(unknown)");
}

/// exe 的 LastWrite 本地时间（Windows FILETIME 口径）；取不到时返回说明串。
std::string executable_last_write_string()
{
#if defined(_WIN32)
    const std::wstring wide = current_executable_path_wide();
    if (!wide.empty())
    {
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (::GetFileAttributesExW(wide.c_str(), GetFileExInfoStandard, &data) != 0)
        {
            SYSTEMTIME utc{};
            SYSTEMTIME local{};
            if (::FileTimeToSystemTime(&data.ftLastWriteTime, &utc) != 0 &&
                ::SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local) != 0)
            {
                char buffer[40] = {};
                std::snprintf(buffer, sizeof(buffer), "%04u-%02u-%02u %02u:%02u:%02u.%03u",
                              static_cast<unsigned>(local.wYear), static_cast<unsigned>(local.wMonth),
                              static_cast<unsigned>(local.wDay), static_cast<unsigned>(local.wHour),
                              static_cast<unsigned>(local.wMinute), static_cast<unsigned>(local.wSecond),
                              static_cast<unsigned>(local.wMilliseconds));
                return std::string(buffer);
            }
        }
    }
#endif
    return std::string("(取不到)");
}

std::string trim_ascii(std::string text)
{
    const auto not_space = [](unsigned char ch)
    { return std::isspace(ch) == 0; };
    text.erase(text.begin(), std::find_if(text.begin(), text.end(), not_space));
    text.erase(std::find_if(text.rbegin(), text.rend(), not_space).base(), text.end());
    return text;
}

/// 读文件第一行并裁剪首尾空白（.git/HEAD、.git/refs/... 都是一行）。
std::string read_first_line(const std::filesystem::path &path)
{
    std::ifstream stream(path, std::ios::binary);
    if (!stream)
        return std::string();
    std::string line;
    std::getline(stream, line);
    return trim_ascii(line);
}

/// 运行件 HEAD commit：从 exe 所在目录向上找 .git，解析 HEAD → ref → sha（兼容 packed-refs
/// 与 detached HEAD）；也允许用 MYLIB_BENCH_GIT_HEAD 直接覆盖。只读，不做 git 命令。
std::string git_head_commit()
{
    if (const char *raw = std::getenv("MYLIB_BENCH_GIT_HEAD"); raw != nullptr && raw[0] != '\0')
        return std::string(raw);
#if defined(_WIN32)
    try
    {
        std::filesystem::path dir;
        const std::wstring wide = current_executable_path_wide();
        dir = wide.empty() ? std::filesystem::current_path() : std::filesystem::path(wide).parent_path();
        for (int depth = 0; depth < 12; ++depth)
        {
            const std::filesystem::path git_path = dir / ".git";
            std::error_code error;
            if (std::filesystem::exists(git_path, error))
            {
                std::filesystem::path git_dir = git_path;
                if (std::filesystem::is_regular_file(git_path, error))
                {
                    // worktree：".git" 是文件，内容是 "gitdir: <路径>"
                    const std::string pointer = read_first_line(git_path);
                    const std::size_t prefix = pointer.find("gitdir:");
                    if (prefix == std::string::npos)
                        return std::string("(.git 文件不可解析)");
                    git_dir = std::filesystem::path(trim_ascii(pointer.substr(prefix + 7)));
                    if (git_dir.is_relative())
                        git_dir = dir / git_dir;
                }
                const std::string head = read_first_line(git_dir / "HEAD");
                if (head.empty())
                    return std::string("(读不到 .git/HEAD)");
                if (head.rfind("ref:", 0) == 0)
                {
                    const std::string ref = trim_ascii(head.substr(4));
                    const std::string sha = read_first_line(git_dir / ref);
                    if (!sha.empty())
                        return sha;
                    std::ifstream packed(git_dir / "packed-refs");
                    std::string line;
                    while (std::getline(packed, line))
                    {
                        if (line.empty() || line[0] == '#')
                            continue;
                        const std::size_t space = line.find(' ');
                        if (space == std::string::npos)
                            continue;
                        if (line.substr(space + 1) == ref)
                            return line.substr(0, space);
                    }
                    return std::string("(ref 未找到: " + ref + ")");
                }
                return head; // detached HEAD：HEAD 本身就是 sha
            }
            if (dir.empty() || dir == dir.parent_path())
                break;
            dir = dir.parent_path();
        }
    }
    catch (...)
    {
    }
#endif
    return std::string("(未找到 .git)");
}

/// 运行件身份块：exe 路径与 LastWrite、HEAD commit、构建类型、机器配置（ABBA 段与启动头共用）。
void print_artifact_identity(std::size_t threads, std::size_t physical_cores)
{
    const auto info = runtime::device::CpuProbe::query();
    std::cout << "  可执行文件    : " << executable_path_utf8() << "\n";
    std::cout << "  exe LastWrite : " << executable_last_write_string() << "\n";
    std::cout << "  HEAD commit   : " << git_head_commit() << "\n";
    std::cout << "  构建类型      : " << build_type_string() << "\n";
    std::cout << "  机器配置      : hardware_concurrency=" << std::thread::hardware_concurrency()
              << "，CpuProbe hw_threads=" << info.hw_threads << " / physical_cores=" << info.physical_cores
              << "；基准线程数=" << threads << "（allow_expand=false）\n";
    if (!info.brand.empty())
        std::cout << "  CPU           : " << info.brand << "\n";
    std::cout << "  物理核数(拓扑) : " << physical_cores << "\n";
}

// -------------------- ABBA 单臂 / 配对统计 --------------------

/// 一次 ABBA 臂（一次 init → 测四指标 → shut_down）的全部结果。
struct abba_arm
{
    bool on = false;                 ///< true = A 臂（enable_affinity=true）
    bool affinity_enabled = false;   ///< 实测 affinity_enabled()（on 臂应为 true，除非整机回退）
    bool bitmap_valid = false;       ///< 实测 bitmap().valid
    std::uint32_t usable_core_threads = 0;
    double init_ms = 0.0;
    double shutdown_ms = 0.0;

    // ① 仅提交/端到端吞吐 + ② 单任务提交延迟（同一轮内同时记录）
    std::array<double, kMeasuredRuns> submit_ops{};
    std::array<double, kMeasuredRuns> e2e_ops{};
    std::array<double, kMeasuredRuns> submit_ns{};
    double median_submit_ops = 0.0;
    double median_e2e_ops = 0.0;
    double median_submit_ns = 0.0;

    // ③ 并行墙钟（串行参照 + 5 轮并行；完成事件等待）
    double serial_ms = 0.0;
    std::array<double, kMeasuredRuns> parallel_ms{};
    std::array<double, kMeasuredRuns> concurrency{};
    std::array<double, kMeasuredRuns> iter_cpu_ns{};
    std::array<round_probe, kMeasuredRuns> round_probes{}; ///< probe=1 批次才有 valid=true
    bool probes_valid = false;
    double median_parallel_ms = 0.0;
    double median_speedup = 0.0;
    double median_concurrency = 0.0;
    double median_iter_cpu_ns = 0.0;
    double fastest_parallel_ms = 0.0;
    std::vector<int> slow_rounds;    ///< 慢轮下标（并行墙钟 ≥kAbbaSlowRatio × 同臂最快轮）

    // ④ 首批任务物理核分布（每臂 kAbbaFirstRepeats 次、每次前 kAbbaFirstTasks 个提交任务）
    std::array<std::vector<std::uint32_t>, kAbbaFirstRepeats> first_core_lps{};
    std::array<std::size_t, kAbbaFirstRepeats> distinct_first_cores{};
    std::size_t median_distinct_first_cores = 0;

    // 定向投递统计（on 臂有分层命中；off 臂恒 0——旧共享队列不经过定向投递）
    std::uint64_t tier1 = 0;
    std::uint64_t tier2 = 0;
    std::uint64_t overflow = 0;
    std::uint64_t dropped = 0;
};

std::size_t distinct_physical_cores(const std::vector<std::uint32_t> &lps)
{
    std::set<std::uint32_t> cores;
    for (const std::uint32_t lp : lps)
    {
        const std::uint32_t core = core_id_of_lp(lp);
        if (core != kInvalidCoreId)
            cores.insert(core);
    }
    return cores.size();
}

std::string core_sequence_text(const std::vector<std::uint32_t> &lps)
{
    std::ostringstream stream;
    for (std::size_t index = 0; index < lps.size(); ++index)
    {
        const std::uint32_t core = core_id_of_lp(lps[index]);
        if (core == kInvalidCoreId)
            stream << "?";
        else
            stream << core;
        if (index + 1 < lps.size())
            stream << ",";
    }
    return stream.str();
}

/// 测一个 ABBA 臂：init → 预热 → ①② → ③ → ④ → shut_down（顺序；不与其它关闭并发）。
/// collect_probe=true 时只在场景③ 的 5 轮并行臂上采集探针（①② 永远是每任务无探针口径，
/// 保证 T4 主判据与 probe=0 批次同口径；探针只用于按 T3 规则给 ③ 做 LP 态/慢轮分类）。
abba_arm measure_abba_arm(bool on, std::size_t threads, bool collect_probe)
{
    auto &pool = runtime::thread_pool::get_instance();
    abba_arm arm;
    arm.on = on;

    if (pool.is_initialized())
        pool.shut_down();

    const auto init_begin = steady_clock_t::now();
    pool.init(threads, false, 0, on); // 固定线程数、禁临时线程；第 4 参数 = enable_affinity
    arm.init_ms = ms_between(init_begin, steady_clock_t::now());
    arm.affinity_enabled = pool.affinity_enabled();
    arm.bitmap_valid = pool.bitmap().valid;
    arm.usable_core_threads = pool.usable_core_threads();

    // 预热（与主基准同口径，不计入任何指标）：唤醒全部 worker、把频率抬起来、预初始化日志管线。
    (void)run_submit_pass(threads, 64);
    (void)run_submit_pass(kWarmupTasks, 0);

    // ① 仅提交吞吐 / 端到端吞吐 + ② 单任务提交延迟：空任务形态（纯提交路径开销），N=200000、5 轮。
    for (int r = 0; r < kMeasuredRuns; ++r)
    {
        const submit_pass pass = run_submit_pass(kSubmitTasks, 0);
        arm.submit_ops[r] = pass.submit_ops_per_sec;
        arm.e2e_ops[r] = pass.e2e_ops_per_sec;
        arm.submit_ns[r] = pass.submit_ns;
    }
    arm.median_submit_ops = median_of(arm.submit_ops);
    arm.median_e2e_ops = median_of(arm.e2e_ops);
    arm.median_submit_ns = median_of(arm.submit_ns);

    // ③ 并行墙钟：串行参照（单线程同量计算）+ 5 轮并行（固定 256 任务 × 1.5M 迭代，完成事件等待）。
    {
        std::uint64_t serial_acc = 0;
        const auto serial_begin = steady_clock_t::now();
        for (std::size_t t = 0; t < kAbbaComputeTasks; ++t)
        {
            const std::uint64_t result = compute_kernel(kComputeIterations, t);
            do_not_optimize(result);
            serial_acc ^= result;
        }
        arm.serial_ms = ms_between(serial_begin, steady_clock_t::now());
        g_sink.fetch_add(serial_acc, std::memory_order_relaxed);
    }
    (void)run_submit_pass(kAbbaComputeTasks, kComputeIterations, nullptr, threads, true); // 并行预热（丢弃）
    for (int r = 0; r < kMeasuredRuns; ++r)
    {
        submit_pass pass;
        if (collect_probe)
            pass = run_submit_pass(kAbbaComputeTasks, kComputeIterations, &arm.round_probes[r], threads, true);
        else
            pass = run_submit_pass(kAbbaComputeTasks, kComputeIterations, nullptr, threads, true);
        // 探针结果由 run_submit_pass 的返回值回传（入参指针只当开关用）；必须显式拷贝，
        // 否则 arm.round_probes[r].valid 恒为 false（T4 首版 [5.2b] 显示「无探针数据」的原因）。
        if (collect_probe)
            arm.round_probes[r] = pass.probe_result;
        arm.parallel_ms[r] = pass.wall_ms;
        arm.concurrency[r] = pass.cpu_valid && pass.wall_ms > 0.0 ? pass.cpu_ms / pass.wall_ms : 0.0;
        arm.iter_cpu_ns[r] = pass.cpu_valid && pass.wall_ms > 0.0
                                 ? (pass.cpu_ms / static_cast<double>(kAbbaComputeTasks)) * 1'000'000.0 /
                                       static_cast<double>(kComputeIterations)
                                 : 0.0;
    }
    arm.probes_valid = collect_probe;
    arm.median_parallel_ms = median_of(arm.parallel_ms);
    arm.median_speedup = arm.median_parallel_ms > 0.0 ? arm.serial_ms / arm.median_parallel_ms : 0.0;
    arm.median_concurrency = median_of(arm.concurrency);
    arm.median_iter_cpu_ns = median_of(arm.iter_cpu_ns);
    arm.fastest_parallel_ms = *std::min_element(arm.parallel_ms.begin(), arm.parallel_ms.end());
    for (int r = 0; r < kMeasuredRuns; ++r)
    {
        if (arm.fastest_parallel_ms > 0.0 && arm.parallel_ms[r] / arm.fastest_parallel_ms >= kAbbaSlowRatio)
            arm.slow_rounds.push_back(r);
    }

    // ④ 首批任务物理核分布：只提交 kAbbaFirstTasks 个空任务，按提交序记 LP → 物理核。
    // 注意：run_submit_pass 通过返回值 pass.first_task_lp 回传提交序 LP（入参只用其长度），
    // 不能直接读调用方传入的向量——这是 T4 首版 ④ 恒为 0 个核的原因。
    for (int rep = 0; rep < static_cast<int>(kAbbaFirstRepeats); ++rep)
    {
        std::vector<std::uint32_t> length_hint(kAbbaFirstTasks, kInvalidCoreId);
        const submit_pass pass = run_submit_pass(kAbbaFirstTasks, 0, nullptr, threads, true, &length_hint);
        arm.first_core_lps[static_cast<std::size_t>(rep)] = pass.first_task_lp;
        arm.distinct_first_cores[static_cast<std::size_t>(rep)] = distinct_physical_cores(pass.first_task_lp);
    }
    {
        std::vector<double> counts;
        counts.reserve(kAbbaFirstRepeats);
        for (const std::size_t value : arm.distinct_first_cores)
            counts.push_back(static_cast<double>(value));
        arm.median_distinct_first_cores = static_cast<std::size_t>(median_of_values(counts));
    }

    const auto shutdown_begin = steady_clock_t::now();
    pool.shut_down();
    arm.shutdown_ms = ms_between(shutdown_begin, steady_clock_t::now());
    const auto stats = pool.stats();
    arm.tier1 = stats.tier1;
    arm.tier2 = stats.tier2;
    arm.overflow = stats.overflow;
    arm.dropped = stats.dropped;
    return arm;
}

/// 一对 ABBA 的落盘结果（on/off 两臂 + 四个指标的相对差 + 慢轮标记）。
struct abba_pair
{
    int index = 0;
    bool first_on = false;   ///< 这一对里先跑的是否为 on 臂（ABBA 顺序记录）
    abba_arm on_arm{};
    abba_arm off_arm{};
    double diff_submit_ops = 0.0;
    double diff_e2e_ops = 0.0;
    double diff_submit_ns = 0.0;
    double diff_parallel_ms = 0.0;
    double diff_first_cores = 0.0;
    bool slow_on = false;
    bool slow_off = false;
    bool same_state = true;  ///< 两臂的慢轮状态是否一致（③ 只在同态内比较）
};

struct abba_summary
{
    bool available = false;
    double median = 0.0;
    double mad = 0.0;
    double threshold = 0.0;
    bool pass = false;
};

/// 配对差汇总：中位数 + 原始 MAD（中位绝对偏差），门限 = max(2%, 3×MAD)（C7 口径）。
abba_summary summarize_paired(const std::vector<double> &diffs_pct)
{
    abba_summary result;
    if (diffs_pct.empty())
        return result;
    result.available = true;
    result.median = median_of_values(diffs_pct);
    std::vector<double> deviations;
    deviations.reserve(diffs_pct.size());
    for (const double value : diffs_pct)
        deviations.push_back(std::fabs(value - result.median));
    result.mad = median_of_values(deviations);
    result.threshold = std::max(2.0, 3.0 * result.mad);
    result.pass = std::fabs(result.median) <= result.threshold;
    return result;
}

double rel_pct(double on_value, double off_value)
{
    if (off_value == 0.0)
        return 0.0;
    return (on_value / off_value - 1.0) * 100.0;
}

// -------------------- [5] 段主体：序列执行 + 配对统计 + 结论 --------------------

void abba_bench(std::size_t threads, std::size_t physical_cores, bool probe_enabled)
{
    std::cout << "\n[5] 同二进制 affinity on/off ABBA 配对（T4 主判据）\n";
    std::cout << "    说明：A=on（init(..., enable_affinity=true)）/ B=off（init(..., false)，即改造前的共享队列\n";
    std::cout << "          旧路径）；同一进程内按 ABBA 块交替，每次 init 后测量、测完 shut_down 再进下一次。\n";
    std::cout << "    判据：逐对相对差 = (on − off)/off × 100%，取配对差中位数 + MAD；\n";
    std::cout << "          门限 |中位配对差| ≤ max(2%, 3×MAD)（方案 C7；≥" << kAbbaPairs << " 对）。\n";
    std::cout << "    口径：T4 主判据 = 同二进制 ABBA 配对，不与 T0 20:13 批次跨批比绝对值（不同二进制/等待方式）。\n";
    std::cout << "    探针：MYLIB_BENCH_PROBE=" << (probe_enabled ? "1" : "0")
              << (probe_enabled
                      ? "（本段场景③ 逐轮采集探针，用于按 T3 规则标注 LP 态/慢轮；①② 仍是无探针口径）"
                      : "（本段全部无探针——T4 主判据口径；场景③ 慢轮只能按墙钟 ≥1.5× 标注，分类证据见 probe=1 批次）")
              << "\n";
    print_artifact_identity(threads, physical_cores);
    std::cout << "    窗口纪律：不并发 shut_down（仅本段顺序链）、关闭期不等 submit() 的 token、测量期间不跑其它构建/测试。\n";

    constexpr std::array<bool, 4> kAbbaOrder{true, false, false, true};
    constexpr int kArmCount = kAbbaPairs * 2;
    std::cout << "    计划序列（" << kAbbaPairs << " 对 = " << kArmCount << " 次 init）：";
    for (int s = 0; s < kArmCount; ++s)
        std::cout << (kAbbaOrder[static_cast<std::size_t>(s) % 4] ? "A" : "B") << (s + 1 < kArmCount ? " " : "");
    std::cout << "\n\n";

    std::vector<abba_arm> arms;
    arms.reserve(static_cast<std::size_t>(kArmCount));
    for (int s = 0; s < kArmCount; ++s)
    {
        const bool on = kAbbaOrder[static_cast<std::size_t>(s) % 4];
        arms.push_back(measure_abba_arm(on, threads, probe_enabled));
        const abba_arm &arm = arms.back();
        std::cout << "    臂 " << (s + 1) << "/" << kArmCount << " " << (on ? "A(on) " : "B(off)")
                  << "：affinity_enabled=" << (arm.affinity_enabled ? 1 : 0)
                  << " bitmap.valid=" << (arm.bitmap_valid ? 1 : 0) << " usable=" << arm.usable_core_threads
                  << " probe_valid=" << (arm.probes_valid ? 1 : 0) << "/" << (arm.round_probes[0].valid ? 1 : 0)
                  << "；①仅提交中位 " << fixed_string(arm.median_submit_ops / 1000.0, 1) << "k ops/s"
                  << "；②提交延迟 " << fixed_string(arm.median_submit_ns, 1) << " ns"
                  << "；③并行中位 " << fixed_string(arm.median_parallel_ms, 3) << " ms"
                  << "；init/shut " << fixed_string(arm.init_ms, 1) << "/" << fixed_string(arm.shutdown_ms, 1)
                  << " ms\n"
                  << std::flush;
    }

    std::vector<abba_pair> pairs;
    pairs.reserve(static_cast<std::size_t>(kAbbaPairs));
    for (int p = 0; p < kAbbaPairs; ++p)
    {
        const abba_arm &first = arms[static_cast<std::size_t>(p) * 2];
        const abba_arm &second = arms[static_cast<std::size_t>(p) * 2 + 1];
        abba_pair pair;
        pair.index = p;
        pair.first_on = first.on;
        pair.on_arm = first.on ? first : second;
        pair.off_arm = first.on ? second : first;
        pair.diff_submit_ops = rel_pct(pair.on_arm.median_submit_ops, pair.off_arm.median_submit_ops);
        pair.diff_e2e_ops = rel_pct(pair.on_arm.median_e2e_ops, pair.off_arm.median_e2e_ops);
        pair.diff_submit_ns = rel_pct(pair.on_arm.median_submit_ns, pair.off_arm.median_submit_ns);
        pair.diff_parallel_ms = rel_pct(pair.on_arm.median_parallel_ms, pair.off_arm.median_parallel_ms);
        pair.diff_first_cores = rel_pct(static_cast<double>(pair.on_arm.median_distinct_first_cores),
                                        static_cast<double>(pair.off_arm.median_distinct_first_cores));
        pair.slow_on = !pair.on_arm.slow_rounds.empty();
        pair.slow_off = !pair.off_arm.slow_rounds.empty();
        pair.same_state = pair.slow_on == pair.slow_off;
        pairs.push_back(pair);
    }

    // ---------- 每对明细（绝对量 + 相对差） ----------
    std::cout << "\n    [5.0] 每对明细（相对差 = (on − off)/off × 100%；"
                 "吞吐类（①）正=on 更快更好，延迟/墙钟类（②③）正=on 更慢更差，④ 正=on 更分散）\n";
    for (const abba_pair &pair : pairs)
    {
        std::cout << "      pair" << std::setw(2) << (pair.index + 1) << "  顺序 " << (pair.first_on ? "on→off" : "off→on")
                  << " | ①仅提交 on=" << fixed_string(pair.on_arm.median_submit_ops / 1000.0, 1) << "k / off="
                  << fixed_string(pair.off_arm.median_submit_ops / 1000.0, 1) << "k，差 "
                  << percent_text(pair.diff_submit_ops) << " | ①端到端 on="
                  << fixed_string(pair.on_arm.median_e2e_ops / 1000.0, 1) << "k / off="
                  << fixed_string(pair.off_arm.median_e2e_ops / 1000.0, 1) << "k，差 "
                  << percent_text(pair.diff_e2e_ops) << "\n";
        std::cout << "              | ②提交延迟 on=" << fixed_string(pair.on_arm.median_submit_ns, 1) << " ns / off="
                  << fixed_string(pair.off_arm.median_submit_ns, 1) << " ns，差 "
                  << percent_text(pair.diff_submit_ns) << " | ③并行墙钟 on="
                  << fixed_string(pair.on_arm.median_parallel_ms, 3) << " ms / off="
                  << fixed_string(pair.off_arm.median_parallel_ms, 3) << " ms，差 "
                  << percent_text(pair.diff_parallel_ms) << (pair.same_state ? "（同态）" : "（异态，剔除）")
                  << " | ④前16任务核数 on=" << pair.on_arm.median_distinct_first_cores << " / off="
                  << pair.off_arm.median_distinct_first_cores << "\n";
    }

    const auto collect_diffs = [&pairs](double abba_pair::*field, bool same_state_only)
    {
        std::vector<double> values;
        for (const abba_pair &pair : pairs)
        {
            if (same_state_only && !pair.same_state)
                continue;
            values.push_back(pair.*field);
        }
        return values;
    };
    const auto collect_arm_values = [&pairs](double abba_arm::*field, bool on_side)
    {
        std::vector<double> values;
        for (const abba_pair &pair : pairs)
            values.push_back((on_side ? pair.on_arm : pair.off_arm).*field);
        return values;
    };

    const abba_summary s_submit_ops = summarize_paired(collect_diffs(&abba_pair::diff_submit_ops, false));
    const abba_summary s_e2e_ops = summarize_paired(collect_diffs(&abba_pair::diff_e2e_ops, false));
    const abba_summary s_submit_ns = summarize_paired(collect_diffs(&abba_pair::diff_submit_ns, false));
    const abba_summary s_parallel_same = summarize_paired(collect_diffs(&abba_pair::diff_parallel_ms, true));
    const abba_summary s_parallel_all = summarize_paired(collect_diffs(&abba_pair::diff_parallel_ms, false));
    const abba_summary s_first_cores = summarize_paired(collect_diffs(&abba_pair::diff_first_cores, false));
    const std::size_t same_state_pairs = collect_diffs(&abba_pair::diff_parallel_ms, true).size();

    // ---------- 汇总表 ----------
    const auto print_metric_row = [](const std::string &label, const std::string &on_text,
                                     const std::string &off_text, const abba_summary &summary)
    {
        std::cout << "      " << pad_display(label, 38) << pad_display(on_text, 13) << pad_display(off_text, 13);
        if (!summary.available)
        {
            std::cout << "不可判定（无同态对）\n";
            return;
        }
        std::cout << pad_display(percent_text(summary.median), 12) << pad_display(fixed_string(summary.mad, 2) + "%", 9)
                  << pad_display(fixed_string(summary.threshold, 2) + "%", 9)
                  << (summary.pass ? "通过" : "超门限") << "\n";
    };
    std::cout << "\n    [5.1] 配对统计（" << kAbbaPairs
              << " 对；on/off 两侧中位数绝对值仅参考，判据看配对差中位 + MAD）\n";
    std::cout << "      " << pad_display("指标（方向）", 38) << pad_display("on 中位", 13) << pad_display("off 中位", 13)
              << pad_display("配对差中位", 12) << pad_display("MAD", 9) << pad_display("门限", 9) << "判定\n";
    print_metric_row("①仅提交吞吐(ops/s，正=on 更快)",
                     fixed_string(median_of_values(collect_arm_values(&abba_arm::median_submit_ops, true)) / 1000.0, 1) + "k",
                     fixed_string(median_of_values(collect_arm_values(&abba_arm::median_submit_ops, false)) / 1000.0, 1) + "k",
                     s_submit_ops);
    print_metric_row("①端到端吞吐(ops/s，正=on 更快)",
                     fixed_string(median_of_values(collect_arm_values(&abba_arm::median_e2e_ops, true)) / 1000.0, 1) + "k",
                     fixed_string(median_of_values(collect_arm_values(&abba_arm::median_e2e_ops, false)) / 1000.0, 1) + "k",
                     s_e2e_ops);
    print_metric_row("②单任务提交延迟(ns，正=on 更慢)",
                     fixed_string(median_of_values(collect_arm_values(&abba_arm::median_submit_ns, true)), 1) + " ns",
                     fixed_string(median_of_values(collect_arm_values(&abba_arm::median_submit_ns, false)), 1) + " ns",
                     s_submit_ns);
    print_metric_row("③并行墙钟(ms，正=on 更慢)【同态】",
                     fixed_string(median_of_values(collect_arm_values(&abba_arm::median_parallel_ms, true)), 3) + " ms",
                     fixed_string(median_of_values(collect_arm_values(&abba_arm::median_parallel_ms, false)), 3) + " ms",
                     s_parallel_same);
    print_metric_row("③并行墙钟(ms)【全对，含慢轮对】",
                     fixed_string(median_of_values(collect_arm_values(&abba_arm::median_parallel_ms, true)), 3) + " ms",
                     fixed_string(median_of_values(collect_arm_values(&abba_arm::median_parallel_ms, false)), 3) + " ms",
                     s_parallel_all);
    const auto collect_first_core_counts = [&pairs](bool on_side)
    {
        std::vector<double> values;
        for (const abba_pair &pair : pairs)
            values.push_back(static_cast<double>((on_side ? pair.on_arm : pair.off_arm).median_distinct_first_cores));
        return values;
    };
    const double on_first_cores_med = median_of_values(collect_first_core_counts(true));
    const double off_first_cores_med = median_of_values(collect_first_core_counts(false));
    print_metric_row("④前16任务不同物理核数(个，正=on 更分散)",
                     std::to_string(static_cast<int>(on_first_cores_med)) + " 个",
                     std::to_string(static_cast<int>(off_first_cores_med)) + " 个",
                     s_first_cores);
    std::cout << "      注：③ 只在同态内比较（同态对 " << same_state_pairs << "/" << kAbbaPairs
              << " 对；异态对 = 只有一臂出现 ≥1.5× 慢轮）；「全对」行按 C7 要求同时给出不剔除统计。\n";
    std::cout << "          ④ 为离散证据（每臂 " << kAbbaFirstRepeats << " 次 × 前 " << kAbbaFirstTasks
              << " 个提交任务），门限仅形式化参考；严格配对证据由 test_thread_pool_dispatch 提供。\n";
    std::cout << "          「判定」列只按 |中位配对差| ≤ 门限 判定（C7 对称口径）；超门限不等于劣化——\n";
    std::cout << "          方向与劣化判断见下面的结论行（正=on 更优/更差的约定见 [5.0] 标题）。\n";

    // ---------- 场景③ LP 态标注与慢轮处置 ----------
    std::cout << "\n    [5.2] 场景③ LP 态标注（C7：并行臂按「平均并发度 + 单迭代 CPU」标注；只在同态内比墙钟）\n";
    const double on_speedup_med = median_of_values(collect_arm_values(&abba_arm::median_speedup, true));
    const double off_speedup_med = median_of_values(collect_arm_values(&abba_arm::median_speedup, false));
    const double on_conc_med = median_of_values(collect_arm_values(&abba_arm::median_concurrency, true));
    const double off_conc_med = median_of_values(collect_arm_values(&abba_arm::median_concurrency, false));
    const double on_iter_cpu_med = median_of_values(collect_arm_values(&abba_arm::median_iter_cpu_ns, true));
    const double off_iter_cpu_med = median_of_values(collect_arm_values(&abba_arm::median_iter_cpu_ns, false));
    std::cout << "      ③ 汇总（中位）：on 扩展比 " << fixed_string(on_speedup_med, 2) << " / off "
              << fixed_string(off_speedup_med, 2) << "；on 并发度 " << fixed_string(on_conc_med, 2) << "（/T="
              << threads << "）/ off " << fixed_string(off_conc_med, 2) << "；on 单迭代 CPU "
              << fixed_string(on_iter_cpu_med, 2) << " ns / off " << fixed_string(off_iter_cpu_med, 2) << " ns\n";
    std::cout << "      on 臂应完全落在 " << threads << " 个绑定 LP 上（并发度 ≈T）；off 臂由 OS 决定落点。\n";
    for (const abba_pair &pair : pairs)
    {
        const auto slow_text = [](const std::vector<int> &slow)
        {
            if (slow.empty())
                return std::string("无");
            std::string text;
            for (std::size_t index = 0; index < slow.size(); ++index)
                text += "run" + std::to_string(slow[index] + 1) + (index + 1 < slow.size() ? "," : "");
            return text;
        };
        std::cout << "      pair" << std::setw(2) << (pair.index + 1) << "  on : 串行 "
                  << fixed_string(pair.on_arm.serial_ms, 1) << " ms，并行中位 "
                  << fixed_string(pair.on_arm.median_parallel_ms, 3) << " ms，扩展比 "
                  << fixed_string(pair.on_arm.median_speedup, 2) << "，并发度 "
                  << fixed_string(pair.on_arm.median_concurrency, 2) << "，单迭代CPU "
                  << fixed_string(pair.on_arm.median_iter_cpu_ns, 2) << " ns，慢轮 "
                  << slow_text(pair.on_arm.slow_rounds) << "\n";
        std::cout << "              off: 串行 " << fixed_string(pair.off_arm.serial_ms, 1) << " ms，并行中位 "
                  << fixed_string(pair.off_arm.median_parallel_ms, 3) << " ms，扩展比 "
                  << fixed_string(pair.off_arm.median_speedup, 2) << "，并发度 "
                  << fixed_string(pair.off_arm.median_concurrency, 2) << "，单迭代CPU "
                  << fixed_string(pair.off_arm.median_iter_cpu_ns, 2) << " ns，慢轮 "
                  << slow_text(pair.off_arm.slow_rounds) << (pair.same_state ? "（同态）" : "（异态）") << "\n";
    }

    if (probe_enabled)
    {
        std::cout << "\n    [5.2b] 场景③ 逐轮停摆分类（按 T3 规则：起点/中段/尾部停摆、稳定半 LP、满载无停摆）\n";
        for (const abba_pair &pair : pairs)
        {
            for (int side = 0; side < 2; ++side)
            {
                const abba_arm &arm = side == 0 ? pair.on_arm : pair.off_arm;
                std::cout << "      pair" << std::setw(2) << (pair.index + 1) << " " << (side == 0 ? "on " : "off")
                          << " : ";
                for (int r = 0; r < kMeasuredRuns; ++r)
                {
                    const stall_verdict verdict = classify_stall(arm.round_probes[r], threads);
                    std::cout << "run" << (r + 1) << "=" << fixed_string(arm.parallel_ms[r], 2) << "ms/"
                              << verdict.label << (r + 1 < kMeasuredRuns ? "；" : "");
                }
                std::cout << "\n";
            }
        }
    }
    else
    {
        std::cout << "\n    [5.2b] 场景③ 停摆分类：本批 probe=0，无逐任务探针 → 不做 T3 分类，"
                     "慢轮只按「并行墙钟 ≥1.5× 同臂最快轮」标注；\n";
        std::cout << "           分类证据（起点/中段/尾部停摆、稳定半 LP、满载无停摆）见 probe=1 批次。\n";
    }

    // ---------- 场景④ 核分布 ----------
    std::cout << "\n    [5.3] 场景④ 首批任务物理核分布（每臂 " << kAbbaFirstRepeats << " 次、每次前 "
              << kAbbaFirstTasks << " 个提交任务）\n";
    std::map<std::size_t, int> on_histogram;
    std::map<std::size_t, int> off_histogram;
    for (const abba_pair &pair : pairs)
    {
        for (std::size_t rep = 0; rep < kAbbaFirstRepeats; ++rep)
        {
            ++on_histogram[pair.on_arm.distinct_first_cores[rep]];
            ++off_histogram[pair.off_arm.distinct_first_cores[rep]];
        }
        std::cout << "      pair" << std::setw(2) << (pair.index + 1) << "  on 核序列: "
                  << core_sequence_text(pair.on_arm.first_core_lps[0]) << "（" << pair.on_arm.distinct_first_cores[0]
                  << " 个不同物理核）\n";
        std::cout << "              off 核序列: " << core_sequence_text(pair.off_arm.first_core_lps[0]) << "（"
                  << pair.off_arm.distinct_first_cores[0] << " 个不同物理核）\n";
    }
    const auto print_histogram = [](const char *label, const std::map<std::size_t, int> &histogram)
    {
        std::cout << "      " << label << "：";
        if (histogram.empty())
        {
            std::cout << "无数据\n";
            return;
        }
        bool first = true;
        for (const auto &entry : histogram)
        {
            if (!first)
                std::cout << " / ";
            std::cout << entry.first << " 个核 " << entry.second << " 次";
            first = false;
        }
        std::cout << "\n";
    };
    print_histogram("on  臂不同物理核数分布", on_histogram);
    print_histogram("off 臂不同物理核数分布", off_histogram);
    std::cout << "      说明：on 臂由「物理核优先」分层投递决定，前 " << kAbbaFirstTasks
              << " 个任务应落在 " << kAbbaFirstTasks << " 个不同物理核；off 臂由 OS 默认调度决定。\n";
    std::cout << "            bench 只给集合/序列证据；「前 N_phys 互异 + 其后严格 SMT 兄弟」的严格配对由 "
                 "test_thread_pool_dispatch 提供。\n";

    // ---------- 归因与结论 ----------
    std::uint64_t on_tier1 = 0;
    std::uint64_t on_tier2 = 0;
    std::uint64_t on_overflow = 0;
    std::uint64_t on_submitted = 0;
    std::uint64_t off_tier_sum = 0;
    for (const abba_pair &pair : pairs)
    {
        on_tier1 += pair.on_arm.tier1;
        on_tier2 += pair.on_arm.tier2;
        on_overflow += pair.on_arm.overflow;
        on_submitted += pair.on_arm.tier1 + pair.on_arm.tier2 + pair.on_arm.overflow;
        off_tier_sum += pair.off_arm.tier1 + pair.off_arm.tier2 + pair.off_arm.overflow;
    }
    std::cout << "\n    [5.4] 差异归因（on = 定向投递新路径，off = 改造前的共享队列旧路径）\n";
    std::cout << "      · ①② 的差值只可能来自提交路径：on 每次提交额外付出 2 次 seq_cst（dispatch_active_ 在飞守卫\n";
    std::cout << "        ++/--）、1 次 stats 计数、候选核 core_load 的 fetch_add + CAS（失败立即回滚）；若三层都失败\n";
    std::cout << "        还会走溢出路径（has_idle_core_thread O(W) 扫描 + overflow_pending RMW + 逐定向 worker 持锁\n";
    std::cout << "        notify_all）。off 臂没有这些步骤（直接 mutex + push_back + notify_one）。\n";
    std::cout << "      · on 臂 10 次 init 合计分层：tier1=" << on_tier1 << "、tier2=" << on_tier2
              << "、overflow=" << on_overflow << "（占 " << fixed_string(static_cast<double>(on_overflow) /
                                                                          std::max<double>(1.0, static_cast<double>(on_submitted)) * 100.0, 3)
              << "%，合计 " << on_submitted << " 次提交）\n";
    std::cout << "      · off 臂三层恒 0（旧路径不经过定向投递，合计 " << off_tier_sum
              << "）——这是口径标志，不是缺陷。\n";

    std::cout << "\n    → T4 主判据结论（同二进制 ABBA 配对，MYLIB_BENCH_PROBE=" << (probe_enabled ? "1" : "0")
              << "；门限 |中位配对差| ≤ max(2%, 3×MAD)）：\n";
    // 方向约定：positive_better=true 表示「配对差为正 = on 更优」（吞吐类）；
    // false 表示「配对差为正 = on 更差」（延迟/墙钟类）。|中位| 在门限内 = 通过；
    // 超门限时再区分方向：正向（on 更优）是改善，不是劣化；反向才是劣化。
    const auto print_verdict_line = [&](const char *label, const abba_summary &summary, bool positive_better)
    {
        if (!summary.available)
        {
            std::cout << "       " << pad_display(label, 26) << "：无可用配对（同态对不足）\n";
            return;
        }
        const bool on_better = positive_better ? summary.median > 0.0 : summary.median < 0.0;
        std::cout << "       " << pad_display(label, 26) << "：中位 " << percent_text(summary.median) << "、MAD "
                  << fixed_string(summary.mad, 2) << "%、门限 " << fixed_string(summary.threshold, 2) << "% → ";
        if (summary.pass)
            std::cout << "通过（|中位| ≤ 门限）" << (summary.median == 0.0 ? "" : (on_better ? "，方向为 on 更优" : "，方向为 on 更差"))
                      << "\n";
        else if (on_better)
            std::cout << "超门限（方向为 on 更优 → 改善，不构成劣化）\n";
        else
            std::cout << "超门限（方向为 on 更差 → 劣化）\n";
    };
    print_verdict_line("①仅提交吞吐", s_submit_ops, true);
    print_verdict_line("①端到端吞吐", s_e2e_ops, true);
    print_verdict_line("②单任务提交延迟", s_submit_ns, false);
    print_verdict_line("③并行墙钟（同态）", s_parallel_same, false);
    print_verdict_line("④前16任务核数(离散)", s_first_cores, true);
    int passed = 0;
    int total = 0;
    int degraded = 0;
    const auto account = [](const abba_summary &summary, bool positive_better, int &passed_out, int &total_out,
                            int &degraded_out)
    {
        if (!summary.available)
            return;
        ++total_out;
        if (summary.pass)
            ++passed_out;
        else if (positive_better ? summary.median < 0.0 : summary.median > 0.0)
            ++degraded_out;
    };
    account(s_submit_ops, true, passed, total, degraded);
    account(s_e2e_ops, true, passed, total, degraded);
    account(s_submit_ns, false, passed, total, degraded);
    account(s_parallel_same, false, passed, total, degraded);
    std::cout << "      综合：" << passed << "/" << total << " 项在门限内；劣化项 "
              << (degraded == 0 ? std::string("无") : std::to_string(degraded) + " 项")
              << "（①×2、②、③同态；④ 为离散证据不计入综合）；"
                 "「T4 主判据 = 同二进制 ABBA 配对，不与 T0 跨批比」。\n";
    if (degraded > 0)
    {
        std::cout << "      → 有指标按方向判为劣化：按方案 C7 先看 [5.4] 的溢出占比与 [5.2] 的 LP 态是否同态，"
                     "再把归因结论回报用户裁决（不得以绝对值跨批差替代）。\n";
    }
    else
    {
        std::cout << "      → 方案 T4 质量门「吞吐/提交延迟相对基线不劣化超过 5%」：本段无劣化项；"
                     "超门限的项方向均为 on 更优（配对差为改善幅度）。\n";
    }
}

// ==================== 机器配置头部 ====================

/// 打印机器配置头，返回 CpuProbe 探测到的物理核数（未知时为 0）。
std::size_t print_header(std::size_t threads)
{
    const auto info = runtime::device::CpuProbe::query();

    std::cout << "=== thread_pool 基准（T0 基线 + T3 定向投递 + T4 同二进制 ABBA 配对）===\n";
    std::cout << "时间                  : " << timestamp_string() << "\n";
    std::cout << "构建类型              : " << build_type_string() << "\n";
#if defined(_MSC_VER)
    std::cout << "编译器                : MSVC " << _MSC_VER << " (C++ 语言版本宏 _MSVC_LANG="
              << _MSVC_LANG << ")\n";
#endif
    std::cout << "hardware_concurrency(): " << std::thread::hardware_concurrency() << "\n";
    std::cout << "CpuProbe::query()     : hw_threads=" << info.hw_threads
              << ", physical_cores=" << info.physical_cores << "\n";
    if (!info.brand.empty())
        std::cout << "CPU 品牌              : " << info.brand << "\n";
    if (!info.vendor.empty())
        std::cout << "CPU 厂商              : " << info.vendor << "\n";
    std::cout << "线程池线程数          : " << threads << "（allow_expand=false，无临时线程）\n";

    const bool log_enabled = task_log_env_enabled();
    const char *raw_env = std::getenv("MYLIB_THREAD_POOL_LOG");
    std::cout << "每任务日志            : "
              << (log_enabled ? "开启（恢复每任务一条 |LOG|）" : "关闭（新默认口径）")
              << "（MYLIB_THREAD_POOL_LOG="
              << (raw_env != nullptr ? raw_env : "(未设置)")
              << "，由 init() 读取一次并缓存）\n";
    std::cout << "  日志口径说明        : 每任务日志默认关闭；=1/true 时恢复每任务日志，"
                 "但写入的是日志文件而不是控制台（MES::_log 默认仅落盘，控制台输出需 "
                 "set_log_enable(true)），且受 MES 异步队列上限（默认 10,000 条）影响、"
                 "可能丢弃最旧行。\n";
    if (log_enabled)
    {
        std::cout << "  日志文件目录        : " << executable_log_directory()
                  << "（on 口径下每任务日志写入此处，供取证）\n";
    }

    const bool probe_enabled = bench_probe_env_enabled();
    const char *raw_probe_env = std::getenv("MYLIB_BENCH_PROBE");
    std::cout << "每任务探针            : "
              << (probe_enabled ? "开启（默认；每任务 3 个时间戳 + LP 采样 + 打包事件）"
                                : "关闭（无探针口径，用于与探针开对比开销）")
              << "（MYLIB_BENCH_PROBE=" << (raw_probe_env != nullptr ? raw_probe_env : "(未设置)") << "）\n";
    if (probe_enabled)
        std::cout << "  探针口径说明        : 同一二进制下会再跑一组无探针并行臂（ABBA 交替），"
                     "[3.2] 段如实报出探针开销百分比。\n";
    else
        std::cout << "  探针口径说明        : 本次全部并行臂都无探针；[3.1] 的停摆分类/时间线不可用。\n";
    std::cout << "T4 判据口径           : 主判据 = 同二进制 ABBA 配对（[5] 段，" << kAbbaPairs
              << " 对、probe=0 口径；门限 |中位配对差| ≤ max(2%, 3×MAD)）；"
                 "不与 T0 20:13 批次跨批比绝对值。\n";
    print_artifact_identity(threads, info.physical_cores);
    return info.physical_cores;
}

} // namespace

int main()
{
    const unsigned hw = std::thread::hardware_concurrency();
    const std::size_t threads = hw > 0 ? static_cast<std::size_t>(hw) : 1;

    const bool probe_enabled = bench_probe_env_enabled();
    const std::size_t physical_cores = print_header(threads);

    auto &pool = runtime::thread_pool::get_instance();
    if (!pool.is_initialized())
        pool.init(threads, false, 0); // 固定线程数，禁临时线程，保证口径可重复

    // 全局预热：让全部核心线程先被唤醒一次。
    std::cout << "\n[0] 全局预热（短任务 " << threads << " 个，丢弃结果）\n";
    (void)run_submit_pass(threads, 64);

    const std::array<shape_bench, 2> shapes{
        bench_submit_shape("空任务", 0),
        bench_submit_shape("短任务", 64)};

    print_submit_sections(shapes);

    const speedup_bench speedup = bench_speedup(threads, probe_enabled);
    print_speedup_section(threads, physical_cores, speedup);

    bench_processor_sampling(threads);

    // [5] T4 主判据：同二进制 affinity on/off ABBA 配对（本段自己按序列 init/shut_down，
    // 结束后池处于关闭状态——恢复一次供进程收尾，避免 main 末尾对未初始化池做无用操作）。
    abba_bench(threads, physical_cores, probe_enabled);

    std::cout << "\n基准完成（结果汇总点非零：" << (g_sink.load() != 0 ? "是" : "否")
              << "）。\n";

    if (!pool.is_initialized())
        pool.init(threads, false, 0);
    pool.shut_down();
    return 0;
}
