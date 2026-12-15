// intraop_scheduler.cpp - 「负载/规模感知的算子内并行宽度决策器」实现（T4c）
//
// 设计说明见头文件 intraop_scheduler.h；本文件只放实现（滑窗、决策、采样、统计）。
//
// 为什么放在 .cpp 而不是头文件：
//   · 需要 `runtime/thread_pool.hpp`（`runtime::get_pool()` / `in_pool_task()`），不能把
//     runtime 头拉进算子公共头（T4b 的 `intraop_parallel.cpp` 同款理由）；
//   · 滑窗与统计必须是**进程级唯一实例**（静态库多目标链接时头文件 inline 变量会分裂），
//     故实例放 .cpp 的函数局部静态。
//
// 与旧实现（`AI::network::core::bitmap_manager`）的关系：只借鉴「滑窗均值削减 / 瞬时恢复」
// 这一构造，**不含任何其代码、头文件、符号**。旧模块与 `runtime_scheduler` 的
// `set_bitmap()` 路径一行未动。

#include "AI/neural_network/core/intraop_scheduler.h"

#include "AI/neural_network/core/intraop_parallel.h"

#include "runtime/thread_pool.hpp"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <string>

namespace AI::neural_network::core {
namespace {

// ==============================================================================
// 常量（手册 docs/开发手册/ai/neural_network/core/intraop_scheduler.md 逐条写明）
// ==============================================================================

constexpr size_t kKindCount = static_cast<size_t>(intraop_op_kind::kinds);
constexpr size_t kRejectCount = static_cast<size_t>(intraop_reject::kinds);

/// 滑窗长度：三类算子各自一份「单位工作量耗时」滑窗 + 一份「派发/收割开销」滑窗
/// + 一份「负载」滑窗。8 次采样 ≈ 单帧内同类算子出现 1~3 次的规模，取 8 既能压住
/// 单次抖动（一次被抢占的样本），又能在 2~3 帧内跟上形状变化；比旧实现固定 5 次
/// 略长，因为本模块的样本含「耗时」而不仅是「计数」，方差更大。
constexpr size_t kWindowSize = 8;

/// 安全系数：预计节省必须超过实测「派发 + 收割开销」的这个倍数才并行。
/// 1.8 的来历：开销本身是滑窗均值（有 ±20% 抖动），块间还有均分余数/缓存冷热不平衡，
/// 实测单块收益低于理想 1/P；1.8 让「小幅正收益」也让位给「稳定不退步」。
constexpr double kSafetyFactor = 1.8;

/// 每块最少工作量（纳秒）：grain 依据。块内工作 ≫ 派发/收割开销才有意义；
/// 150µs ≈ 实测开销（空闲池 ~8~20µs，负载下 30µs+）的 5~10 倍。
constexpr double kMinBlockWorkNs = 150000.0;

/// 冷启动单位工作量耗时（ns）：滑窗还没有样本时的兜底（一旦有样本即失效）。
///   conv2d  ：每 MAC（im2col + gemm，fp32 AVX2 实测 0.2~0.6ns/MAC）
///   pooling ：每「输出元素 × 核面积」（窗口扫描，0.2~0.5ns）
///   concat  ：每输出元素（memcpy，~0.1~0.2ns/element）
constexpr double kDefaultUnitCostNs[kKindCount] = {0.50, 0.50, 0.20};

/// 冷启动每次并行的派发 + 收割开销（ns）；滑窗有样本后以实测为准。
constexpr double kDefaultOverheadNs = 20000.0;

/// 实测加速比下限（**结果学习**，2026-11-03 实测标定）：`单线程预计耗时 / 实测并行墙钟`
/// 的滑窗均值低于它 ⇒ 判 not_worthwhile、整节点走单线程。1.25 的来历（同进程成对档，
/// 见手册「测试与验证结论」表）：
///   · @160 / @320（official yolov8n）：4~8 线程切块实测加速比 ≈ 0.8~1.0 —— 并行
///     **反而更慢**（小块的缓存/带宽争用 + 派发临界路径），必须关掉；
///   · @640：实测加速比刚过 1.2（帧级净省 4%），门槛取 1.3 会把它一起关掉（回退到
///     0.995），取 1.1/1.2 又会让 @160 漏进一部分「不赚还亏」的调用（1.002）；
///   · @96 合成图：加速比 3~8×，任何门槛都拦不住（0.559，优于 T4b 对照 0.565）。
/// 取 1.25 是三档的折中点：@160 ≤1.0、@640 保住 0.96 一带、合成档收益不变。
/// 没有这条闸门时只靠「规模 + 开销」估计会高估收益（估计用的单位成本若来自并行路径
/// 会被并发争用污染 ⇒ 永远判「赚」），@160 因此净退步 14.5%（见手册验证结论）。
constexpr double kMinSpeedup = 1.25;

/// 样本合法区间（防抢占/调度停顿污染滑窗）
constexpr double kMaxUnitCostNs = 1.0e6;
constexpr double kMaxOverheadNs = 1.0e7;

inline long long now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// ==============================================================================
// 调参旋钮（实验/标定专用；缺省 = 上面三个常量，产品语义只认缺省）
//
// MYLIB_INTRAOP_TUNE="safety=1.8;minblock_us=150;overhead_us=20"
//   · 只在**进程首次取设置**时读一次并缓存；不设即用常量；
//   · 只影响决策器内部阈值，不改任何算子语义/切分方式/块执行器行为；
//   · 手册「标定实验」一节写明用法，质量轮可用它复算同一组数字。
// ==============================================================================
struct tuning_values {
    double safety_factor = kSafetyFactor;
    double min_block_work_ns = kMinBlockWorkNs;
    double default_overhead_ns = kDefaultOverheadNs;
    double min_speedup = kMinSpeedup;
};

double parse_us_to_ns(const char* s, double fallback) {
    if (s == nullptr || *s == '\0') return fallback;
    char* end = nullptr;
    const double v = std::strtod(s, &end);
    if (end == s || !(v > 0.0)) return fallback;
    return v * 1000.0;
}

double parse_ratio(const char* s, double fallback) {
    if (s == nullptr || *s == '\0') return fallback;
    char* end = nullptr;
    const double v = std::strtod(s, &end);
    if (end == s || !(v > 0.0)) return fallback;
    return v;
}

tuning_values make_tuning() {
    tuning_values t;
    const char* env = std::getenv("MYLIB_INTRAOP_TUNE");
    if (env == nullptr || *env == '\0') return t;

    const std::string text(env);
    size_t pos = 0;
    while (pos < text.size()) {
        size_t sep = text.find_first_of(";,");
        if (sep == std::string::npos) sep = text.size();
        const std::string item = text.substr(pos, sep - pos);
        pos = sep + 1;
        const size_t eq = item.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = item.substr(0, eq);
        const std::string val = item.substr(eq + 1);
        if (key == "safety") {
            t.safety_factor = parse_ratio(val.c_str(), t.safety_factor);
        } else if (key == "minblock_us") {
            const double ns = parse_us_to_ns(val.c_str(), t.min_block_work_ns / 1000.0);
            if (ns > 0.0) t.min_block_work_ns = ns;
        } else if (key == "overhead_us") {
            const double ns = parse_us_to_ns(val.c_str(), t.default_overhead_ns / 1000.0);
            if (ns > 0.0) t.default_overhead_ns = ns;
        } else if (key == "minspeedup") {
            t.min_speedup = parse_ratio(val.c_str(), t.min_speedup);
        }
    }
    return t;
}

const tuning_values& tuning() {
    static const tuning_values t = make_tuning();
    return t;
}

// ==============================================================================
// 定长滑窗（无动态分配；均值 = 有效样本算术平均）
// ==============================================================================
struct sample_window {
    double v[kWindowSize] = {};
    size_t count = 0;
    size_t next = 0;

    void push(double x) {
        v[next] = x;
        next = (next + 1) % kWindowSize;
        if (count < kWindowSize) ++count;
    }
    bool empty() const { return count == 0; }
    double mean() const {
        if (count == 0) return 0.0;
        double sum = 0.0;
        for (size_t i = 0; i < count; ++i) sum += v[i];
        return sum / static_cast<double>(count);
    }
    void reset() {
        count = 0;
        next = 0;
        for (size_t i = 0; i < kWindowSize; ++i) v[i] = 0.0;
    }
};

// ==============================================================================
// 进程级状态（单实例；决策/采样加锁，锁的持有区间只有算术，不含任何等待）
// ==============================================================================
struct sched_state {
    std::mutex m;
    sample_window unit_cost[kKindCount];   ///< ns / 单位工作量（按算子种类）
    uint64_t unit_samples = 0;
    sample_window overhead;                ///< ns / 次并行调用（派发 + 收割）
    uint64_t overhead_samples = 0;
    sample_window load;                    ///< 负载瞬时样本
    uint64_t load_samples = 0;
    sample_window speedup[kKindCount];     ///< 实测加速比（单线程预计 / 并行墙钟）
    uint64_t speedup_samples = 0;
    uint64_t speedup_attempts[kKindCount] = {};  ///< 每类算子的并行尝试次数（冷启动判据）
    uint64_t closed_probe[kKindCount] = {};      ///< 关闭态连续决策计数（到期再探索一次）

    // 计数
    uint64_t decisions = 0;
    uint64_t parallel_calls = 0;
    uint64_t rejected_calls = 0;
    uint64_t rejected_degraded = 0;
    uint64_t reject_reason[kRejectCount] = {};
    /// A3 归属辨清（纯观测）：[原因][算子种类] 矩阵与按种类的决策计数。
    /// 与 `reject_reason` / `decisions` **同源同点**累加（见 note_locked 与
    /// run_intraop_decided 的退化分支）⇒ 行和恒等于原因总数，可直接自证无漏记。
    uint64_t reject_reason_by_kind[kRejectCount][kKindCount] = {};
    uint64_t decisions_by_kind[kKindCount] = {};
    uint64_t peak_blocks = 0;
    uint64_t peak_width_budget = 0;

    // 最近一次决策
    intraop_reject last_reject = intraop_reject::hint_off;
    long long last_work_units = 0;
    int last_blocks = 1;
    double last_serial_ns = 0.0;
    double last_save_ns = 0.0;
    double last_overhead_ns = 0.0;

    // ── T2 扩围：超订防线的运行期判据 ──
    /// load_effective 的**独立**滑窗（T1 曾因结构体无此字段而声明「不可得」，此处补齐）。
    /// 刻意与 `load` 窗分开：`load` 窗是「瞬时负载」样本，load_mean 的语义不得改动
    /// （T1 质量轮已把 load_mean 的滑窗尾值口径写进手册与 demo 注释）。
    /// 只收「③ 负载段真的执行过」的决策（load_measured），早期拒绝档不压样本——
    /// 否则 load_saturated 之前的 hint_off/grain 档会结构性灌 0，把均值拉成无意义值。
    sample_window load_effective;
    uint64_t load_effective_samples = 0;
    double peak_load_effective = 0.0;
    /// 在飞块数峰值：C6 的真判据（≤ 池线程数）。由 reserve/release 两侧共同维护。
    uint64_t peak_inflight_blocks = 0;
    /// 按在途上下文的负载峰值与样本数：bucket = min(在途帧数, 3)。
    /// 0 档 = 无帧上下文（V1 worker / 测试 / 打印线程），1/2/3+ 档 = V2 在途帧数。
    /// 用来回答「负载是否真的随在途帧数上升」——T6 判 C6 的分档依据。
    double peak_load_by_inflight[4] = {};
    uint64_t samples_by_inflight[4] = {};
};

sched_state& state() {
    static sched_state s;
    return s;
}

size_t kind_index(intraop_op_kind kind) {
    const size_t i = static_cast<size_t>(kind);
    return (i < kKindCount) ? i : 0;
}

size_t reject_index(intraop_reject r) {
    const size_t i = static_cast<size_t>(r);
    return (i < kRejectCount) ? i : 0;
}

/// 在飞块数（本决策器派发中、尚未收割的块；线程池的 busy/idle 计数是 private，
/// 故自己记账）。跨线程可见 ⇒ 其它帧的决策能看到「池已经被占了几个块」。
std::atomic<int> g_inflight_blocks{0};

/// T2 扩围：把「预留在飞块」记进 g_inflight_blocks 并刷新峰值（C6 的运行期判据）。
/// 预留点有两处：① `decide_intraop` 判并行成功、返回前（闭合多帧间的决策竞态）；
/// ② `run_intraop_decided` 真正派发前补差额（一般差值为 0）。两处都经本函数记账，
/// 保证 `peak_inflight_blocks` 覆盖「决策已预留、还没派发」的那个时间窗。
void add_inflight_blocks(int n) {
    if (n <= 0) return;
    const int now = g_inflight_blocks.fetch_add(n, std::memory_order_relaxed) + n;
    if (now <= 0) return;
    auto& s = state();
    std::lock_guard<std::mutex> lk(s.m);
    if (static_cast<uint64_t>(now) > s.peak_inflight_blocks) {
        s.peak_inflight_blocks = static_cast<uint64_t>(now);
    }
}

/// **C6 的硬门**：原子地「在 cap 以内」预留最多 want 块，返回实际拿到的块数（可为 0）。
///
/// 为什么光有「决策前预留」还不够（本轮实测踩到）：
///   `decide_intraop` 在 ③ 读 `current_load()`、在 ⑦ 预留 —— 但读负载与预留之间仍有
///   **TOCTOU 窗口**：两个线程可以都读到「池还很空」，各自算出 ≈31 块，然后先后
///   `fetch_add` ⇒ 合计 62 块对 32 线程。序列化「读+预留」也救不了：负载是**决策先验**，
///   而预算是用旧负载算的，两个决策在时间上重叠时必然都以为自己独占。
///   ⇒ 把「够不够」的裁决从**决策前的估值**换成**预留时的原子事实**：在同一个 CAS 循环里
///   「读当前占用 → 算剩余额度 → 只占得下多少就占多少」。这样无论多少线程同时决策，
///   `g_inflight_blocks` 都**不会超过 cap**，`peak_inflight_blocks ≤ cap` 变成结构性保证，
///   而不是「希望估值够准」。
///
/// 拿不到额度（返回 0）时调用方必须退回 blocks=1（真单线程），**不能**硬占。
/// @param want 期望预留的块数（= blocks − 1，不含调用线程自己干的那块）
/// @param cap  在飞块数的硬上限（= 池线程数 − 1：块 0 由调用线程跑，不占池线程）
int reserve_inflight_blocks(int want, int cap) {
    if (want <= 0 || cap <= 0) return 0;
    int cur = g_inflight_blocks.load(std::memory_order_relaxed);
    for (;;) {
        const int room = cap - cur;
        if (room <= 0) return 0;                 // 池已满：本次不给并行额度
        const int grant = (want < room) ? want : room;
        if (g_inflight_blocks.compare_exchange_weak(cur, cur + grant,
                                                    std::memory_order_relaxed)) {
            const int now = cur + grant;
            auto& s = state();
            std::lock_guard<std::mutex> lk(s.m);
            if (static_cast<uint64_t>(now) > s.peak_inflight_blocks) {
                s.peak_inflight_blocks = static_cast<uint64_t>(now);
            }
            return grant;
        }
        // CAS 失败：cur 已被刷新为最新值，重算额度再来
    }
}

/// 回收在飞块（派发结束 / 决策未派发而放弃预留）。与 add/reserve 必须成对。
///
/// **T2 修复轮：下溢保护（P1-1）**。回收量一旦大于实际占用，`g_inflight_blocks` 就会变成
/// 负值，而它有三个下游消费者，每一个都会被负值反向放大：
///   · `current_load()` 直接把它加进返回值 ⇒ 负载信号变成巨额负值（实跑
///     `MYLIB_INTRAOP=0 --graphs synthetic --tiers intraop` 曾得 `load_instant=-10192`）；
///   · `:note_locked` 把 `load_instant` clamp 到 ≥0 后入窗 ⇒ 负载滑窗被系统性拉低；
///   · `reserve_inflight_blocks` 的 `room = cap - cur` ⇒ **硬门失效**（负的 cur 让 room
///     大于 cap，一次能发出比池线程数还多的额度）。
/// 根因是「无预占却无条件回收」（见 run_intraop_decided 的 keep 逻辑）。这里再做一道
/// 记账层防线：CAS 循环保证计数器**永不小于 0**，并在 debug 构建里对真正的失衡
/// （企图回收比当前占用更多的块）**响亮暴露**，而不是静默变成负值。
///
/// 为什么不用无符号类型：`current_load()` 与统计面都按有符号读，且 `add`/`reserve` 的
/// 峰值比较签名一致；改成无符号会把「下溢」变成「巨大正数」，那是更坏的静默错误
/// （硬门会永久拒绝一切并行）。有符号 + 显式下溢断言才是可诊断的形态。
void sub_inflight_blocks(int n) {
    if (n <= 0) return;
    int cur = g_inflight_blocks.load(std::memory_order_relaxed);
    for (;;) {
        const int next = cur - n;
        // ── 下溢保护：宁可少记（夹到 0），绝不让计数器变负 ──
        // 少记只会让观测面短暂偏乐观（可能少算别的帧的占用），而负值会让负载信号与
        // CAS 硬门**同时失效** —— 两者严重性不对等，故这里选「夹到 0」。
        const int clamped = (next < 0) ? 0 : next;
        if (!g_inflight_blocks.compare_exchange_weak(cur, clamped,
                                                     std::memory_order_relaxed)) {
            continue;   // CAS 失败：cur 已刷新，重算再来
        }
        // ── debug 期响亮暴露 ──
        // 配对正确的 `reserve/add` ↔ `sub` 在**任何并发交错下**都不会走到这里：
        // 本线程欠的块在它自己 sub 之前一直算在 cur 里，故 `cur >= n` 恒成立。
        // 真的下溢 ⇒ 记账失衡（无预占却回收 / 跨线程误回收 / reset 与在飞预留交叠）。
        // Release（NDEBUG）下编译掉，只剩上面的钳位。
#ifndef NDEBUG
        assert(next >= 0 && "g_inflight_blocks underflow: sub > occupied "
                            "(预留与回收不成对；见 run_intraop_decided 的 keep 逻辑)");
#endif
        return;
    }
}

/// 帧上下文（线程局部）：由 ParallelInferenceEngine（或测试）在跑节点前注入。
thread_local int t_inflight_frames = 0;
thread_local int t_ready_nodes = 0;

/// T2 扩围：本线程「已在 decide_intraop 里预留、尚未交给 run_intraop_decided」的块数。
///
/// 存在的理由：预留必须发生在 **decide 返回之前**（否则多帧各自决策时彼此看不见，竞态
/// 闭合不了），而 `run_intraop_decided` 只会在 `d.blocks >= 2` 的分支被调用。于是：
///   · 正常的 decide → run 配对：run 入口把这块记回并结清（不重复累加）；
///   · 只 decide 不 run（测试、诊断、以及任何「决策判并行后调用方临时改走单线程」的
///     路径）：下一次 decide 入口把上一笔冲掉。**这是防 `g_inflight_blocks` 永久泄漏的
///     唯一保险**——没有它，一个只调 decide 的循环会把计数器顶到天上，后续所有帧的
///     `current_load()` 被永久抬高、budget 被永久压低（表现为「莫名不再并行」）。
thread_local int t_reserved_blocks = 0;

/// 结清本线程的未消费预留：把块数还给 g_inflight_blocks 并清零标记。
/// @return 本次实际结清的块数（>=0）
int take_pending_reservation() {
    const int n = t_reserved_blocks;
    t_reserved_blocks = 0;
    return n;
}

int current_load() {
    const int frames = (t_inflight_frames > 0) ? t_inflight_frames : 0;
    const int ready = (t_ready_nodes > 0) ? t_ready_nodes : 0;
    const int blocks = g_inflight_blocks.load(std::memory_order_relaxed);
    // 在途帧：第 1 帧自身不算负载（它是「我自己」）；后续帧每个都要占一份并行预算。
    const int other_frames = (frames > 1) ? (frames - 1) : 0;
    return other_frames + ready + blocks;
}

/// 当前池线程数（未初始化 ⇒ 0）
int pool_threads() {
    auto& pool = ::runtime::get_pool();
    if (!pool.is_initialized()) return 0;
    const size_t n = pool.core_threads();
    return (n > 0) ? static_cast<int>(n) : 0;
}

/// 退化上下文（env 关闭 / 池未初始化）：不做收益判定，直接给「名义宽度」，
/// 由块执行器 `run_intraop_blocks` 如实分类（env_off / pool_uninit）。
///
/// **池任务内已不在本函数**（T4d 修复轮，2026-11-05）：池内并行执行不可用本身就是决策
/// 的第一道闸 ⇒ `decide_intraop` ②a 在进入本函数之前就以 blocks=1 拒绝、调用方回原
/// 单线程路径。旧实现（池内也给名义宽度）会让块执行器在池内**单线程内联切块执行**
/// （只有切块开销、没有并行收益），同时绕过负载预算 / grain / 探针与加速比闸门
/// （R13-(1)「宽度由 T4c 决策器统一给出」对池内同样成立）——bench @160 V1 臂
/// −25.8% 吞吐 / +35% p50（2026-11-05 真二进制实测）即此路径。
bool nominal_width_context() {
    if (!intraop_env_enabled()) return true;
    return pool_threads() == 0;
}

// ==============================================================================
// 采样入库
// ==============================================================================
void push_unit_cost_locked(sched_state& s, intraop_op_kind kind, double cost_ns) {
    if (!(cost_ns > 0.0) || !(cost_ns < kMaxUnitCostNs)) return;
    s.unit_cost[kind_index(kind)].push(cost_ns);
    s.unit_samples += 1;
}

double unit_cost_locked(sched_state& s, intraop_op_kind kind) {
    const size_t i = kind_index(kind);
    if (s.unit_cost[i].empty()) return kDefaultUnitCostNs[i];
    return s.unit_cost[i].mean();
}

double overhead_locked(sched_state& s) {
    if (s.overhead.empty()) return tuning().default_overhead_ns;
    return s.overhead.mean();
}

// ==============================================================================
// 记账（决策入库：计数 / 负载样本 / 最近一次决策）
// ==============================================================================
void note_locked(sched_state& s, const intraop_decision& d) {
    s.decisions += 1;
    // A3 归属辨清（纯观测，与 decisions 同点累加）：按算子种类再切一刀，
    // 使「每帧 N 次决策由谁贡献」可被直接读出，而不是靠推理。
    s.decisions_by_kind[kind_index(d.kind)] += 1;
    s.last_reject = d.reject;
    s.last_work_units = d.work_units;
    s.last_blocks = d.blocks;
    s.last_serial_ns = d.serial_ns;
    s.last_save_ns = d.save_ns;
    s.last_overhead_ns = d.overhead_ns;
    s.load.push(static_cast<double>(d.load_instant > 0 ? d.load_instant : 0));
    s.load_samples += 1;

    if (d.parallel()) {
        const uint64_t want = static_cast<uint64_t>(d.blocks);
        if (want > s.peak_blocks) s.peak_blocks = want;
    } else {
        s.rejected_calls += 1;
        s.reject_reason[reject_index(d.reject)] += 1;
        // A3：同一处、同一条件内按算子种类再累加一格（口径与上一行严格同源）
        s.reject_reason_by_kind[reject_index(d.reject)][kind_index(d.kind)] += 1;
    }
    const uint64_t budget = static_cast<uint64_t>(d.width_budget > 0 ? d.width_budget : 1);
    if (budget > s.peak_width_budget) s.peak_width_budget = budget;

    // ── T2 扩围：load_effective 聚合（独立滑窗，绝不与 load 窗混用）──
    // 只收「③ 负载段真的执行过」的决策：hint_off / grain / in_pool_task / env_off /
    // pool_uninit 这些早期拒绝档的 load_effective 结构性为 0（或语义无关），若一并入库会
    // 把均值拉成无意义的偏低值 —— 那正是 T1 质量轮点名「正反都不可用」的陷阱。
    if (d.load_measured) {
        s.load_effective.push(d.load_effective);
        s.load_effective_samples += 1;
        if (d.load_effective > s.peak_load_effective) s.peak_load_effective = d.load_effective;
        // 按在途上下文分档的峰值（bucket = min(在途帧数, 3)；0 档 = 无帧上下文/V1）
        const int bucket = (d.inflight_frames > 3) ? 3 : (d.inflight_frames > 0 ? d.inflight_frames : 0);
        s.samples_by_inflight[bucket] += 1;
        if (d.load_effective > s.peak_load_by_inflight[bucket]) {
            s.peak_load_by_inflight[bucket] = d.load_effective;
        }
    }
}

// ==============================================================================
// 块体计时包装（每块两次 steady_clock 读取；只用于采样，不改块体语义）
// ==============================================================================
struct timed_block_ctx {
    intraop_block_fn fn = nullptr;
    void* user = nullptr;
    std::atomic<long long> max_ns{0};
};

void timed_block_entry(void* raw, int begin, int end) {
    auto& c = *static_cast<timed_block_ctx*>(raw);
    const long long t0 = now_ns();
    c.fn(c.user, begin, end);
    const long long dt = now_ns() - t0;
    long long prev = c.max_ns.load(std::memory_order_relaxed);
    while (dt > prev &&
           !c.max_ns.compare_exchange_weak(prev, dt, std::memory_order_relaxed)) {
    }
}

// 决策 → 块执行器的退化原因映射（调用方只用 report.blocks 判并行与否；原因面供诊断）
intraop_fallback to_fallback(intraop_reject r) {
    switch (r) {
        case intraop_reject::none:           return intraop_fallback::none;
        case intraop_reject::hint_off:       return intraop_fallback::hint_off;
        case intraop_reject::env_off:        return intraop_fallback::env_off;
        case intraop_reject::pool_uninit:    return intraop_fallback::pool_uninit;
        case intraop_reject::in_pool_task:   return intraop_fallback::in_pool_task;
        case intraop_reject::grain:          return intraop_fallback::too_small;
        case intraop_reject::load_saturated: return intraop_fallback::too_small;
        case intraop_reject::not_worthwhile: return intraop_fallback::too_small;
        case intraop_reject::probe:          return intraop_fallback::too_small;
        default:                             return intraop_fallback::too_small;
    }
}

// 块执行器的退化原因 → 决策面的拒绝原因（反向映射，观测用）
intraop_reject to_reject(intraop_fallback f) {
    switch (f) {
        case intraop_fallback::none:          return intraop_reject::none;
        case intraop_fallback::hint_off:      return intraop_reject::hint_off;
        case intraop_fallback::env_off:       return intraop_reject::env_off;
        case intraop_fallback::in_pool_task:  return intraop_reject::in_pool_task;
        case intraop_fallback::pool_uninit:   return intraop_reject::pool_uninit;
        case intraop_fallback::too_small:     return intraop_reject::grain;
        case intraop_fallback::submit_failed: return intraop_reject::not_worthwhile;
        default:                              return intraop_reject::grain;
    }
}

} // namespace

// ==============================================================================
// 公共面
// ==============================================================================

const char* intraop_reject_name(intraop_reject reason) {
    switch (reason) {
        case intraop_reject::none:           return "none";
        case intraop_reject::hint_off:       return "hint_off";
        case intraop_reject::env_off:        return "env_off";
        case intraop_reject::pool_uninit:    return "pool_uninit";
        case intraop_reject::in_pool_task:   return "in_pool_task";
        case intraop_reject::grain:          return "grain";
        case intraop_reject::load_saturated: return "load_saturated";
        case intraop_reject::not_worthwhile: return "not_worthwhile";
        case intraop_reject::probe:          return "probe";
        default:                             return "unknown";
    }
}

// 注意：头文件里结构体 `intraop_sched_tuning` 与同名访问器函数 `intraop_sched_tuning()`
// 共存。函数名一旦在头文件里声明，普通查找里它就遮蔽了同名类型名 ⇒ 这里必须用
// elaborated-type-specifier（`struct intraop_sched_tuning`）取回类型，否则 MSVC 报
// C4430/C2373（把返回类型当成函数）。类型与函数的对外名字都不改（手册 API 表同源）。
const struct intraop_sched_tuning& intraop_sched_tuning() {
    static const struct intraop_sched_tuning t = [] {
        struct intraop_sched_tuning v{};
        v.window_size = kWindowSize;
        v.safety_factor = tuning().safety_factor;
        v.min_block_work_ns = tuning().min_block_work_ns;
        v.default_overhead_ns = tuning().default_overhead_ns;
        v.min_speedup = tuning().min_speedup;
        for (size_t i = 0; i < kKindCount; ++i) {
            v.default_unit_cost_ns[i] = kDefaultUnitCostNs[i];
        }
        return v;
    }();
    return t;
}

void set_frame_context(int inflight_frames, int ready_nodes) {
    t_inflight_frames = (inflight_frames > 0) ? inflight_frames : 0;
    t_ready_nodes = (ready_nodes > 0) ? ready_nodes : 0;
}

int frame_context_inflight() {
    return t_inflight_frames;
}

int frame_context_ready() {
    return t_ready_nodes;
}

intraop_frame_context_scope::intraop_frame_context_scope(int inflight_frames,
                                                         int ready_nodes) noexcept
    : prev_inflight_(t_inflight_frames), prev_ready_(t_ready_nodes) {
    set_frame_context(inflight_frames, ready_nodes);
}

intraop_frame_context_scope::~intraop_frame_context_scope() noexcept {
    t_inflight_frames = prev_inflight_;
    t_ready_nodes = prev_ready_;
}

void feed_work_sample(intraop_op_kind kind, long long work_units, long long elapsed_ns) {
    if (work_units <= 0 || elapsed_ns <= 0) return;
    const double cost = static_cast<double>(elapsed_ns) / static_cast<double>(work_units);
    auto& s = state();
    std::lock_guard<std::mutex> lk(s.m);
    push_unit_cost_locked(s, kind, cost);
}

void feed_overhead_sample(long long elapsed_ns) {
    if (elapsed_ns <= 0) return;
    const double ns = static_cast<double>(elapsed_ns);
    if (!(ns < kMaxOverheadNs)) return;
    auto& s = state();
    std::lock_guard<std::mutex> lk(s.m);
    s.overhead.push(ns);
    s.overhead_samples += 1;
}

void feed_load_sample(int load) {
    auto& s = state();
    std::lock_guard<std::mutex> lk(s.m);
    s.load.push(static_cast<double>(load > 0 ? load : 0));
    s.load_samples += 1;
}

void feed_speedup_sample(intraop_op_kind kind, double speedup) {
    if (!(speedup > 0.0)) return;
    const double clamped = (speedup < 0.1)    ? 0.1
                           : (speedup > 100.0) ? 100.0
                                               : speedup;
    auto& s = state();
    std::lock_guard<std::mutex> lk(s.m);
    s.speedup[kind_index(kind)].push(clamped);
    s.speedup_samples += 1;
}

// ── 单线程成本采样（RAII）：唯一真实的单线程成本来源 ──
intraop_serial_timer::intraop_serial_timer(const intraop_decision& d) noexcept {
    // hint <= 1（V1 / 训练链 / 未声明）⇒ 空操作，连时钟都不读（C1 零开销面）
    if (d.hint > 1 && d.work_units > 0) {
        t0_ = now_ns();
        kind_ = d.kind;
        work_units_ = d.work_units;
    }
}

intraop_serial_timer::~intraop_serial_timer() noexcept {
    if (t0_ <= 0) return;
    const long long dt = now_ns() - t0_;
    if (dt > 0) feed_work_sample(kind_, work_units_, dt);
}

// ==============================================================================
// 决策
// ==============================================================================
intraop_decision decide_intraop(const intraop_work_desc& desc, bool reserve_quota) {
    intraop_decision d;
    d.kind = desc.kind;
    d.work_units = desc.work_units;
    d.total_units = desc.total_units;
    d.hint = desc.hint;

    // ── ⓪ T2：结清本线程上一笔「只 decide 没 run」的预留 ──
    // 必须在读 current_load() **之前**做：否则上一笔幽灵预留会把自己这次的负载读数顶高。
    // 正常的 decide → run_intraop_decided 配对里 run 已经在入口取走了这笔，这里是 0。
    // 存在意义见 t_reserved_blocks 的注释（防 g_inflight_blocks 永久泄漏）。
    sub_inflight_blocks(take_pending_reservation());

    d.load_instant = current_load();

    // ── ① 调用方未声明并行（V1 / 训练链 / num_subtasks 缺省 0）：零开销直接拒绝 ──
    // 算子侧本来就在 hint 判据处跳过了本模块，这里只是防御（不读滑窗、不加锁）。
    if (desc.hint <= 1) {
        d.reject = intraop_reject::hint_off;
        return d;
    }
    if (desc.work_units <= 0 || desc.total_units < 2) {
        d.reject = intraop_reject::grain;
        return d;
    }
    const long long unit_cap = desc.total_units;

    // ── ② 退化上下文 ──
    // ②a 池任务内：**并行执行不可用是决策的第一道闸** ⇒ 直接判「不可并行」blocks=1
    //    （`intraop_reject::in_pool_task` 的文档契约本来就是「宽度判 1」），调用方走
    //    拒绝分支回**原单线程路径**。若给名义宽度，块执行器会在池内单线程内联切块
    //    执行（`intraop_parallel.cpp` 的 in_pool 分支：不提交、不等待，但把块体切成
    //    N 段顺序跑完），只有切块开销、没有并行收益，并且绕过 ③ 负载预算 / ④ grain /
    //    ⑤ 探针与加速比闸门 / ⑥ 收益闸门 —— bench @160 V1 臂（帧走池任务）实测
    //    −25.8% 吞吐 / +35% p50（2026-11-05）。env 关闭时仍归因 env_off（先查 env，
    //    与块执行器「env → 池内 → 池未初始化」的退化判据顺序一致）。
    //    池内绝不「提交 + 等待」的死锁防线仍在块执行器（直接调用者/测试的防线），
    //    本分支只是让这条生产路径不再走到它。
    if (::runtime::in_pool_task() && intraop_env_enabled()) {
        d.blocks = 1;
        d.width_budget = 1;
        d.grain_blocks = 1;
        d.reject = intraop_reject::in_pool_task;
        return d;
    }
    // ②b env 关闭 / 池未初始化：给名义宽度，让块执行器如实分类（不参与收益判定）
    if (nominal_width_context()) {
        int blocks = static_cast<int>(std::min<long long>(desc.hint, unit_cap));
        if (blocks < 2) blocks = 1;
        d.blocks = blocks;
        d.width_budget = blocks;
        d.grain_blocks = blocks;
        d.reject = d.parallel() ? intraop_reject::none : intraop_reject::grain;
        // env/pool/池内的具体原因由执行器回来补记（见 run_intraop_decided）
        return d;
    }

    // ── ③ 负载：削减求稳（窗口均值）/ 恢复求快（瞬时值）──
    auto& s = state();
    double load_mean = 0.0;
    {
        std::lock_guard<std::mutex> lk(s.m);
        load_mean = s.load.empty() ? static_cast<double>(d.load_instant) : s.load.mean();
    }
    d.load_mean = load_mean;
    const bool loading = static_cast<double>(d.load_instant) >= load_mean;
    // 负载高于窗口均值 ⇒ 用均值（平滑，避免抖动式反复调整）；
    // 负载低于均值（正在消退/空闲）⇒ 直接用瞬时值（立刻把宽度还回去）。
    const double load_effective =
        loading ? std::ceil(load_mean) : static_cast<double>(d.load_instant);
    d.load_effective = load_effective;
    d.load_measured = true;

    // ── ③-T2 超订防线：预算按「在途帧数」分摊 ──
    // 原式 `budget = clamp(threads − load_effective, 1, hint)` 缺一个除法：3 帧在飞时
    // 每帧都算出 ≈29~30 的预算（32 线程机上），瞬时并发块 ≈3×29 ≈87 对 32 线程 ⇒
    // 池一饱和，块执行器「提交 + 同步等 tokens[i].get()」的等待时间反噬，正是 C6 要防的
    // 形态。故差额先除在途帧数，再双向 clamp。
    //
    // ★★ max(1, inflight) 是 C1 的**唯一**保命机制，不得省 ★★
    //   inference_engine.cpp:517 给 V1 也声明了 hw 宽度的 intra-op 提示（hint=32>1），
    //   故 V1 的 conv2d/pooling/concat **同样进本函数**；但 V1 worker 是普通
    //   std::thread（inference_engine.cpp:154），**从未注入帧上下文** ⇒
    //   frame_context_inflight() == 0。max(1, 0) == 1 ⇒ 除数退化为 1 ⇒
    //   V1 的 budget 与 T2 之前逐字相同（threads − load_effective，再 clamp）。
    //   省掉它：除以 0（UB）或出现行为漂移，V1 当场破 C1。
    //
    // 口径（★ 口径差 1，此处定死，手册同步）：除数是 frame_context_inflight() 的
    //   **含自己**原值（3 帧在飞 ⇒ 除 3），不是 current_load() 里 other_frames = frames−1
    //   那个「第 1 帧自身不算负载」的口径。理由：
    //     · 除法的语义是「本帧可用的线程份额」= 池线程数 / **共享这个池的帧数**，
    //       自己当然也是共享者之一 ⇒ 分母含自己才不超订（3 帧 ⇒ 每帧 ≈10 块 ⇒ 合计 ≈30 ≤32）；
    //     · 若用 frames−1（3 帧 ⇒ 除 2 ⇒ 每帧 ≈15 块 ⇒ 合计 ≈45 > 32），超订依旧存在，
    //       防线形同虚设——那正是本次扩围要消灭的 87 块形态的等比缩小版。
    //   other_frames 的口径属于 `current_load()`（负载**求和**：我自己不算别人的负载），
    //   两者语义不同、各管一段，不得互相套用。
    const int inflight_frames_raw = frame_context_inflight();
    d.inflight_frames = inflight_frames_raw;
    const int inflight_div = (inflight_frames_raw > 1) ? inflight_frames_raw : 1;

    const int threads = pool_threads();
    // clamp 顺序（T2）：先算差值、再除、再双向 clamp。原式「先 <1→1 再 >hint→hint」在
    // 引入除法后会把「差值为负」的情形算成 1/div 之后再抬回 1 —— 结果虽然仍是 1，
    // 但中间量不可读；显式按「差值 → 除法 → 双向 clamp」写，便于质量轮逐项复算。
    int budget = threads - static_cast<int>(load_effective);
    if (budget < 0) budget = 0;                       // 先夹掉负差值（池被完全占满）
    budget /= inflight_div;                            // 再按在途帧数分摊
    if (budget > desc.hint) budget = desc.hint;        // 再双向 clamp 到 [1, hint]
    if (budget < 1) budget = 1;
    d.width_budget = budget;

    // ── ④ 规模：预计单线程耗时 → 每块最小工作量 → 块数 ──
    double unit_cost = 0.0;
    double overhead = 0.0;
    {
        std::lock_guard<std::mutex> lk(s.m);
        unit_cost = unit_cost_locked(s, desc.kind);
        overhead = overhead_locked(s);
    }
    d.unit_cost_ns = unit_cost;
    d.overhead_ns = overhead;
    d.serial_ns = static_cast<double>(desc.work_units) * unit_cost;

    long long grain_blocks =
        static_cast<long long>(d.serial_ns / tuning().min_block_work_ns);
    if (grain_blocks < 1) grain_blocks = 1;
    if (grain_blocks > unit_cap) grain_blocks = unit_cap;
    d.grain_blocks = static_cast<int>(grain_blocks);

    int blocks = static_cast<int>(std::min<long long>(grain_blocks, unit_cap));
    if (blocks > d.width_budget) blocks = d.width_budget;
    if (blocks > desc.hint) blocks = desc.hint;

    if (blocks < 2) {
        // 区分「负载把预算压到 1」与「工作量本身切不出 2 块」，便于诊断
        d.reject = (d.width_budget < 2) ? intraop_reject::load_saturated
                                        : intraop_reject::grain;
        d.blocks = 1;
        return d;
    }

    // ── ⑤ 单线程探针 + 实测加速比闸门（结果学习）──
    // ⑤a 探针：本算子还没有「真实单线程成本」样本 ⇒ 这一次先走单线程把成本测出来
    //     （1 次/算子/进程，落在预热帧里被丢弃）。没有它就没法算真加速比——并行路径
    //     测出来的单位成本被并发争用污染，用它估单线程会永远判「赚」。
    // ⑤b 加速比闸门：已知加速比均值 < kMinSpeedup ⇒ 判 not_worthwhile、整节点单线程。
    //     **冷启动保护**：前 3 次并行尝试不生效、且跳过第 1 次的样本——进程第一次派块
    //     要唤醒沉睡的池线程（实测可达 ms 级），拿它当加速比会一击把闸门焊死
    //     （2026-11-03 合成档实测：1 个冷样本 ⇒ 0.577 直接掉到 1.079）。
    // ⑤c 再探索：闸门关闭后每 256 次决策放行一次并行尝试，刷新滑窗，防止锁死在旧结论上。
    {
        std::lock_guard<std::mutex> lk(s.m);
        const size_t i = kind_index(desc.kind);
        const bool no_cost = s.unit_cost[i].empty();
        const bool no_sp = s.speedup[i].empty();
        if (no_cost && no_sp) {
            d.save_ns = d.serial_ns * (1.0 - 1.0 / static_cast<double>(blocks));
            d.blocks = 1;
            d.reject = intraop_reject::probe;
            return d;
        }
        const bool gate_ready = !no_sp && s.speedup_attempts[i] >= 3;
        if (gate_ready && s.speedup[i].mean() < tuning().min_speedup) {
            if (++s.closed_probe[i] < 256) {
                d.save_ns = d.serial_ns * (1.0 - 1.0 / static_cast<double>(blocks));
                d.blocks = 1;
                d.reject = intraop_reject::not_worthwhile;
                return d;
            }
            s.closed_probe[i] = 0;   // 到期：放行一次再探索
        } else {
            s.closed_probe[i] = 0;
        }
    }

    // ── ⑥ 收益闸门：预计节省 > 实测开销 × 安全系数 ──
    const double save = d.serial_ns * (1.0 - 1.0 / static_cast<double>(blocks));
    d.save_ns = save;
    if (!(save > tuning().safety_factor * overhead)) {
        d.reject = intraop_reject::not_worthwhile;
        d.blocks = 1;
        return d;
    }

    // ── ⑦ T2：决策前预留（闭合多帧间的决策竞态）+ C6 硬门 ──
    // 这里是**唯一**的预留点：所有 blocks==1 的早期 return（hint_off / grain /
    // in_pool_task / env_off / pool_uninit / load_saturated / grain / probe /
    // not_worthwhile / 收益闸门）都在上面已经返回，**一个都没预留**。
    //
    // 为什么必须在返回前预留（而不是留给 run_intraop_decided 派发时累加）：
    //   `decide_intraop` 在 ③ 读 current_load()，而旧实现的累加发生在
    //   `run_intraop_decided` 里 `run_intraop_blocks` 之前 —— 那是**决策返回之后**。
    //   多帧几乎同时决策时，每帧读到的 g_inflight_blocks 都不含其它帧刚要派的块 ⇒
    //   各自算出 ≈29~30 的预算，瞬时并发块 ≈3×29 ≈87 对 32 线程。
    //
    // 为什么光「提前预留」还不够（本轮 synthetic 档实测 peak=37 > 32 踩到）：
    //   ③ 读负载与 ⑦ 预留之间仍有 TOCTOU 窗口 —— 两个线程可以都读到「池很空」、
    //   各自算出大预算，然后先后占用 ⇒ 合计溢出。故 ⑦ 不是「无条件占用 blocks-1」，
    //   而是走 reserve_inflight_blocks()：在 CAS 里「读占用 → 算剩余 → 只占得下多少」。
    //   拿不满就**按实际拿到的块数收缩**；一块都拿不到 ⇒ 退回 blocks=1 真单线程
    //   （拒绝原因用 load_saturated，语义正是「负载把预算压到 1」）。
    //   ⇒ `peak_inflight_blocks ≤ 池线程数−1` 成为**结构性保证**，可被 C6 直接断言。
    //
    // 记账口径：预留量 = blocks − 1（块 0 由调用线程自己干，work-sharing，不占池线程）。
    // 归还在 run_intraop_decided 派发结束后一并做（与 T2 之前同点），故这里把同一笔
    // 授予量写进线程局部的 t_reserved_blocks，由 run 入口取回（不重复累加）。
    // cap = 池线程数 − 1：给「块 0 由调用线程跑」留出余量，保证「在飞块 + 各调用线程
    // 自己那块」不超过池线程数。
    //
    // ── T8 / S1-b：reserve_quota == false 时不在这里记账 ──
    // continuation 执行器（`intraop_continuation.h`）的额度由
    // `acquire_continuation_blocks` 统一发放（弹性份额 + 总量闸已扣掉本路径的在飞块）。
    // 若这里也预留，两套账会各自以为有空间 ⇒ 合计超订，进而打破「恒有 worker 空闲 ⇒
    // 不扩容到 64 线程」的前提。故只跳过 ⑦ 的**记账动作**：①②③④⑤⑥ 的闸门全部照跑，
    // 决策判据不变；`reserved_blocks` 恒 0（调用方据此知道无需回收）。
    if (blocks >= 2 && !reserve_quota) {
        d.blocks = blocks;
        d.reserved_blocks = 0;
        d.reject = intraop_reject::none;
        return d;
    }
    if (blocks >= 2) {
        const int want = blocks - 1;
        const int cap = (threads > 0) ? (threads - 1) : 0;
        const int granted = reserve_inflight_blocks(want, cap);
        if (granted <= 0) {
            // 一点额度都拿不到：本节点退回真单线程（不抢池）
            d.blocks = 1;
            d.reserved_blocks = 0;
            d.reject = intraop_reject::load_saturated;
            return d;
        }
        t_reserved_blocks += granted;
        d.reserved_blocks = granted;
        // 实际块数按拿到的额度收缩（granted 可能小于 want）
        d.blocks = granted + 1;
        d.reject = intraop_reject::none;
        return d;
    }
    d.blocks = 1;
    d.reject = intraop_reject::grain;
    return d;
}

// ==============================================================================
// 记账 + 执行
// ==============================================================================
void note_intraop_decision(const intraop_decision& d) {
    // ── 零开销面（C1 / V1 锚定）──
    // hint <= 1 的调用（V1 / 训练链 / num_subtasks 缺省 0）根本不该进决策器；算子侧已在
    // hint 判据处跳过，这里再挡一道：不加锁、不计 decisions、不压负载滑窗。否则
    // 「hint<=1 ⇒ decisions 不计」这条观测契约会被默认构造的 sched 破坏。
    if (d.hint <= 1) return;
    auto& s = state();
    std::lock_guard<std::mutex> lk(s.m);
    note_locked(s, d);
}

intraop_run_report run_intraop_decided(const intraop_decision& d, int block_hint,
                                       intraop_block_fn fn, void* ctx) {
    intraop_run_report report;
    if (!fn || !d.parallel()) {
        // 决策判「不并行」或块体为空：只记账、不执行（调用方走自己的单线程路径）。
        // ★ T2 泄漏防线：这里必须回收本线程未消费的预留。`decide_intraop` 判并行成功
        //   时已经把 (blocks-1) 预留进 g_inflight_blocks，而这一档是「决策说并行、
        //   调用方却给了空块体 / 直接放弃执行」的唯一入口 ⇒ 不在这里回收，
        //   g_inflight_blocks 就**永久泄漏**，后续每帧的 current_load() 被抬高、
        //   budget 被永久压低（表现为「跑一阵之后莫名不再并行」）。
        sub_inflight_blocks(take_pending_reservation());
        report.blocks = 1;
        report.reason = (!fn) ? intraop_fallback::too_small : to_fallback(d.reject);
        note_intraop_decision(d);
        return report;
    }

    // 决策入库（含本次负载样本）
    note_intraop_decision(d);

    timed_block_ctx tc;
    tc.fn = fn;
    tc.user = ctx;

    // ── T2：在飞块记账 = 「消费决策前预留」+「按实际占用量回收」──
    // 预留已在 decide_intraop ⑦ 用 reserve_inflight_blocks 原子拿到（那是闭合多帧竞态
    // 的必要位置：必须在决策返回前，后到帧的 current_load() 才看得见；且 CAS 保证了
    // peak_inflight_blocks ≤ cap 是结构性事实而非估值）。
    // 这里**绝不扩张**——扩张就会绕过 ⑦ 的硬门重新引入超订：
    //   · 正常 decide→run 配对：pending == dispatched ⇒ 派发后一次性全额回收；
    //   · 少派发（pending > dispatched，含 d.blocks 被调用方改小）：多预留的差额**派发前**退回；
    //   · pending == 0 且 dispatched > 0（nominal_width_context 的 env_off / pool_uninit
    //     回退，以及手工构造 / 跨线程传入、没走 decide 的决策）：这类**根本没有预占**，
    //     按「不扩张」原则不补，也**绝不回收** dispatched —— 否则计数器负向漂移（P1-1）。
    //     它占的块不记进 g_inflight_blocks，只影响观测面的乐观程度，不会造成真实超订。
    //
    // ⚠ **P1-1 的根因就是上一版的最后一句**：这里原本无条件 `sub(dispatched)`，
    //   把「dispatched」错当成了「计数器真实加过的量」，于是任何没预占却派发的路径
    //   （`MYLIB_INTRAOP=0` 的 nominal 回退首当其冲，实跑 `load_instant=-10192`）
    //   都会把计数器推成负值。
    //
    // ── T2 修复轮（P1-1）：回收量改为「只回收实际占过的部分」，两种偏差在同一处闭合 ──
    // BUG（修复前）：这里无条件 `sub_inflight_blocks(dispatched)`，而 `dispatched = d.blocks−1`
    // 是**决策要派的块数**，不是**计数器真实加过的块数**。二者在 `decide_intraop` 的
    // ②b `nominal_width_context()` 分支（`MYLIB_INTRAOP=0` 故障回退 / 池未初始化）不等：
    // 该分支**不预留就返回 blocks ≥ 2**，于是 run 走正常分支、无条件回收 dispatched
    // ⇒ `g_inflight_blocks` 负向漂移。
    // 实跑铁证：`MYLIB_INTRAOP=0 --graphs synthetic --tiers intraop` 曾得
    //   `load_instant=-10192`（本轮修复前复现为 **-24304**）、`peak_inflight_blocks=0`。
    // 危害链：① 负载信号变成巨额负值；② `room = cap − cur` 被负值放大 ⇒ **CAS 硬门失效**；
    //         ③ 脏值跨模式残留（进程级计数器）。
    //
    // FIX（质量轮给定，照做并补齐另一半）：回收量 = `keep = min(pending, dispatched)`，
    // 即「只回收计数器真实加过、且确实要派的那部分」，没预占的部分**一律不回收**。
    //
    // ⚠ 补齐的一半：`pending > dispatched` 的差额（surplus）也必须在同一处退回。
    //   只写 `sub(keep)` 会让 surplus **在计数器里永久泄漏**（把后续每帧的
    //   `current_load()` 永久抬高、budget 永久压低 —— 与 t_reserved_blocks 要防的
    //   「跑一阵之后莫名不再并行」是同一症状）。故本处一次算清两笔：
    //       keep + surplus ≡ pending
    //   即「净回收量恒等于 pending（计数器真实加过的量）」，且 surplus **在派发前**退回
    //   （保持修复前的时序：那部分块并不真的占池线程，不该在派发窗口里充作占用）。
    const int pending = take_pending_reservation();
    const int dispatched = d.blocks - 1;
    const int keep = (pending < dispatched) ? pending : dispatched;   // 没预占的部分不回收
    const int surplus = pending - keep;                               // 多预留的部分（须退回）
    sub_inflight_blocks(surplus);
    const long long t0 = now_ns();
    report = run_intraop_blocks(d.blocks, block_hint, d.kind, &timed_block_entry, &tc);
    const long long total_ns = now_ns() - t0;
    sub_inflight_blocks(keep);

    const bool degraded = (report.reason != intraop_fallback::none) || report.blocks < 2;
    const long long block_ns = tc.max_ns.load(std::memory_order_relaxed);

    auto& s = state();
    {
        std::lock_guard<std::mutex> lk(s.m);
        if (!degraded) {
            s.parallel_calls += 1;
            const uint64_t got = static_cast<uint64_t>(report.blocks);
            if (got > s.peak_blocks) s.peak_blocks = got;
        } else {
            // 决策要并行、执行器退化（池内 / env / 池未初始化 / 派发失败）：如实分档
            s.rejected_degraded += 1;
            const intraop_reject r = to_reject(report.reason);
            s.reject_reason[reject_index(r)] += 1;
            // A3：退化档同样按算子种类分格（与上一行同源；本处原因取自执行器回来补记的 r，
            // 种类取自决策 d.kind ⇒ 矩阵行和仍恒等于 reject_reason[r]）
            s.reject_reason_by_kind[reject_index(r)][kind_index(d.kind)] += 1;
            s.last_reject = r;
        }
    }

    // ── 采样：只在「真的并行成功」时入库（退化/失败路径会污染滑窗）──
    if (!degraded) {
        const long long blocks = report.blocks;
        const size_t ki = kind_index(d.kind);
        std::lock_guard<std::mutex> lk(s.m);
        // 加速比学习：单线程预计（真实单线程成本 × 工作量）/ 实测并行墙钟。
        // **不**把并行路径测出的单位成本塞进 unit_cost 窗——那是被 4 线程并发争用
        // 污染的值，会把「单线程要多久」越估越离谱（正反馈 ⇒ 永远判「赚」）。
        if (!s.unit_cost[ki].empty() && total_ns > 0 && d.work_units > 0) {
            s.speedup_attempts[ki] += 1;
            // 跳过第 1 次尝试的样本：进程首次派块要唤醒沉睡的池线程（ms 级），
            // 拿它算加速比会把闸门一击焊死（冷启动保护，见 decide ⑤b）。
            if (s.speedup_attempts[ki] >= 2) {
                const double serial_est =
                    static_cast<double>(d.work_units) * s.unit_cost[ki].mean();
                const double raw = serial_est / static_cast<double>(total_ns);
                s.speedup[ki].push(raw < 0.1 ? 0.1 : (raw > 100.0 ? 100.0 : raw));
                s.speedup_samples += 1;
            }
        }
        if (total_ns > block_ns) {
            const double overhead_ns = static_cast<double>(total_ns - block_ns);
            if (overhead_ns < kMaxOverheadNs) {
                s.overhead.push(overhead_ns);
                s.overhead_samples += 1;
            }
        }
        (void)blocks;
    }
    return report;
}

// ==============================================================================
// 观测面
// ==============================================================================
intraop_sched_stats get_intraop_sched_stats() {
    auto& s = state();
    intraop_sched_stats out;
    std::lock_guard<std::mutex> lk(s.m);
    out.decisions = s.decisions;
    out.parallel_calls = s.parallel_calls;
    out.rejected_calls = s.rejected_calls;
    out.rejected_degraded = s.rejected_degraded;
    for (size_t i = 0; i < kRejectCount; ++i) out.reject_reason[i] = s.reject_reason[i];
    // A3 归属辨清：按 [原因][算子种类] 的矩阵与按种类的决策计数（纯拷贝，无计算）
    for (size_t i = 0; i < kRejectCount; ++i) {
        for (size_t k = 0; k < kKindCount; ++k) {
            out.reject_reason_by_kind[i][k] = s.reject_reason_by_kind[i][k];
        }
    }
    for (size_t k = 0; k < kKindCount; ++k) out.decisions_by_kind[k] = s.decisions_by_kind[k];
    out.peak_blocks = s.peak_blocks;
    out.peak_width_budget = s.peak_width_budget;
    out.peak_inflight_blocks = s.peak_inflight_blocks;
    for (size_t i = 0; i < kKindCount; ++i) {
        out.unit_cost_ns[i] = s.unit_cost[i].empty() ? 0.0 : s.unit_cost[i].mean();
    }
    out.unit_samples = s.unit_samples;
    out.overhead_ns = s.overhead.empty() ? 0.0 : s.overhead.mean();
    out.overhead_samples = s.overhead_samples;
    out.load_mean = s.load.empty() ? 0.0 : s.load.mean();
    out.load_instant = current_load();
    out.load_samples = s.load_samples;
    // T2：load_effective 聚合（T1 声明不可得、此处补齐）
    out.load_effective_mean = s.load_effective.empty() ? 0.0 : s.load_effective.mean();
    out.load_effective_peak = s.peak_load_effective;
    out.load_effective_samples = s.load_effective_samples;
    for (size_t i = 0; i < 4; ++i) {
        out.load_peak_by_inflight[i] = s.peak_load_by_inflight[i];
        out.load_samples_by_inflight[i] = s.samples_by_inflight[i];
    }
    for (size_t i = 0; i < kKindCount; ++i) {
        out.speedup_mean[i] = s.speedup[i].empty() ? 0.0 : s.speedup[i].mean();
    }
    out.speedup_samples = s.speedup_samples;
    out.last_reject = s.last_reject;
    out.last_work_units = s.last_work_units;
    out.last_blocks = s.last_blocks;
    out.last_serial_ns = s.last_serial_ns;
    out.last_save_ns = s.last_save_ns;
    out.last_overhead_ns = s.last_overhead_ns;
    return out;
}

void reset_intraop_sched_stats() {
    auto& s = state();
    std::lock_guard<std::mutex> lk(s.m);
    for (size_t i = 0; i < kKindCount; ++i) s.unit_cost[i].reset();
    s.unit_samples = 0;
    s.overhead.reset();
    s.overhead_samples = 0;
    s.load.reset();
    s.load_samples = 0;
    for (size_t i = 0; i < kKindCount; ++i) s.speedup[i].reset();
    s.speedup_samples = 0;
    for (size_t i = 0; i < kKindCount; ++i) {
        s.speedup_attempts[i] = 0;
        s.closed_probe[i] = 0;
    }
    s.decisions = 0;
    s.parallel_calls = 0;
    s.rejected_calls = 0;
    s.rejected_degraded = 0;
    for (size_t i = 0; i < kRejectCount; ++i) s.reject_reason[i] = 0;
    // A3 归属辨清：新增观测面一并清零（测试确定性复现的必要条件）
    for (size_t i = 0; i < kRejectCount; ++i) {
        for (size_t k = 0; k < kKindCount; ++k) s.reject_reason_by_kind[i][k] = 0;
    }
    for (size_t k = 0; k < kKindCount; ++k) s.decisions_by_kind[k] = 0;
    s.peak_blocks = 0;
    s.peak_width_budget = 0;
    s.peak_inflight_blocks = 0;
    // T2：load_effective 聚合与按在途上下文分档一并复位
    s.load_effective.reset();
    s.load_effective_samples = 0;
    s.peak_load_effective = 0.0;
    for (size_t i = 0; i < 4; ++i) {
        s.peak_load_by_inflight[i] = 0.0;
        s.samples_by_inflight[i] = 0;
    }
    s.last_reject = intraop_reject::hint_off;
    s.last_work_units = 0;
    s.last_blocks = 1;
    s.last_serial_ns = 0.0;
    s.last_save_ns = 0.0;
    s.last_overhead_ns = 0.0;
    g_inflight_blocks.store(0, std::memory_order_relaxed);
    t_reserved_blocks = 0;   // T2：连同本线程未消费的预留一起清掉（测试可确定复现）
}

// T8 / S1-b：只读出口，供 continuation 执行器的弹性份额做「总量闸」扣减。
// 语义见头文件：**同步**路径的在飞块数（预留在飞、尚未回收）。无锁只读。
int intraop_inflight_blocks() {
    return g_inflight_blocks.load(std::memory_order_relaxed);
}

} // namespace AI::neural_network::core
