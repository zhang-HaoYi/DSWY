// intraop_scheduler.h - 推理链「负载/规模感知的算子内并行宽度决策器」（T4c）
//
// 背景（方案 §6 T4c）：
// T4b 给 conv2d / pooling / concat 接上了算子内多线程内核，但「切几块」用的是三处
// **静态阈值**（conv2d 每块 ≥256 空间列、pooling 每块 ≥2048 输出元素、concat 每块
// ≥16384 输出元素）。静态阈值只看形状、不看负载与实测开销，于是：
//   · @320/@640：块数够多 → 有收益（0.989 / 0.950）；
//   · @160    ：特征图变小后仍按形状切块，而「块派发 + 收割」开销与块内工作量同量级
//                ⇒ 净退步（1.059 / 1.027 / 1.044）。
// 本模块取代那三处阈值：宽度由「实测单位工作量耗时 + 实测块派发/收割开销 + 当前负载」
// 共同决定，小块自动判「不值得并行」。
//
// ── 与旧实现的关系（只借鉴构造，**绝不复用代码**）────────────────────────────
// 旧网络模块 `AI::network::core::bitmap_manager` 的思路是：维护 5 次采样的任务计数
// 滑窗，高负载时按**均值**削减并行宽度、负载降下来时用**瞬时值**立刻恢复。本模块沿用
// 这一「削减求稳、恢复求快」的行为学构造（第 4 条需求），但：
//   · 不 include / 不引用 / 不链接 `AI::network` 的任何符号，独立重写；
//   · 输入从「任务计数」升级为「工作量 + 实测耗时 + 在途帧/就绪节点 + 池内在飞块数」；
//   · 判据从「固定倍数切成 1/2、3/4」升级为「预计节省 > 实测开销 × 安全系数」。
// 旧模块与旧消费方（`yolov8_network.h`）保持原样，一行都不动。
//
// ── 三条硬约束 ────────────────────────────────────────────────────────────
// 1. **薄**：只做「性能滑窗 + 榨干池并行度」的**宽度决策**。真正的块派发/收割仍然走
//    `core::run_intraop_blocks`（`intraop_parallel.h`），因此 `MYLIB_INTRAOP=0` 回退、
//    池未初始化回退、池任务上下文死锁防线（`runtime::in_pool_task()` ⇒ 单线程内联）、
//    派发中途失败兜底等**既有语义全部保持**，本模块不复制它们、也不引入
//    「提交 + 等待」的新路径。池任务上下文的**宽度**由本模块第一道闸给出
//    （T4d 修复轮：`decide_intraop` ②a 直接判 blocks=1 ⇒ 调用方回原单线程路径，
//    不再给名义宽度让执行器在池内单线程内联切块——那只有切块开销、没有并行收益，
//    且绕过负载/grain/加速比全部价值闸门，见 .cpp `nominal_width_context` 注释）。
// 2. **不新增线程池**：算子内（intra-op）与算子间（inter-op）共用同一个
//    `runtime::get_pool()`。`thread_pool.hpp/.cpp` 一个字节都不改（busy/idle 计数是
//    private ⇒ 本模块自己记账「在飞块数」）。
// 3. **不碰 V1**：V1 / 训练链 / 未声明 `num_subtasks` 的调用（hint <= 1）**根本不进
//    本模块**（算子在 hint 判据处直接走原单线程路径）⇒ C1 的零开销面不变。
//
// ── 决策模型（全部为「实测 + 常量」，无静态形状阈值）────────────────────────
// 每个算子调用给出 `intraop_work_desc`（算子种类、归一化工作量、可切分单元数、
// 调用方 hint）。工作量的归一化口径（三种算子各自的「一次基本运算」）：
//   · conv2d ：MAC 数 = N * M * Hout * Wout * (Cin*k*k)
//   · pooling：输出元素数 × k*k（每次输出要扫的窗口元素）
//   · concat ：输出元素数（纯搬运，一次 copy 一个 float）
//
// 三个滑窗（长度 `kWindowSize = 8` 次采样，进程级、按算子种类分开）：
//   · `unit_cost_ns[kind]`  ：每单位工作量的实测耗时（= 最慢块耗时 / 该块工作量）；
//   · `overhead_ns`         ：每次并行调用的实测「块派发 + 收割」开销
//                             （= 整个调用墙钟 − 最慢块耗时）；
//   · `load_window`         ：负载样本 = 在途帧数-1 + 帧内同批就绪节点数 + 在飞块数。
//
// 宽度决策：
//   ②a 池任务上下文（in_pool_task）⇒ blocks=1、reject=in_pool_task（第一道闸，
//       不读窗不比收益；调用方回原单线程路径）——见文件头硬约束 1
//   load_effective = (瞬时 >= 均值) ? ceil(均值) : 瞬时   ← 削减求稳 / 恢复求快
//   width_budget   = clamp((池线程数 − load_effective) / max(1, 在途帧数), 1, hint)
//                    ↑ T2 扩围：差额按「在途帧数」分摊，防止多帧各自吃掉全部余额。
//                      max(1, …) 是 C1 的保命机制：V1 的 worker 从未注入帧上下文
//                      （frame_context_inflight() == 0）⇒ 除数为 1，预算与 T2 之前
//                      逐字相同（见 .cpp decide_intraop ③ 的注释）。
//   serial_ns      = work_units × unit_cost_ns[kind]        ← 预计单线程耗时
//   grain_blocks   = floor(serial_ns / kMinBlockWorkNs)     ← 每块至少这么多工作量
//   blocks         = min(grain_blocks, width_budget, hint, total_units)
//   并行当且仅当 blocks >= 2 且 serial_ns × (1 − 1/blocks) > kSafetyFactor × overhead_ns
//
// 冷启动（滑窗还没有样本）用 `kDefaultUnitCostNs[]` / `kDefaultOverheadNs` 兜底，一旦
// 有实测样本就以样本均值为准。所有常量与窗口长度见 `intraop_sched_tuning()`，手册
// `docs/开发手册/ai/neural_network/core/intraop_scheduler.md` 逐条写明取值与理由。
//
// ── 观测面 ───────────────────────────────────────────────────────────────
// `get_intraop_sched_stats()`：决策次数、并行/拒绝次数、拒绝原因分布、chosen_blocks
// 峰值、三个滑窗的均值/瞬时、最近一次决策的规模/预计收益。与 T4b 的
// `get_intraop_op_stats()` **并存**（后者仍由块执行器记账，互不冲突）。
//
// ── 测试钩子 ─────────────────────────────────────────────────────────────
// 负载/耗时都可「造场景」注入，不写靠 sleep 的脆弱时序用例：
//   · `feed_work_sample()` / `feed_overhead_sample()`：直接喂实测样本；
//   · `feed_load_sample()`：直接喂负载样本；
//   · `set_frame_context()` / `intraop_frame_context_scope`：注入在途帧数与
//     帧内同批就绪节点数（`ParallelInferenceEngine` 在跑节点前用它，测试也用它）。
// 注入只改滑窗与线程局部上下文，不触发任何真实计时 ⇒ 决策结果可确定复现。
//
// 标定旋钮（实验专用，缺省 = 头文件列出的常量）：环境变量
// `MYLIB_INTRAOP_TUNE="safety=1.8;minblock_us=150;overhead_us=20"` 在进程首次取
// `intraop_sched_tuning()` 时读一次并缓存。只影响决策器内部阈值，不改算子语义；
// 手册「标定实验」一节写明用法，供质量轮复算同一组数字。

#pragma once

#include "AI/neural_network/core/intraop_parallel.h"

namespace AI::neural_network::core {

// ==============================================================================
// 决策输入：算子种类 + 规模 + 调用方 hint
// ==============================================================================
struct intraop_work_desc {
    intraop_op_kind kind = intraop_op_kind::conv2d;
    long long work_units = 0;   ///< 归一化工作量（口径见文件头；<=0 ⇒ 拒绝）
    long long total_units = 0;  ///< 可切分工作单元数（conv2d=列单元 N·(ntiles+tail)、
                                ///< pooling=输出行 N*C*out_h、concat=输出行）
    int hint = 0;               ///< 调用方声明的并行宽度上限（num_subtasks）
};

// ==============================================================================
// 拒绝原因（决策面；与 T4b 的 intraop_fallback 并存，语义互补）
// ==============================================================================
enum class intraop_reject : int {
    none = 0,           ///< 真的并行了（blocks > 1）
    hint_off = 1,       ///< 调用方 hint <= 1（V1 / 训练链 / 未声明）
    env_off = 2,        ///< MYLIB_INTRAOP=0 故障回退
    pool_uninit = 3,    ///< 线程池未初始化
    in_pool_task = 4,   ///< 池任务上下文：并行会过载/死锁 ⇒ 宽度判 1
                        ///< （T4d 修复轮起由 `decide_intraop` ②a 直接判，不再给名义宽度交块执行器回记）
    grain = 5,          ///< 切不出 >= 2 块（总工作量不足以每块 kMinBlockWorkNs）
    load_saturated = 6, ///< 负载预算只剩 1 条线程
    not_worthwhile = 7, ///< 预计节省 <= 实测开销 × 安全系数（@160 小块即此档）
    probe = 8,          ///< 单线程探针：本算子还没有「真实单线程成本」样本，先跑一次
                        ///< 单线程把它测出来（学习期，1 次/算子/进程；随预热帧丢弃）
    kinds = 9           ///< 哨兵：计数用
};

const char* intraop_reject_name(intraop_reject reason);

// ==============================================================================
// 决策结果：blocks + 可观测依据（规模 / 负载 / 预计收益 / 拒绝原因）
// ==============================================================================
struct intraop_decision {
    int blocks = 1;                          ///< 推荐块数（1 = 不并行）
    intraop_reject reject = intraop_reject::hint_off;
    intraop_op_kind kind = intraop_op_kind::conv2d;  ///< 算子种类（转发自 desc）

    // 规模
    long long work_units = 0;                ///< 归一化工作量（来自 desc）
    long long total_units = 0;               ///< 可切分单元数（来自 desc）
    int hint = 0;                            ///< 调用方 hint
    int grain_blocks = 1;                    ///< 由「每块最小工作量」得到的块数

    // 负载
    int load_instant = 0;                    ///< 本次负载瞬时值
    double load_mean = 0.0;                  ///< 负载滑窗均值
    double load_effective = 0.0;             ///< 削减求稳 / 恢复求快后的有效负载
    int width_budget = 1;                    ///< 负载允许的宽度预算
    int inflight_frames = 0;                 ///< 本次决策时的在途帧数（**含自己**；T2 超订防线
                                             ///< 的除数。V1 worker 从未注入帧上下文 ⇒ 恒 0）
    int reserved_blocks = 0;                 ///< 决策器已**原子预留**的在飞块数（T2）。
                                             ///< 0 = 本次决策不并行 / 没拿到额度（退回单线程）。
                                             ///< `blocks` 按实际拿到的额度收缩（见 .cpp ⑦ 硬门）
    bool load_measured = false;              ///< ③ 负载段是否执行过（早期拒绝档不执行 ⇒ 不压
                                             ///< load_effective 滑窗，避免结构性 0 拉低均值）

    // 预计收益（纳秒）
    double unit_cost_ns = 0.0;               ///< 采用的单位工作量耗时（滑窗均值或引导常量）
    double serial_ns = 0.0;                  ///< 预计单线程耗时
    double overhead_ns = 0.0;                ///< 采用的每次并行开销（滑窗均值或引导常量）
    double save_ns = 0.0;                    ///< 预计节省 = serial × (1 − 1/blocks)

    bool parallel() const { return blocks > 1; }
};

// 只读决策：读滑窗与线程局部上下文，不写任何统计、不加样本（可反复调用，结果稳定）。
//
// @param reserve_quota  T8/S1-b：是否在判定并行后**原子预留**在飞块额度（⑦ 硬门）。
//         缺省 true = 历史上唯一的语义（同步执行器 `run_intraop_decided` 依赖它）。
//         false 供 **continuation 执行器**用：那条路径的额度由
//         `core::acquire_continuation_blocks`（弹性份额 + 便宜的总量闸）统一发放，
//         若这里也去 `reserve_inflight_blocks`，两套账会互相挤占同一批池线程。
//         语义边界：false 只跳过 ⑦ 的**记账动作**，①②③④⑤⑥ 全部闸门一字不改地照跑
//         ⇒ 决策本身的判据不变，调用方拿到的 `blocks` 是「建议值」，
//         `reserved_blocks` 恒 0（收妥方无需回收，也不会触发下溢断言）。
intraop_decision decide_intraop(const intraop_work_desc& desc, bool reserve_quota = true);

// 拒绝路径记账：算子判定「不并行」后走自己的单线程路径时调用一次
// （只记决策 / 拒绝原因分布 / 负载样本，不执行任何块体）。
void note_intraop_decision(const intraop_decision& d);

// 执行「已决策的」并行块：**仅当 d.blocks >= 2 时调用**。
//   1. 记账（决策 + 负载样本）；
//   2. 经 `run_intraop_blocks` 派发（池内退化 / env / 池未初始化 / 派发失败兜底语义
//      全部由它保证），并给每个块计时；
//   3. 只在「真的并行成功」（report.reason == none && blocks > 1）时采样本，
//      退化/失败路径不污染滑窗；
//   4. 结果补记进 `intraop_sched_stats`（parallel_calls / rejected_degraded）。
//
// @param d           `decide_intraop` 的返回值（块数必须与调用方 ctx 的切分块数一致）
// @param block_hint  块体内线程局部 intra-op 提示（conv2d/pooling/concat 一律 0）
// @note 退化时块体已在调用线程内联跑完 ⇒ 调用方**不得**再跑一遍单线程路径。
// @note d.blocks < 2 或 fn 为空时只记账、不执行（防御；调用方应走单线程路径）。
intraop_run_report run_intraop_decided(const intraop_decision& d, int block_hint,
                                       intraop_block_fn fn, void* ctx);

// ==============================================================================
// 帧上下文（线程局部）：在途帧数 + 帧内同批就绪节点数
// ==============================================================================
// `ParallelInferenceEngine` 在跑节点前用 `intraop_frame_context_scope` 注入；测试可直接
// 调用 `set_frame_context` 造负载场景。只对**当前线程**生效（pool worker 各自注入）。
void set_frame_context(int inflight_frames, int ready_nodes);
int frame_context_inflight();
int frame_context_ready();

// RAII：进出作用域时保存/恢复上一层上下文（支持嵌套；块体里再调算子也不会丢）
class intraop_frame_context_scope {
public:
    intraop_frame_context_scope(int inflight_frames, int ready_nodes) noexcept;
    ~intraop_frame_context_scope() noexcept;
    intraop_frame_context_scope(const intraop_frame_context_scope&) = delete;
    intraop_frame_context_scope& operator=(const intraop_frame_context_scope&) = delete;

private:
    int prev_inflight_;
    int prev_ready_;
};

// ==============================================================================
// 采样注入（测试 / 校准；进程级，加锁）
// ==============================================================================
// @param kind        算子种类（work 样本按种类分开记）
// @param work_units  该样本覆盖的归一化工作量（<=0 忽略）
// @param elapsed_ns  该样本的实测耗时（<=0 忽略）
void feed_work_sample(intraop_op_kind kind, long long work_units, long long elapsed_ns);

// @param elapsed_ns  一次并行调用的实测「派发 + 收割」开销（<=0 忽略）
void feed_overhead_sample(long long elapsed_ns);

// @param load        负载瞬时值样本（>=0）
void feed_load_sample(int load);

// 实测加速比样本（测试/标定钩子；生产路径由 run_intraop_decided 自动学习）
// @param kind        算子种类
// @param speedup     单线程耗时 / 并行墙钟（>0）
void feed_speedup_sample(intraop_op_kind kind, double speedup);

// ==============================================================================
// 单线程成本采样（RAII）：算子走「决策判不并行」的单线程路径时计时
// ==============================================================================
// 这是**唯一**真实单线程成本的来源（并行路径测出的单位成本被 4 线程并发争用污染，
// 不能当单线程成本用）。hint <= 1（V1 / 训练链）构造即空操作 ⇒ 零额外开销（C1）。
// 用法：算子在拒绝分支里构造，单线程执行结束（析构）时把 work/elapsed 喂进滑窗。
class intraop_serial_timer {
public:
    explicit intraop_serial_timer(const intraop_decision& d) noexcept;
    ~intraop_serial_timer() noexcept;
    intraop_serial_timer(const intraop_serial_timer&) = delete;
    intraop_serial_timer& operator=(const intraop_serial_timer&) = delete;

private:
    long long t0_ = 0;                   ///< 0 = 未启用（hint <= 1）
    intraop_op_kind kind_ = intraop_op_kind::conv2d;
    long long work_units_ = 0;
};

// ==============================================================================
// 观测面
// ==============================================================================
struct intraop_sched_stats {
    // 决策计数
    uint64_t decisions = 0;          ///< 决策次数（hint <= 1 的调用**不计**：零开销面）
    uint64_t parallel_calls = 0;     ///< 判定并行且真的并行成功的次数
    uint64_t rejected_calls = 0;     ///< 判定不并行的次数
    uint64_t rejected_degraded = 0;  ///< 判定并行但块执行器退化（池内/池未初始化）的次数

    // 拒绝原因分布（索引 = intraop_reject）
    uint64_t reject_reason[static_cast<size_t>(intraop_reject::kinds)] = {};

    // ── 归属辨清（A3，**纯观测**：只加计数，不改任何决策判据）────────────────
    // 问题：`reject_reason[grain]=252` 这类总数说不出「是哪个算子产生的」。`decisions`
    // 与 `reject_reason` 都是**按原因**的一维账，而同一个原因可以由 conv2d / pooling /
    // concat 三类算子中的任意一类贡献 —— 于是归因只能靠推理争论。
    //
    // 这里把同一批拒绝**再按算子种类切一刀**，形成 [原因][种类] 矩阵：行 = 拒绝原因
    // （与 `reject_reason` 同一枚举、同一顺序），列 = 算子种类（与 `intraop_op_kind`
    // 同序：conv2d / pooling / concat）。
    //
    // 记账口径（与 `reject_reason` **严格同源**，同一处代码同一条件内累加，不另立判据）：
    //   · `reject_reason[r]` 与 `reject_reason_by_kind[r][k]` 在 `note_locked` 的
    //     `!d.parallel()` 分支里成对 `+= 1`；块执行器退化（`rejected_degraded`）那一处
    //     同样成对累加。
    //   ⇒ 对任意原因 r：`Σ_k reject_reason_by_kind[r][k] == reject_reason[r]`
    //     （除 `rejected_degraded` 之外，二者完全一致；这一点让矩阵可自证无漏记）。
    uint64_t reject_reason_by_kind[static_cast<size_t>(intraop_reject::kinds)]
                                  [static_cast<size_t>(intraop_op_kind::kinds)] = {};

    // 决策次数按算子种类分解（同一口径：`Σ_k decisions_by_kind[k] == decisions`）。
    // 用途：回答「每帧 18 次决策分别由哪类算子贡献」——只看 `decisions` 总数无法拆开，
    // 而「conv2d 若干次 / pooling 若干次 / concat 若干次」正是归属争议的原始问题。
    uint64_t decisions_by_kind[static_cast<size_t>(intraop_op_kind::kinds)] = {};

    // 块数
    uint64_t peak_blocks = 0;        ///< chosen_blocks 峰值
    uint64_t peak_width_budget = 0;  ///< 负载预算峰值（观测「负载真的把它压下来了」）
    /// T2 扩围：**在飞块数峰值**（决策前预留 + 执行期补差额共同维护的
    /// `g_inflight_blocks` 峰值）。这是 C6「宽度解耦后不得超订」的真判据：
    ///   `peak_inflight_blocks <= cap` 才算没超订，其中 **cap = 池线程数 − 1**
    ///   （块 0 由调用线程跑、不占池线程；硬门 `reserve_inflight_blocks` 用的就是这个 cap）。
    /// ⚠ **不要用 `<= pool_threads()` 当判据**：cap 比它小 1 ⇒ 峰值结构性
    /// `≤ threads−1 < threads`，用池线程数作分母的指示器**永不报警**（T2 质量轮 P1-2
    /// 实测的结构性恒 0 缺陷，bench 侧已改判 `peak > cap`）。
    /// 与 `peak_blocks` 的区别：后者只是**单次决策**给出的块数峰值，只能证明「被 hint
    /// 截断」，证明不了「多帧叠加后的总在飞块数是否溢出池线程数」。
    uint64_t peak_inflight_blocks = 0;

    // 滑窗（决策依据）
    double unit_cost_ns[static_cast<size_t>(intraop_op_kind::kinds)] = {};
    uint64_t unit_samples = 0;      ///< **单线程**成本样本数（并行路径不污染此窗）
    double overhead_ns = 0.0;
    uint64_t overhead_samples = 0;
    double load_mean = 0.0;
    int load_instant = 0;
    uint64_t load_samples = 0;
    /// T2 扩围：load_effective 的聚合字段（T1 曾按裁决声明「不可得」并推迟到此处）。
    /// 独立滑窗（**不与 load 窗混用**，load_mean 的滑窗尾值语义保持不变）：
    ///   只收「③ 负载段真的执行过」的决策；早期拒绝档（hint_off / grain / in_pool_task /
    ///   env_off / pool_uninit）不压样本，否则结构性 0 会把均值拉成无意义值。
    double load_effective_mean = 0.0;   ///< 有效负载均值（独立滑窗，长度同为 window_size）
    double load_effective_peak = 0.0;   ///< 有效负载峰值
    uint64_t load_effective_samples = 0;
    /// 按在途上下文分档的负载峰值与样本数（bucket = min(在途帧数, 3)；
    /// 0 档 = 无帧上下文：V1 worker / 测试 / 打印线程；1/2/3+ 档 = V2 在途帧数）。
    /// 回答「负载是否真的随在途帧数上升」——T6 判 C6 的分档依据。
    double load_peak_by_inflight[4] = {};
    uint64_t load_samples_by_inflight[4] = {};
    double speedup_mean[static_cast<size_t>(intraop_op_kind::kinds)] = {};  ///< 实测加速比均值
    uint64_t speedup_samples = 0;   ///< 总加速比样本数

    // 最近一次决策（诊断可读）
    intraop_reject last_reject = intraop_reject::hint_off;
    long long last_work_units = 0;
    int last_blocks = 1;
    double last_serial_ns = 0.0;
    double last_save_ns = 0.0;
    double last_overhead_ns = 0.0;
};

intraop_sched_stats get_intraop_sched_stats();

// 清空统计**与三个滑窗**（测试要求可确定复现；运行期不用调）
void reset_intraop_sched_stats();

// ==============================================================================
// 在飞块数（T8 / S1-b 新增的只读出口）
// ==============================================================================
// 返回 `g_inflight_blocks`：**同步**块执行器（`intraop_parallel.h` 的 `run_intraop_blocks`）
// 里「已被 `reserve_inflight_blocks` 原子预留、尚未回收」的块数。
//
// 为什么需要它：T8 的 continuation 执行器（`intraop_continuation.h`）有自己的在飞块账
// （`g_cont_inflight`），而 V2 一帧里两条路径**同时存在** —— 叶子 conv2d 走上游的异步
// 执行器、复合算子（c2f/sppf）内部的 conv 仍走本模块的同步执行器。两条路径共用同一个
// `runtime::thread_pool`，故 continuation 的弹性份额必须把这一半占用从 `room` 里扣掉，
// 否则「每个执行器各自 ≤ cap」加起来会超订，进而打破「恒有 worker 空闲 ⇒ 不扩容到 64
// 线程」的结构性前提。只读、无锁（atomic_relaxed），不改变任何决策语义。
int intraop_inflight_blocks();

// ==============================================================================
// 常量面（手册与测试共用同一份数值；只读）
// ==============================================================================
struct intraop_sched_tuning {
    size_t window_size;           ///< 滑窗长度（采样次数）
    double safety_factor;         ///< 预计节省必须超过开销的倍数
    double min_block_work_ns;     ///< 每块最少工作量（grain 依据）
    double default_unit_cost_ns[static_cast<size_t>(intraop_op_kind::kinds)];  ///< 冷启动
    double default_overhead_ns;   ///< 冷启动每次并行开销
    double min_speedup;           ///< 实测加速比下限：低于它就判 not_worthwhile（结果学习）
};

const intraop_sched_tuning& intraop_sched_tuning();

} // namespace AI::neural_network::core
