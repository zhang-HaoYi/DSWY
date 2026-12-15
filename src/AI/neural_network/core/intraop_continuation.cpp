// intraop_continuation.cpp - 算子内并行异步 continuation 执行器（T8 / S1-b）
//
// 设计、防线与公平机制见头文件；本文件只放「需要线程池与原子计数」的部分
// （与 intraop_parallel.cpp 同源：避免公共头把 runtime/thread_pool.hpp 拉进算子头，
//  也保证动态库下计数只有一份实例）。

#include "AI/neural_network/core/intraop_continuation.h"

#include "AI/neural_network/compute/dispatcher_slot_scope.h"
#include "AI/neural_network/core/gemm.h"              // intraop_subtask_scope
#include "AI/neural_network/core/intraop_scheduler.h" // intraop_inflight_blocks（总量闸扣减）
#include "AI/neural_network/core/intraop_parallel.h"  // intraop_op_kind

#include "runtime/thread_pool.hpp"
#include "message/print.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>

namespace AI::neural_network::core {

namespace {

// ── 弹性份额的两个全局量（方案 §6.6「跨帧公平」）──────────────────────────
// g_cont_inflight：continuation 执行器已授予、尚未回收的**在飞块数**。
//   硬门：恒 <= cap（cap = 池线程数 − 1），由 CAS 保证 ⇒ 恒有 worker 空闲 ⇒
//   永不触发 `thread_pool.cpp:475-476` 的 `try_expand_temp_thread`（64 线程面）。
std::atomic<int> g_cont_inflight{0};
// g_parallel_sections：**真正处于并行段**的帧数（除数）。只在「授予 >= 2 块」时 +1，
//   在 `release_continuation_blocks`（即收妥之后）−1。
//   为什么不能用引擎在途帧数当除数：串行段的帧也被计入分母 ⇒ F×(32/F)=32 守恒 ⇒
//   收益被精确抵消回 1.0×（方案 §6.5「等额除法抵消收益」）。
std::atomic<int> g_parallel_sections{0};

// ── 观测计数 ──
std::atomic<uint64_t> g_submissions{0};
std::atomic<uint64_t> g_blocked_pool_uninit{0};
std::atomic<uint64_t> g_blocked_in_pool{0};
std::atomic<uint64_t> g_blocked_no_quota{0};
std::atomic<uint64_t> g_inline_blocks{0};
std::atomic<uint64_t> g_inline_submit_failures{0};
std::atomic<uint64_t> g_watchdog_fires{0};
std::atomic<uint64_t> g_quota_released{0};         // P0-1：累计归还块数
std::atomic<uint64_t> g_quota_leaked_on_destroy{0};// 跨配置：实例析构时结清的残留次数
std::atomic<uint64_t> g_split_grants{0};           // others>0 分摊分支的执行次数
std::atomic<uint64_t> g_split_limited{0};          // 分摊真的压低了授予量的次数
std::atomic<uint64_t> g_granted_hist[64];          // 授予块数分布（每档一个原子）
std::atomic<int> g_peak_inflight{0};
std::atomic<int> g_peak_granted{0};
std::atomic<int> g_peak_parallel_sections{0};

inline void note_peak(std::atomic<int>& peak, int value) {
    int prev = peak.load(std::memory_order_relaxed);
    while (value > prev &&
           !peak.compare_exchange_weak(prev, value, std::memory_order_relaxed)) {
    }
}

// 池线程数（弹性份额的 cap 分母）。0 = 池不可用。
int pool_threads() {
    auto& pool = ::runtime::get_pool();
    if (!pool.is_initialized()) return 0;
    const size_t n = pool.core_threads();
    return (n > 0) ? static_cast<int>(n) : 0;
}

// 收妥一块：递减计数，归零则由「归零者」按已声明的归属收口。
// 调用方保证「一块恰好调用一次」。
//
// ── P0-2 修复（内联补跑自死锁）────────────────────────────────────────────
// 提交抛异常 / 池中途关闭时，剩余块在**调用线程**上内联补跑，而调用线程此刻正持
// `op_guards_[idx]`（非递归 `std::mutex`）。若某个**池线程**作为最后一块去调
// `on_complete`（回调里 `lock_guard` 重新取同一把守卫）⇒ 该池线程永久阻塞在守卫上，
// 而调用线程还会继续走同步路径 ⇒ 同一节点被收口两次（双重 finish + 双重记账）。
// 故归属必须**唯一且确定**：`group->finisher` 只在「谁先声明」时确定，而调用线程在
// 跑任何内联块**之前**就声明 2（见下面 run_intraop_blocks_async 的证明：未提交的块也
// 计入 `remaining` ⇒ 计数不可能在调用线程跑完内联块之前归零 ⇒ 声明一定先于归零）。
// 声明为 2 之后，池线程的归零者**只把计数送达 0、绝不回调**；由调用线程收口。
// 守卫**不得**改成递归锁 —— 那是把死锁藏起来，不是修掉它。
void complete_one_block(const std::shared_ptr<intraop_block_group>& group,
                        bool caller_thread) {
    if (group->remaining.fetch_sub(1, std::memory_order_acq_rel) != 1) return;

    if (caller_thread) {
        // 调用线程本身是归零者 ⇒ 它已经（或即将）自己收口，这里无事可做。
        group->finisher.store(2, std::memory_order_release);
        return;
    }
    // 池线程是归零者：只有在**没人**声明时才能收口（CAS 成功 = 归属归我）。
    int expected = 0;
    if (!group->finisher.compare_exchange_strong(expected, 1, std::memory_order_acq_rel)) {
        // 调用线程已声明内联收口（finisher==2）⇒ 绝不回调：
        // 它正持算子守卫，回调里的 lock_guard 会自死锁；且它会自己完成 finish。
        return;
    }
    if (group->on_complete) group->on_complete();
}

} // namespace

// ==============================================================================
// 弹性份额
// ==============================================================================
int acquire_continuation_blocks(int want, int cap,
                                const std::shared_ptr<intraop_quota_ledger>& ledger) {
    if (want <= 0 || cap <= 0) return 0;
    int cur = g_cont_inflight.load(std::memory_order_relaxed);
    for (;;) {
        // ── 总量闸：continuation 自己的在飞块 + 同步执行器的在飞块，合计不得超 cap ──
        // 同步那一半（`intraop_inflight_blocks()`）在 CAS 之外读：它是**别人**的账，
        // 读到偏小的值最多让本次多给额度 —— 故这里保守地把它全额扣掉；竞态只会让
        // 某一瞬间少给（退同步或缩块），不会超订。
        const int sync_busy = intraop_inflight_blocks();
        const int room = cap - cur - (sync_busy > 0 ? sync_busy : 0);
        if (room <= 0) return 0;                     // 池满：退同步（物理上限，保留）
        // ── 分母口径：`others` = 「除自己以外、当前**真正处于并行段**的帧数」──
        // ★ 这里**不能** `- 1`：自己那一次 `+1` 在下面 CAS 成功**之后**才做（见
        //   `fetch_add` 那一行），所以此刻 `g_parallel_sections` 里**还没有自己**。
        //   写 `- 1` 会把「恰好 1 个其它帧在并行段」的情况算成 0 ⇒ 不分摊 ⇒ 分摊
        //   阈值整体推迟一档（弱于方案 §6.6「别人真在并行就该分摊」的意图）。
        const int others = g_parallel_sections.load(std::memory_order_relaxed);
        int allow = room;
        if (others > 0) {
            // 只在别人**真的在并行段**时才分摊；下限 2，绝不退化成 1 块。
            // 分母 `others + 1` 是「共享这个池的并行帧数」（别人 + 即将进入的自己）。
            allow = std::min(allow, std::max(2, cap / (others + 1)));
        }
        const int g = std::min(want, allow);
        if (g < 2) return 0;                         // 拿不到 2 块 = 并行无意义，退同步
        if (g_cont_inflight.compare_exchange_weak(cur, cur + g,
                                                  std::memory_order_acq_rel)) {
            // 额度与「进入并行段」登记在同一次成功里完成，不留
            // 「CAS 成功→还没登记」的窗口（那窗口里别人看不见我 ⇒ 都可能吃满 cap）。
            const int secs = g_parallel_sections.fetch_add(1, std::memory_order_acq_rel) + 1;
            note_peak(g_peak_parallel_sections, secs);
            note_peak(g_peak_granted, g);
            note_peak(g_peak_inflight, cur + g);
            // ── 跨帧公平的**执行证据**（方案 §6.5 硬门：必须实测，不得假设）──
            if (others > 0) {
                g_split_grants.fetch_add(1, std::memory_order_relaxed);
                if (g < room) g_split_limited.fetch_add(1, std::memory_order_relaxed);
            }
            g_granted_hist[(g >= 63) ? 63 : g].fetch_add(1, std::memory_order_relaxed);
            // 记进**授予者实例**的账（跨配置不串味：账随实例生死，见 close_...）。
            if (ledger) {
                ledger->blocks.fetch_add(g, std::memory_order_relaxed);
                ledger->sections.fetch_add(1, std::memory_order_relaxed);
            }
            return g;
        }
        // CAS 失败：cur 已被刷新，重算额度再来
    }
}

void release_continuation_blocks(const std::shared_ptr<intraop_block_group>& group) {
    if (!group) return;
    // ★ 只读**凭据**：取走本次授予的量（重复调用取到 0 ⇒ 不动作）。
    //   禁止「重算 want」或「读全局当前值」—— 前者会还错量，后者会还掉别人的额度。
    const int n = group->granted.exchange(0, std::memory_order_acq_rel);
    if (n <= 0) return;

    const int secs = g_parallel_sections.fetch_sub(1, std::memory_order_acq_rel) - 1;
    (void)secs;
    int cur = g_cont_inflight.load(std::memory_order_relaxed);
    for (;;) {
        const int next = cur - n;
        const int clamped = (next < 0) ? 0 : next;   // 宁可少记，绝不让计数器变负
        if (g_cont_inflight.compare_exchange_weak(cur, clamped,
                                                  std::memory_order_acq_rel)) {
            break;
        }
    }
    if (group->quota) {
        group->quota->blocks.fetch_sub(n, std::memory_order_relaxed);
        group->quota->sections.fetch_sub(1, std::memory_order_relaxed);
    }
    g_quota_released.fetch_add(static_cast<uint64_t>(n), std::memory_order_relaxed);
}

void close_intraop_quota_ledger(const std::shared_ptr<intraop_quota_ledger>& ledger) {
    if (!ledger) return;
    // 把本实例的残留从**进程级**计数器里结清：全局计数器只服务物理池容量，实例死后
    // 不该继续被它占着（否则下一个配置一上来 room≈0 ⇒ 永不授予 = P0-1 的跨配置形态）。
    const int leaked_blocks = ledger->blocks.exchange(0, std::memory_order_acq_rel);
    const int leaked_sections = ledger->sections.exchange(0, std::memory_order_acq_rel);
    if (leaked_blocks <= 0 && leaked_sections <= 0) return;

    ledger->leaked.fetch_add(1, std::memory_order_relaxed);
    g_quota_leaked_on_destroy.fetch_add(1, std::memory_order_relaxed);

    if (leaked_sections > 0) {
        g_parallel_sections.fetch_sub(leaked_sections, std::memory_order_acq_rel);
    }
    if (leaked_blocks > 0) {
        int cur = g_cont_inflight.load(std::memory_order_relaxed);
        for (;;) {
            const int next = cur - leaked_blocks;
            const int clamped = (next < 0) ? 0 : next;
            if (g_cont_inflight.compare_exchange_weak(cur, clamped,
                                                      std::memory_order_acq_rel)) {
                break;
            }
        }
    }
    print(MES::_war,
          "<intraop_continuation> 引擎销毁时仍有续延额度未归还：blocks={} sections={}"
          "（已从全局计数器结清，计数 quota_leaked_on_destroy={}）。"
          "正常路径不应出现（on_complete 归还）；出现即为寿命缺陷，请查该实例的块组。",
          leaked_blocks, leaked_sections,
          static_cast<unsigned long long>(
              g_quota_leaked_on_destroy.load(std::memory_order_relaxed)));
}

int continuation_parallel_sections() {
    return g_parallel_sections.load(std::memory_order_relaxed);
}

int continuation_inflight_blocks() {
    return g_cont_inflight.load(std::memory_order_relaxed);
}

// ==============================================================================
// 提交
// ==============================================================================
intraop_continuation_report run_intraop_blocks_async(
    const std::shared_ptr<intraop_block_group>& group, int blocks, int hint,
    intraop_op_kind kind, intraop_block_fn fn, void* ctx, std::shared_ptr<void> ctx_hold,
    intraop_grant_fn on_grant) {

    (void)kind;
    intraop_continuation_report report;
    report.requested = (blocks > 0) ? blocks : 1;

    if (!group || !fn) {
        report.blocks = 1;
        return report;
    }
    if (blocks < 2) {
        // 块数不足：交给调用方走自己的同步路径（本函数不执行块体，避免与
        // `run_intraop_decided` 的退化语义重复/冲突）。
        report.blocks = 1;
        return report;
    }

    // ── 防线 2：池任务上下文 ⇒ 退同步（**绝不能删**，见头文件）──
    if (::runtime::in_pool_task()) {
        g_blocked_in_pool.fetch_add(1, std::memory_order_relaxed);
        report.blocks = 1;
        return report;
    }
    // ── 防线 1：池未初始化 ⇒ 退同步 ──
    auto& pool = ::runtime::get_pool();
    if (!pool.is_initialized()) {
        g_blocked_pool_uninit.fetch_add(1, std::memory_order_relaxed);
        report.blocks = 1;
        return report;
    }

    // ── 弹性份额：拿不到 >= 2 块 ⇒ 退同步 ──
    const int threads = pool_threads();
    const int cap = (threads > 1) ? (threads - 1) : 0;   // ★ −1 是 64 线程防线的本体
    const int granted = acquire_continuation_blocks(blocks, cap, group->quota);
    if (granted < 2) {
        g_blocked_no_quota.fetch_add(1, std::memory_order_relaxed);
        report.blocks = 1;
        return report;
    }

    // ── P0-3 修复：块数口径统一，且**先回写再派发** ──
    // 块体按 `ctx->blocks` 均分工作单元（`conv_col_block` 的 `units*b/blocks`），而执行器
    // 只跑 `granted` 块。若 `ctx->blocks` 仍留着决策器的 `want`，则 `granted < want` 时
    // **末段工作单元永不执行 ⇒ 输出被静默截断**（t10 因 granted==want==31 侥幸通过）。
    // 故在**任何块被提交/执行之前**、在调用线程上把 granted 回写进块体上下文 ——
    // 之后块体与执行器对「一共几块」的认知严格一致。
    const int total = granted;                 // 实际块数按拿到的额度收缩
    if (on_grant) on_grant(ctx, total);        // ⇒ ctx->blocks == total（唯一事实来源）
    group->blocks = total;
    group->granted.store(total, std::memory_order_release);
    report.granted = granted;
    report.blocks = total;
    report.accepted = true;
    group->submit_ns.store(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count(),
        std::memory_order_relaxed);
    group->remaining.store(total, std::memory_order_release);

    const int slot = group->slot;

    // ── 派发：全部块投池，调用线程**不干活、不等待** ──
    // 与 `run_intraop_blocks` 的根本差别（它投 1..N-1 并在调用线程跑块 0 后逐个 get()）。
    int b = 0;
    bool inline_taken = false;
    // 调用线程声明「内联收口归属」。**必须在跑任何内联块之前**做（见 complete_one_block
    // 的注释：声明晚于首次内联递减，就可能与池线程的归零者竞争 ⇒ 双重 finish）。
    auto claim_inline_finisher = [&group, &inline_taken]() {
        if (inline_taken) return;
        inline_taken = true;
        int expected = 0;
        if (!group->finisher.compare_exchange_strong(expected, 2,
                                                     std::memory_order_acq_rel)) {
            // expected 只会是 2（调用线程重复声明，幂等）或 1（池线程已收口 —— 按下面的
            // 计数论证，这需要 remaining 已归零，而未提交块也计入 remaining ⇒ 不可能
            // 发生在调用线程跑完内联块之前）。两种都不需要动作。
        }
    };
    for (; b < total; ++b) {
        // 循环内复查池状态：缩小「shut_down 已经开始」的窗口。**不是证明** ——
        // 真正的兜底是下面「提交失败/未提交即内联补跑」+ 引擎侧 watchdog。
        if (!pool.is_initialized()) break;
        bool submitted = true;
        try {
            pool.submit_lightweight(
                [group, b, hint, fn, ctx, ctx_hold, slot]() {
                    (void)ctx_hold;   // 仅保活
                    // 块任务入口重设两个 TLS（池 worker 看不到调用线程的值）：
                    core::intraop_subtask_scope inner_hint(hint);    // conv2d 恒 0
                    compute::dispatcher_slot_scope slot_scope(slot);  // RHI 帧槽（CPU 恒 -1）
                    fn(ctx, b, b + 1);
                    complete_one_block(group, /*caller_thread=*/false);
                });
        } catch (...) {
            submitted = false;
        }
        if (!submitted) {
            // ── 防线 3：提交期异常 ⇒ 本块在当前线程内联补跑 ──
            // `submit_lightweight` 的抛点都在「碰槽/入队」之前（`initialized_` 检查与
            // `submit_affinity` 的 P1 兜底）⇒ 本块肯定没被池接受 ⇒ 内联跑与池内执行
            // **互斥**，计数一次按块成功：不重不漏。
            g_inline_submit_failures.fetch_add(1, std::memory_order_relaxed);
            g_inline_blocks.fetch_add(1, std::memory_order_relaxed);
            report.inline_blocks += 1;
            // ★ P0-2：**在跑本块之前**声明内联收口归属（此后池线程的归零者不回调）。
            claim_inline_finisher();
            {
                core::intraop_subtask_scope inner_hint(hint);
                compute::dispatcher_slot_scope slot_scope(slot);
                fn(ctx, b, b + 1);
            }
            complete_one_block(group, /*caller_thread=*/true);
            ++b;   // 本块已补跑完毕
            break; // 池已不可用：后续块同样内联（走下面的收尾循环）
        }
    }

    // 因池关闭提前 break 而未提交的块：同样内联补跑，保证 `remaining` 必达 0。
    // ★ 这里必须按**提交进度 `b`** 判断还差哪些块，绝不能用 `total - remaining`：
    //   后者把「已被池线程跑完的块」也算成「未提交」，会对同一块重复执行。
    if (b < total) {
        // 循环因 `!pool.is_initialized()` 在**一块都没提交**之前就 break 的情形：
        // 同样要先声明收口归属（调用线程持守卫，不能让池线程回调 on_complete）。
        claim_inline_finisher();
        for (; b < total; ++b) {
            g_inline_blocks.fetch_add(1, std::memory_order_relaxed);
            report.inline_blocks += 1;
            {
                core::intraop_subtask_scope inner_hint(hint);
                compute::dispatcher_slot_scope slot_scope(slot);
                fn(ctx, b, b + 1);
            }
            complete_one_block(group, /*caller_thread=*/true);
        }
    }

    g_submissions.fetch_add(1, std::memory_order_relaxed);

    if (inline_taken) {
        // ── P0-2 收口：调用线程接管了最后几块 ⇒ `on_complete` **不会**被触发 ──
        // 已投池的块可能仍在飞（它们被池接受过，一定能跑完）。这里等它们递减到 0：
        // 等待发生在**帧驱动线程**上（判据已保证它不是池任务），且等的是「必然完成的
        // 已接受任务」⇒ 不会死锁；代价只发生在「提交失败」这条退化路径上。
        while (group->remaining.load(std::memory_order_acquire) > 0) {
            std::this_thread::yield();
        }
        report.completed_inline = true;
        report.accepted = false;   // 调用方自己 finish + 交接 + 记账（守卫仍在它手里）
        // 额度由调用方在**finish 之后**归还（引擎侧 completed_inline 分支），与异步
        // 分支同点：都要求「收妥之后」才还，不能提交完就还。
    }
    // 额度由**收妥方**归还（引擎在 finish 之后、complete_node_ 之前调
    // `release_continuation_blocks(group)`）：「提交完」不等于「跑完」，提前还额度会让
    // 别人看见池空而超订（方案 §6.6：`finish_node_` 里减，不是提交完就减）。
    return report;
}

// ==============================================================================
// 观测面
// ==============================================================================
intraop_continuation_stats get_intraop_continuation_stats() {
    intraop_continuation_stats s;
    s.submissions = g_submissions.load(std::memory_order_relaxed);
    s.blocked_pool_uninit = g_blocked_pool_uninit.load(std::memory_order_relaxed);
    s.blocked_in_pool = g_blocked_in_pool.load(std::memory_order_relaxed);
    s.blocked_no_quota = g_blocked_no_quota.load(std::memory_order_relaxed);
    s.inline_blocks = g_inline_blocks.load(std::memory_order_relaxed);
    s.inline_submit_failures = g_inline_submit_failures.load(std::memory_order_relaxed);
    s.watchdog_fires = g_watchdog_fires.load(std::memory_order_relaxed);
    s.quota_released = g_quota_released.load(std::memory_order_relaxed);
    s.quota_leaked_on_destroy = g_quota_leaked_on_destroy.load(std::memory_order_relaxed);
    s.inflight_now = g_cont_inflight.load(std::memory_order_relaxed);
    s.sections_now = g_parallel_sections.load(std::memory_order_relaxed);
    s.split_grants = g_split_grants.load(std::memory_order_relaxed);
    s.split_limited = g_split_limited.load(std::memory_order_relaxed);
    for (int i = 0; i < 64; ++i) {
        s.granted_hist[i] = g_granted_hist[i].load(std::memory_order_relaxed);
    }
    s.peak_inflight = g_peak_inflight.load(std::memory_order_relaxed);
    s.peak_granted = g_peak_granted.load(std::memory_order_relaxed);
    s.peak_parallel_sections = g_peak_parallel_sections.load(std::memory_order_relaxed);
    return s;
}

void reset_intraop_continuation_stats() {
    g_submissions.store(0, std::memory_order_relaxed);
    g_blocked_pool_uninit.store(0, std::memory_order_relaxed);
    g_blocked_in_pool.store(0, std::memory_order_relaxed);
    g_blocked_no_quota.store(0, std::memory_order_relaxed);
    g_inline_blocks.store(0, std::memory_order_relaxed);
    g_inline_submit_failures.store(0, std::memory_order_relaxed);
    g_watchdog_fires.store(0, std::memory_order_relaxed);
    g_quota_released.store(0, std::memory_order_relaxed);
    g_split_grants.store(0, std::memory_order_relaxed);
    g_split_limited.store(0, std::memory_order_relaxed);
    for (int i = 0; i < 64; ++i) g_granted_hist[i].store(0, std::memory_order_relaxed);
    // 注意：`g_quota_leaked_on_destroy` 与 `g_cont_inflight`/`g_parallel_sections`
    // **不在 reset 里归零** —— 它们是「当前真实占用」与「寿命缺陷」的进程级事实，
    // 强行抹平会掩盖泄漏（P0-1 正是被「看起来归零」掩盖过的形态）。
    g_peak_inflight.store(0, std::memory_order_relaxed);
    g_peak_granted.store(0, std::memory_order_relaxed);
    g_peak_parallel_sections.store(0, std::memory_order_relaxed);
}

void note_continuation_watchdog_fire() {
    g_watchdog_fires.fetch_add(1, std::memory_order_relaxed);
}

} // namespace AI::neural_network::core
