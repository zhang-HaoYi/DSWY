// intraop_continuation.h - 算子内并行「异步 continuation」执行器（T8 / S1-b）
//
// ── 它解决什么（方案 §6.5 动机 + §6.6 修订）─────────────────────────────────
// 旧的同步块执行器 `run_intraop_blocks`（intraop_parallel.h）是「提交块 1..N-1 投池 +
// 调用线程干块 0 + 逐个 `token.get()` 等齐」。它有两个结构性后果：
//   ① 调用线程在并行段被占住 ⇒ 同一帧的其它就绪节点排在自己后面；
//   ② 块额度是 all-or-nothing（`reserve_inflight_blocks`）⇒ 先到帧一次吃掉 31 块，
//      后到帧 `granted==0` ⇒ 整帧单线程（@640 实测 2632ms vs 355ms，慢 7.4×）。
// 本执行器把「提交」与「等齐」拆开：调用线程**只提交、不干活、不等待**，最后一块在池线程
// 上触发 `on_complete` 推进 DAG。于是「等」不再发生在调度线程上，帧间不再互相饿死。
//
// ── 与 `run_intraop_blocks` 的分工（不要互相替代）──────────────────────────
// | 场景 | 用哪个 |
// |---|---|
// | 帧驱动线程推进一个 DAG 节点，且该节点是叶子 conv2d（值直接进 router） | 本执行器 |
// | 复合算子内部（c2f/sppf 里的 conv）、V1、训练链、池任务上下文、非叶子 | `run_intraop_blocks` |
// 本执行器**只对帧驱动线程**提供「提交即可返回」的能力：它要求调用方保证 `on_complete`
// 在处理完本节点全部输出后才被调用，而只有「叶子算子 + 自己的入口就叫 begin/finish」的
// 形态能提供这个保证（见 §6.6 F1：不能拆在 `forward()` 里）。
//
// ── 三道死锁/丢任务防线（方案 §6.6 F3，缺一即永久挂起）────────────────────
// 1. **提交前**：`!pool.is_initialized()` ⇒ 返回 `accepted=false`，调用方整帧回同步路径，
//    绝不提交。循环内每块再查一次（缩小关闭窗口，但**不构成证明**，见 3）。
// 2. **无池任务上下文**：`runtime::in_pool_task()` ⇒ `accepted=false`。**绝不能删**：
//    池 worker 里「提交 + 等齐」会占线等自己派出的任务 ⇒ 死锁。bench 的 V1 臂与直接
//    调用方的帧就跑在池任务里（`intraop_scheduler.cpp` 的 ②a 同源判据）。
// 3. **提交期**：`submit_lightweight` 在 `stop_` 置位时**静默丢弃任务且不抛异常**
//    （`thread_pool.cpp:348-352`）⇒「已接受但不会执行」的块永远不递减计数、`remaining`
//    永不归零。故本执行器**不统计 submits**，只用**单一递减计数**：提交前先把
//    `remaining` 置为 `blocks`，每块收妥减 1；提交抛异常的块**立即在当前线程内联补跑**
//    （沿用 `intraop_parallel.cpp:169-172` 的兜底形状）。抛异常发生在入队之前
//    （`thread_pool.hpp` 的 `initialized_` 检查、`submit_affinity` 的 P1 兜底都在
//    「碰槽/入队」之前）⇒ 内联补跑与池内执行**互斥**，一次按块成功，不重不漏。
//    ⚠ 静默丢弃（不抛异常那一档）**无法在块内自救** —— 由防线 4 兜底。
// 4. **watchdog（debug / 测试构建，`!NDEBUG`）**：块组自带 `node` / `remaining` /
//    `submit_ns`，**由引擎在自己的 `frame->cv.wait` 上做超时**（不是再起一个监控线程）：
//    超时打印 `remaining=N node=idx` 并置 `frame->failed`，把「挂死」暴露成可诊断的
//    失败。Release 构建不启用（@640 单帧 355ms 量级，误杀风险高于收益，方案明文）。
//
// ── 为什么「块任务入口」必须自己重设两个 TLS ───────────────────────────────
// 池 worker 看不到调用线程的线程局部值：
//   · `core::intraop_subtask_scope(0)`：块内绝不再触发 gemm_mt / 第二代切块（双层并行）；
//   · `compute::dispatcher_slot_scope(frame_slot)`：RHI 下录制必须落到本帧帧槽
//     （先例 `parallel_inference_engine.cpp` 的池任务入口）。
//
// ── 弹性份额（跨帧公平，方案 §6.6「g_parallel_sections 弹性份额」）─────────
// `acquire_continuation_blocks` 是**总量闸 + 只在真正并行重叠时分摊**的部分授予，
// 取代旧的 all-or-nothing 预留：
//   · 池满（`room <= 0`）⇒ 退同步（物理上限，保留）；
//   · 别人正在并行段（`others > 0`）⇒ 共享 `cap`，但**下限 2**（不退化成 1 块）；
//     口径：`others` = 除自己以外、当前真正处于并行段的帧数 = `g_parallel_sections` 的
//     原值（**不减 1**）—— 自己的 `+1` 在本函数内部的额度 CAS 成功之后才做，故算
//     `others` 时计数器里还没有自己。分母 `others + 1` 因此是「共享池的并行帧数」。
//   · 只有 `g < 2` 才退同步，否则**部分授予**（拿 5 块也比 1 块好）；
//   · `g_inflight <= cap` 是 CAS 的结构性事实 ⇒ 恒有 worker 空闲 ⇒ 永不触发
//     `try_expand_temp_thread`（`thread_pool.cpp:475-476` 的 64 线程面）。
// **`cap = core_threads - 1` 的那个 −1 是这条防线的本体，不得改成 `core_threads`。**
// 除数取 `g_parallel_sections`（真正处于并行段的帧数），**不是**在途帧数 —— 后者会把
// 「正在串行的帧」也计入分母，让 `F×(32/F)=32` 守恒、把收益精确抵消回 1.0×。
//
// `room` 还要扣掉**同步执行器的在飞块**（`intraop_inflight_blocks()`）：V2 一帧里叶子
// conv2d 走本执行器、复合算子内部（c2f/sppf）的 conv 仍走 `run_intraop_blocks`，两条
// 路径共用同一个池 ⇒ 只扣自己那一半会超订。这与方案「总量闸」的意图一致。
//
// ── 额度的**寿命与归属**（修复轮 P0-1 + 跨配置串味，强制）───────────────────
// 两个全局原子量（`g_cont_inflight` / `g_parallel_sections`）必须是**进程级**的：池是
// 进程里唯一的物理资源，C6 的总量闸只有全局才拦得住。但「一次授予」的寿命属于**某个
// 引擎实例**（算子内多线程能力属于引擎，不属于配置），而 `node idx` 是**每份
// NetworkConfig / 每份 DAG 各自的局部编号**。若额度只记在全局、归还时按全局当前值或
// 「重算一遍 want」，切换配置（demo 可切 office / office-old，引擎可被重新构造）就会：
//   ① 旧配置残余额度不归还 ⇒ 新配置一上来 `room ≈ 0` ⇒ 永不授予（P0-1 在跨配置维度的
//      放大形态）；
//   ② 归还挂到错误的对象上 ⇒ 新配置真实在飞的额度永不归还。
// 故：
//   · **授予即写凭据**：`group->granted` / `group->sections`（本块组的额度凭据）；
//   · **归还只读凭据**：`release_continuation_blocks(group)` 取 `granted.exchange(0)`，
//     禁止「重算 want」或「读全局当前值」；
//   · **归属靠 group->quota**：`intraop_quota_ledger` 是**引擎实例级**账本，授予/归还可
//     顺手结清它；实例析构时用余额闭合全局计数器并记诊断（`quota_leaked_on_destroy`）。
//   ⇒ 不串味：任何一次归还都只减「它自己那次授予」的量，且减的是授予它的那个实例的账。

#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "AI/neural_network/core/intraop_parallel.h"   // intraop_op_kind / intraop_block_fn

namespace AI::neural_network::core {

// ── 引擎实例级额度账本（修复轮：额度必须与「授予者」成对绑定）──────────────
// 为什么需要它（用户裁定，跨配置串味）：
//   `g_cont_inflight` / `g_parallel_sections` 必须是**进程级**的（池是进程里唯一的物理
//   资源，C6 的总量闸只有全局才拦得住）；但「一次授予」的寿命属于**某个引擎实例**，而
//   `node idx` 是**每份 NetworkConfig / 每份 DAG 各自的局部编号**。本库是配置驱动
//   （demo 可切 office / office-old，引擎可被重新构造）。若额度只在全局计数：
//     ① 旧配置残余额度不归还 ⇒ 新配置一上来 `room ≈ 0` ⇒ 永不授予（P0-1 的跨配置放大）；
//     ② 归还按 `node idx` 回查 ⇒ 命中新配置里同名下标的**另一个节点** ⇒ 还错对象。
// 故用「实例级账本 + 块组凭据」两件东西闭合归属：
//   · 授予时把 granted 与调用方的账本一起写进 `intraop_block_group`（凭据）；
//   · 归还只读凭据（`granted.exchange(0)`），**禁止**重算 want 或读全局当前值；
//   · 账本随引擎实例生死：析构时把余额结清并记诊断，残留绝不带进下一个配置。
// 作用域：一个 `ParallelInferenceEngine` 一个账本（`std::shared_ptr` 由引擎持有、块组
// 共享持有 ⇒ 块组活得比引擎久也不会悬空）。**不跨实例共享 ⇒ 不会串味。**
struct intraop_quota_ledger {
    std::atomic<int> blocks{0};      ///< 本实例已授予、尚未归还的块数
    std::atomic<int> sections{0};    ///< 本实例已登记、尚未注销的并行段数
    std::atomic<uint64_t> leaked{0}; ///< 析构时被迫结清的残留次数（诊断）
};

// 一帧一个节点的块组：**帧身份** + 块计数 + 额度凭据 + 完成回调。
// 用 shared_ptr 持有：最后一块所在的池线程负责触发 on_complete，必须活到那一刻。
struct intraop_block_group {
    /// 帧身份（引擎 `FrameState` 的 `shared_ptr<void>` 擦除形态）。本模块不解析它，
    /// 只保证「回调期间帧仍然活着」。取 shared_ptr 而**不用 TLS**：块任务跑在池线程上，
    /// 线程局部根本无法表达「我属于哪一帧」（方案 §6.5「帧隔离」）。
    /// ★ `on_complete` 闭包捕获的是**授予它的那个引擎**（`ParallelInferenceEngine*`）与
    ///   该帧，不依赖任何全局表按 `node idx` 解析 ⇒ 回调只会路由回授予者。
    std::shared_ptr<void> frame;

    int node = -1;                    ///< 节点索引（**每份 DAG 的局部编号**，只用于同一
                                      ///< 授予者内的诊断；绝不用于跨配置查表）
    int slot = -1;                    ///< RHI 帧槽（<0 = 不切换；CPU 路径恒 -1）
    int blocks = 1;                   ///< 本节点提交的块总数（= granted，见 P0-3 修复）
    std::atomic<int> remaining{0};     ///< 尚未收妥的块数（归零 ⇒ 触发完成）
    std::atomic<bool> failed{false};   ///< 块体自报失败（如 gemm 失败），不影响计数
    std::atomic<long long> submit_ns{0};  ///< 提交时刻（watchdog 计算超时用）

    // ── 额度凭据（P0-1 修复：归还只读这里）────────────────────────────────
    /// 本次授予的块数。`release_continuation_blocks` 用 `exchange(0)` 取走 ⇒ 同一凭据
    /// 归还恰好一次（重复归还取到 0 ⇒ 不动作，绝不会把别人的额度还掉）。
    std::atomic<int> granted{0};
    /// 授予者账本（可空 = 未绑定实例，仍会正确归还全局计数）。
    std::shared_ptr<intraop_quota_ledger> quota;

    // ── 收口归属（P0-2 修复：绝不在持算子守卫的线程上重取它）─────────────────
    /// 谁负责「块计数归零后的收口」。**只有把 `remaining` 递减到 0 的那个线程**才
    /// 可能是收口者（`fetch_sub` 只在一次里返回 1），故用一个原子声明所有权：
    ///   0 = 尚无归属；1 = 池线程（跑 `on_complete`）；2 = 调用线程（内联补跑）。
    /// 为什么必须这样而不是「调用线程先占位」：占用要么发生在派发之前（那时还不知道
    /// 会不会有提交失败，会把已经全部提交成功的正常路径误判成内联收口 ⇒ on_complete
    /// 永不触发 ⇒ 挂起），要么发生在派发之后（已提交的块可能在此之前就归零 ⇒ 池线程
    /// 收口，而调用线程又自己收一次 ⇒ 双重 finish）。故归属只能由**归零者**声明。
    std::atomic<int> finisher{0};

    /// 全部块收妥后（在**最后一块所在的那个线程**上）调用恰好一次。
    /// 必须在此做完全部输出交接（算子 finish + store）。
    /// ★ 调用者**不得**持有 `op_guards_[node]`（见上面的 inline_owner）。
    std::function<void()> on_complete;
};

// 提交结果（观测/决策用；调用方只在 `async()` 为真时可「不等待」）。
struct intraop_continuation_report {
    int requested = 1;      ///< 想要的块数
    int granted = 0;        ///< 实际拿到的在飞块额度
    int blocks = 1;         ///< 实际提交的块数（1 = 退同步）
    int inline_blocks = 0;  ///< 提交失败后**在调用线程内联补跑**的块数（防线 3）
    bool accepted = false;  ///< true = 块已提交，完成后会触发 on_complete
    /// true = **全部块都在调用线程内联跑完了**（一块都没交给池，或提交中途失败后全部
    /// 内联补跑）。此时 `on_complete` **不会被触发**（P0-2：调用线程正持算子守卫），
    /// 调用方必须自己做 finish + 交接 + 记账。
    bool completed_inline = false;

    /// 是否走了异步路径。false ⇒ 调用方**必须**自己把活干完（块体已内联跑过，或一块都
    /// 没交出去），绝不能等 on_complete。
    bool async() const { return accepted && blocks >= 2 && !completed_inline; }
};

// 授予后的**块数回写钩子**（P0-3 修复）：在任何块被提交/执行**之前**、在调用线程上
// 恰好调用一次，参数是最终授予的块数。用途：让块体上下文里的 `blocks` 与实际 `granted`
// 严格相等 —— 否则 `conv_col_block` 按 `ctx->blocks` 均分行单元，而执行器只跑
// `granted` 块 ⇒ 末块永不执行 ⇒ **输出被静默截断**。
using intraop_grant_fn = void (*)(void* ctx, int granted_blocks);

// 提交 `blocks` 个互不重叠的输出块，**不在本函数里等待**。
//
// @param group     块组（内部写入 blocks/slot/remaining/submit_ns/granted/quota）
// @param blocks    块数（<2 立即同步返回、不提交）
// @param hint      块体入口的线程局部 intra-op 提示（conv2d 恒 0：块内不再并行）
// @param kind      算子种类（观测用）
// @param fn        块体（纯写自有切片，不抛异常）
// @param ctx       块体上下文指针
// @param ctx_hold  上下文保活（块任务与 on_complete 共同持有；可为空）
// @param on_grant  **可选**：授予后、任何块被执行之前在本线程调用一次，把最终块数回写
//                  给块体上下文（P0-3：`ctx->blocks` 必须 == `granted`）。可空。
//
// @note 返回 `async()` 为真时唯一正确的收口方式是等 `on_complete`（引擎在 finish 之后、
//       complete_node_ 之前调 `release_continuation_blocks(group)` 归还额度）。
// @note 返回 `completed_inline == true` 时**已经全部跑完**（计数已归零）且
//       `on_complete` **不会被触发** —— 调用方（持守卫的线程）自己收口。
// @note 返回 `async() == false && completed_inline == false` 表示一块都没交给池、也没跑
//       （退同步，块数为 0 或 1）⇒ 调用方走原同步路径。三种出口互斥且穷尽。
intraop_continuation_report run_intraop_blocks_async(
    const std::shared_ptr<intraop_block_group>& group, int blocks, int hint,
    intraop_op_kind kind, intraop_block_fn fn, void* ctx, std::shared_ptr<void> ctx_hold,
    intraop_grant_fn on_grant = nullptr);

// ── 弹性份额（跨帧公平）──────────────────────────────────────────────────
// 在 `cap` 以内原子地拿到最多 `want` 块额度并**登记进入并行段**。
// @param ledger 授予者账本（可空）。非空时同一次成功里也记进该实例的账
//               ⇒ 实例析构能发现残留并结清，且跨配置不串味。
// @return 实际授予块数：`>=2` = 已进入并行段（必须配对 `release_continuation_blocks`）；
//         `0` = 未进入（调用方退同步）。
int acquire_continuation_blocks(int want, int cap,
                                const std::shared_ptr<intraop_quota_ledger>& ledger = nullptr);

// 归还额度并**注销并行段登记**（与 acquire 严格配对）。**必须在收妥之后调用**
// （方案 §6.6：`finish_node_` 里减，不是提交完就减，否则整个并行段不计入除数）。
//
// 只读凭据：取 `group->granted.exchange(0)` 作为归还量 —— **禁止**重算 want 或读全局
// 当前值。重复调用取到 0 ⇒ 不动作（不会误还别人的额度）。`group->quota` 非空时同步
// 结清该实例的账（跨配置不串味）。
void release_continuation_blocks(const std::shared_ptr<intraop_block_group>& group);

// 实例析构时的额度闭合：把该账本残留的块数/段数从全局计数器里结清，并记诊断。
// @return 被结清的块数（0 = 本来就没有残留）
void close_intraop_quota_ledger(const std::shared_ptr<intraop_quota_ledger>& ledger);

// 本进程「正真处于并行段」的帧数（弹性份额的除数）。
int continuation_parallel_sections();

// 本进程当前在飞块数 / 并行段数（诊断/断言用；与 get_..._stats 的峰值互补）。
int continuation_inflight_blocks();

// ── 观测面 ───────────────────────────────────────────────────────────────
struct intraop_continuation_stats {
    uint64_t submissions = 0;           ///< 成功走异步的节点数
    uint64_t blocked_pool_uninit = 0;   ///< 因池未初始化退同步（防线 1）
    uint64_t blocked_in_pool = 0;       ///< 因池任务上下文退同步（防线 2）
    uint64_t blocked_no_quota = 0;      ///< 因拿不到 >=2 块额度退同步（弹性份额）
    uint64_t inline_blocks = 0;         ///< 提交失败后内联补跑的块总数（防线 3）
    uint64_t inline_submit_failures = 0;///< 触发内联补跑的提交失败次数
    uint64_t watchdog_fires = 0;        ///< watchdog 触发次数（非 0 ⇒ 有挂起被诊断出来）
    int peak_inflight = 0;              ///< 在飞块数峰值（C6 判据：<= cap = 线程数-1）
    int peak_granted = 0;               ///< 单次授予块数峰值
    int peak_parallel_sections = 0;     ///< 同时在并行段的帧数峰值
    int inflight_now = 0;               ///< 快照时的在飞块数（P0-1 回归判据：收妥后回 0）
    int sections_now = 0;               ///< 快照时的并行段数（P0-1 回归判据：收妥后回 0）
    uint64_t quota_released = 0;        ///< 累计归还的块数（= 授予总量 ⇔ 无泄漏）
    uint64_t quota_leaked_on_destroy = 0;///< 实例析构时被迫结清的残留次数（0 = 寿命闭合）
    /// 进入「别人也在并行段」分摊分支（`others > 0`）的授予次数。
    /// ★ 方案 §6.5 硬门「跨帧公平必须实测」的**执行证据**：本计数为 0 ⇒ 该分支从未
    /// 跑过 ⇒ 跨帧公平**未验证**（只有 `sections_now == 1` 的单帧场景不算通过）。
    uint64_t split_grants = 0;
    /// 其中「分摊真的把授予量压到 `room` 以下」的次数（除数真正起作用的证据）。
    uint64_t split_limited = 0;
    /// 授予块数分布：`granted_hist[i]` = 授予恰好 i 块的次数（i >= 63 归一到 63）。
    /// 用途：采「每帧实际拿到块数」的分布，而不是只看峰值。
    uint64_t granted_hist[64] = {};
};

intraop_continuation_stats get_intraop_continuation_stats();
void reset_intraop_continuation_stats();

// watchdog 记账（引擎在 cv 超时时调用一次，只累加计数）
void note_continuation_watchdog_fire();

} // namespace AI::neural_network::core
