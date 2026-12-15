// test_intraop_scheduler.cpp - T4c「负载/规模感知的算子内并行宽度决策器」测试
//
// 覆盖（方案 §6 T4c 验收 + 交接词 §5 的硬性要求）：
// 1. **决策可复现与观测面**：feed 样本后 `decide_intraop` 的 grain / serial_ns /
//    save_ns / reject 字段，与 `note_intraop_decision` 后 `get_intraop_sched_stats()`
//    的计数（decisions / rejected_* / 拒绝原因分布 / last_* / 峰值）逐项断言。
// 2. **高负载削减**：`feed_load_sample` 高负载与 `set_frame_context(inflight > 1)`
//    两条路径都把 `width_budget` 压低，且 `peak_width_budget` 有记录。
// 3. **空闲恢复**：负载回落时 `load_effective` 用**瞬时值**（滑窗均值仍高也立刻把宽度
//    还回去）——「削减求稳 / 恢复求快」两条路径都用可造场景 + 确定性断言，不靠 sleep。
// 4. **小块判不值得**：@160 量级的小 `work_units` ⇒ reject 为 grain / not_worthwhile、
//    `reject_reason` 计数增加（这是修 2.7~5.9% 单帧延迟退步的根因证据）。
// 5. **hint <= 1 ⇒ decisions 不计**（V1 / 训练链零开销面，C1）。
// 6. **池任务内执行 ⇒ 决策层第一道闸判 blocks=1、回原单线程路径**：`in_pool_task`
//    拒绝计数 + `rejected_degraded==0`（不再「先判并行再退化」）+ 块执行器
//    `fallback_in_pool==0`/`parallel_calls==0`（根本没要求切块）+ 90s 看门狗防死锁。
//    T4d 修复轮起语义如此：池内并行执行不可用是决策的第一道闸，宽度由 T4c 决策器
//    统一给出（R13-(1)）；执行器层的池内退化防线（单线程内联、绝不提交+等待）由
//    T4b T4 用例 `test_intra_op_parallel` 直调 `run_intraop_blocks` 单独钉死。
// 7. **三算子走决策路径的逐位对拍**：conv2d / pooling(max+avg) / concat 各若干形状，
//    强制并行（feed 样本）后与 hint=1 单线程路径 memcmp 逐位一致。
// 8. **并发 decide/feed 多线程冒烟**：无竞争、计数守恒。
//
// 全部用 LCG 合成确定性数据，不依赖 res/ 任何资产；只跑 CPU，不碰 GPU / RHI。

#include "debug/test.hpp"

#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/pooling_operator.h"
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/core/gemm.h"
#include "AI/neural_network/core/intraop_parallel.h"
#include "AI/neural_network/core/intraop_scheduler.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/registry/builtin_registry.h"

#include "runtime/thread_pool.hpp"
#include "message/print.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

using namespace AI::neural_network;
namespace core = AI::neural_network::core;
namespace operators = AI::neural_network::operators;

namespace {

// ==============================================================================
// 工具
// ==============================================================================

// 确定性 LCG 张量（同一 seed 两次调用逐位相同）
Tensor make_tensor(const std::vector<size_t>& shape, uint32_t seed, float scale = 1.0f) {
    size_t total = 1;
    for (const size_t d : shape) total *= d;
    std::vector<float> data(total);
    uint32_t s = seed * 2654435761u + 12345u;
    for (size_t i = 0; i < total; ++i) {
        s = s * 1664525u + 1013904223u;
        data[i] = (static_cast<float>((s >> 8) & 0xFFFF) / 65535.0f - 0.5f) * 2.0f * scale;
    }
    return Tensor(shape, data);
}

// 确定性权重填充（算子内建参数）
void fill_params(operators::Conv2dOperator& op, uint32_t seed) {
    uint32_t s = seed * 2246822519u + 7u;
    for (auto* p : op.parameters()) {
        if (!p) continue;
        auto& v = p->value();
        for (size_t i = 0; i < v.size(); ++i) {
            s = s * 1664525u + 1013904223u;
            const float f = static_cast<float>((s >> 8) & 0xFFFF) / 65535.0f;
            v.data()[i] = (f - 0.5f) * 0.5f;
        }
    }
}

// 逐位一致（bitwise；比 ≤1e-5 更强，是 T4b/T4c 的对拍口径）
bool bitwise_equal(const Tensor& a, const Tensor& b) {
    if (a.size() != b.size()) return false;
    if (a.size() == 0) return true;
    return std::memcmp(static_cast<const void*>(a.data()),
                       static_cast<const void*>(b.data()),
                       a.size() * sizeof(float)) == 0;
}

// 最大绝对差（对拍报数用）
float max_abs_diff(const Tensor& a, const Tensor& b) {
    if (a.size() != b.size()) return -1.0f;
    float worst = 0.0f;
    for (size_t i = 0; i < a.size(); ++i) {
        const float cur = std::fabs(a.data()[i] - b.data()[i]);
        if (!(cur == cur)) return -1.0f;   // NaN
        if (cur > worst) worst = cur;
    }
    return worst;
}

// 确保线程池已初始化（无参 init() = 本机硬件并发数；幂等；绝不二次 init）
bool ensure_pool() {
    auto& pool = runtime::get_pool();
    if (!pool.is_initialized()) {
        pool.init();
    }
    return pool.is_initialized();
}

// 当前池核心线程数（决策器 width_budget 的分母）
int pool_threads() {
    auto& pool = runtime::get_pool();
    if (!pool.is_initialized()) return 0;
    const size_t n = pool.core_threads();
    return (n > 0) ? static_cast<int>(n) : 0;
}

// 在指定 intra-op 提示下执行一次 body（作用域析构后恢复线程原提示）
template <typename Fn>
void with_hint(int hint, Fn&& fn) {
    core::intraop_subtask_scope scope(hint);
    fn();
}

// 常用决策输入（工作量给足，保证 grain 不是瓶颈；预算断言在各用例里单独算）
core::intraop_work_desc make_desc(long long work, long long units, int hint) {
    core::intraop_work_desc wd;
    wd.kind = core::intraop_op_kind::conv2d;
    wd.work_units = work;
    wd.total_units = units;
    wd.hint = hint;
    return wd;
}

// 预算式的**测试侧镜像**（T2 起）：与 `intraop_scheduler.cpp` 的 decide_intraop ③ 逐字同式。
//   budget = clamp((池线程数 − load_effective) / max(1, 在途帧数), 1, hint)
// 刻意在测试里独立写一遍（而不是调用库内私有函数）：公式若被改动，这里会立刻对不上，
// 从而留下「契约变了」的证据。除法是整数除法（库内同为 int），故用 int 运算。
int expect_budget(int threads, double load_effective, int hint, int inflight_frames) {
    const int divisor = (inflight_frames > 1) ? inflight_frames : 1;
    int budget = threads - static_cast<int>(load_effective);
    if (budget < 0) budget = 0;
    budget /= divisor;
    if (budget > hint) budget = hint;
    if (budget < 1) budget = 1;
    return budget;
}

// ==============================================================================
// 带 90s 看门狗的执行器：池任务内调用算子；死锁时响亮退出（不挂住 CI）
// ==============================================================================
bool run_in_pool_task_with_watchdog(std::function<bool()> job, const char* tag) {
    auto& pool = runtime::get_pool();
    if (!pool.is_initialized()) return false;

    auto done = std::make_shared<std::atomic<bool>>(false);
    auto ok = std::make_shared<std::atomic<bool>>(false);
    std::mutex m;
    std::condition_variable cv;

    std::thread watchdog([&m, &cv, done, tag]() {
        std::unique_lock<std::mutex> lk(m);
        if (!cv.wait_for(lk, std::chrono::seconds(90),
                         [&] { return done->load(std::memory_order_acquire); })) {
            print(MES::_err, "<test_intraop_scheduler> {} 90s 未完成（疑似池内嵌套提交⇒死锁）",
                  tag);
            std::_Exit(3);
        }
    });

    {
        auto token = pool.submit([job, ok]() {
            ok->store(job(), std::memory_order_release);
        });
        token.get();
    }
    {
        std::lock_guard<std::mutex> lk(m);
        done->store(true, std::memory_order_release);
    }
    cv.notify_all();
    watchdog.join();
    return ok->load(std::memory_order_acquire);
}

// ==============================================================================
// 夹具：每个用例前清空决策器统计与三个滑窗（确定性复现），并复位帧上下文
// ==============================================================================
class sched_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        ensure_built_in_registered();
        ensure_pool();
        core::reset_intraop_op_stats();
        core::reset_intraop_sched_stats();
        core::set_frame_context(0, 0);
    }
    void tear_down() override {
        core::set_frame_context(0, 0);   // 线程局部上下文不得泄漏到下一个用例
    }
};

} // namespace

// ==============================================================================
// T1：决策字段可复现 + 观测面计数（feed 样本 → decide → note → stats）
// ==============================================================================

DEBUG_TEST_F(sched_fixture, decide_fields_and_stats_are_observable) {
    const auto tun = core::intraop_sched_tuning();
    const int threads = pool_threads();
    DEBUG_EXPECT_GE(threads, 2);

    // 确定性样本：单位成本 0.5 ns/单位、每次并行开销 20 µs
    core::feed_work_sample(core::intraop_op_kind::conv2d, 1000, 500);
    core::feed_overhead_sample(20000);

    const core::intraop_work_desc wd = make_desc(4000000, 64, 16);
    const core::intraop_decision d = core::decide_intraop(wd);

    // decide 是只读的：不写任何统计（只有 note/run 才记账）
    auto st = core::get_intraop_sched_stats();
    DEBUG_EXPECT_EQ(st.decisions, static_cast<uint64_t>(0));
    DEBUG_EXPECT_EQ(st.unit_samples, static_cast<uint64_t>(1));   // 只有 feed 计了 1 个样本
    DEBUG_EXPECT_EQ(st.overhead_samples, static_cast<uint64_t>(1));

    // ── 规模面 ──
    DEBUG_EXPECT_FLOAT_EQ(d.serial_ns, 4000000.0 * 0.5, 1e-6);   // 2 ms
    DEBUG_EXPECT_FLOAT_EQ(d.unit_cost_ns, 0.5, 1e-12);
    DEBUG_EXPECT_FLOAT_EQ(d.overhead_ns, 20000.0, 1e-9);
    const long long expect_grain = std::min<long long>(
        wd.total_units, static_cast<long long>(d.serial_ns / tun.min_block_work_ns));
    DEBUG_EXPECT_EQ(d.grain_blocks, static_cast<int>(expect_grain));
    DEBUG_EXPECT_GE(d.grain_blocks, 2);

    // ── 负载面（无帧上下文、滑窗只有 0 负载样本 ⇒ 有效负载 0）──
    DEBUG_EXPECT_EQ(d.load_instant, 0);
    DEBUG_EXPECT_FLOAT_EQ(d.load_effective, 0.0, 1e-12);
    DEBUG_EXPECT_EQ(d.width_budget, std::min(threads, wd.hint));

    // ── 块数与收益闸门 ──
    const int expect_blocks = static_cast<int>(std::min<long long>(
        {expect_grain, d.width_budget, wd.hint, wd.total_units}));
    DEBUG_EXPECT_EQ(d.blocks, expect_blocks);
    DEBUG_EXPECT_GE(d.blocks, 2);
    DEBUG_EXPECT_EQ(static_cast<int>(d.reject), static_cast<int>(core::intraop_reject::none));
    DEBUG_EXPECT_FLOAT_EQ(d.save_ns, d.serial_ns * (1.0 - 1.0 / d.blocks), 1e-6);
    DEBUG_EXPECT_TRUE(d.save_ns > tun.safety_factor * d.overhead_ns);

    // ── 记账 ──
    core::note_intraop_decision(d);
    st = core::get_intraop_sched_stats();
    DEBUG_EXPECT_EQ(st.decisions, static_cast<uint64_t>(1));
    DEBUG_EXPECT_EQ(st.load_samples, static_cast<uint64_t>(1));
    DEBUG_EXPECT_EQ(st.last_work_units, static_cast<long long>(4000000));
    DEBUG_EXPECT_EQ(st.last_blocks, d.blocks);
    DEBUG_EXPECT_FLOAT_EQ(st.last_serial_ns, d.serial_ns, 1e-6);
    DEBUG_EXPECT_FLOAT_EQ(st.last_save_ns, d.save_ns, 1e-6);
    DEBUG_EXPECT_FLOAT_EQ(st.last_overhead_ns, d.overhead_ns, 1e-9);
    DEBUG_EXPECT_EQ(st.peak_blocks, static_cast<uint64_t>(d.blocks));
    DEBUG_EXPECT_EQ(st.peak_width_budget, static_cast<uint64_t>(d.width_budget));
    DEBUG_EXPECT_EQ(st.rejected_calls, static_cast<uint64_t>(0));

    print(MES::_inf,
          "<test_intraop_scheduler> T1 决策字段：serial_ns={:.0f} grain={} blocks={} "
          "budget={} save_ns={:.0f} reject={}（stats: decisions={} peak_blocks={}）",
          d.serial_ns, d.grain_blocks, d.blocks, d.width_budget, d.save_ns,
          core::intraop_reject_name(d.reject),
          static_cast<unsigned long long>(st.decisions),
          static_cast<unsigned long long>(st.peak_blocks));
}

// ==============================================================================
// T2：小块判不值得（grain / not_worthwhile）—— 修 @160 退步的根因证据
// ==============================================================================

DEBUG_TEST_F(sched_fixture, small_work_is_rejected_as_grain_or_not_worthwhile) {
    const auto tun = core::intraop_sched_tuning();
    const int threads = pool_threads();

    // ① @160 量级的小层：serial ≈ 230 µs ⇒ 切不出 2 块（每块 < 150 µs 的最小工作量）
    core::intraop_work_desc small = make_desc(460800, 10, 8);
    const core::intraop_decision ds = core::decide_intraop(small);
    DEBUG_EXPECT_FLOAT_EQ(ds.serial_ns, 460800.0 * 0.5, 1e-6);   // 230.4 µs
    DEBUG_EXPECT_LT(ds.grain_blocks, 2);
    DEBUG_EXPECT_EQ(ds.blocks, 1);
    DEBUG_EXPECT_EQ(static_cast<int>(ds.reject), static_cast<int>(core::intraop_reject::grain));
    core::note_intraop_decision(ds);

    auto st = core::get_intraop_sched_stats();
    DEBUG_EXPECT_EQ(st.decisions, static_cast<uint64_t>(1));
    DEBUG_EXPECT_EQ(st.rejected_calls, static_cast<uint64_t>(1));
    DEBUG_EXPECT_EQ(st.reject_reason[static_cast<size_t>(core::intraop_reject::grain)],
                    static_cast<uint64_t>(1));
    DEBUG_EXPECT_EQ(static_cast<int>(st.last_reject),
                    static_cast<int>(core::intraop_reject::grain));
    DEBUG_EXPECT_EQ(st.peak_blocks, static_cast<uint64_t>(0));

    // ② 切得出块、但预计节省压不过实测开销 ⇒ not_worthwhile
    //    （收益闸门不通过时结果里 blocks 会被改写回 1，故断言 grain ≥ 2 + reject 原因）
    core::reset_intraop_sched_stats();
    core::feed_work_sample(core::intraop_op_kind::conv2d, 1000, 500);  // 0.5 ns/单位（避开 probe 档）
    core::feed_overhead_sample(1000000);   // 实测开销 1 ms（重负载下的派发+收割）
    core::intraop_work_desc mid = make_desc(1200000, 64, 16);   // serial = 600 µs
    const core::intraop_decision dm = core::decide_intraop(mid);
    DEBUG_EXPECT_FLOAT_EQ(dm.serial_ns, 600000.0, 1e-6);
    DEBUG_EXPECT_GE(dm.grain_blocks, 2);
    DEBUG_EXPECT_EQ(dm.blocks, 1);   // 收益闸门不通过 ⇒ 结果回写为不并行
    DEBUG_EXPECT_EQ(static_cast<int>(dm.reject),
                    static_cast<int>(core::intraop_reject::not_worthwhile));
    DEBUG_EXPECT_LE(dm.save_ns, tun.safety_factor * dm.overhead_ns);
    core::note_intraop_decision(dm);

    st = core::get_intraop_sched_stats();
    DEBUG_EXPECT_EQ(st.decisions, static_cast<uint64_t>(1));
    DEBUG_EXPECT_EQ(st.rejected_calls, static_cast<uint64_t>(1));
    DEBUG_EXPECT_EQ(st.reject_reason[static_cast<size_t>(core::intraop_reject::not_worthwhile)],
                    static_cast<uint64_t>(1));

    // ③ 负载把预算压到 1 ⇒ load_saturated（与 grain 分开计数，便于诊断）
    core::reset_intraop_sched_stats();
    core::set_frame_context(threads + 2, 0);   // 其它帧就把池占满
    core::intraop_work_desc big = make_desc(40000000, 64, 16);
    const core::intraop_decision dl = core::decide_intraop(big);
    DEBUG_EXPECT_EQ(dl.width_budget, 1);
    DEBUG_EXPECT_EQ(dl.blocks, 1);
    DEBUG_EXPECT_EQ(static_cast<int>(dl.reject),
                    static_cast<int>(core::intraop_reject::load_saturated));
    core::note_intraop_decision(dl);
    st = core::get_intraop_sched_stats();
    DEBUG_EXPECT_EQ(st.reject_reason[static_cast<size_t>(core::intraop_reject::load_saturated)],
                    static_cast<uint64_t>(1));

    print(MES::_inf,
          "<test_intraop_scheduler> T2 小块拒绝：grain(serial={:.0f}µs) / "
          "not_worthwhile(save={:.0f}µs ≤ safety×overhead={:.0f}µs) / load_saturated 三档齐",
          ds.serial_ns / 1000.0, dm.save_ns / 1000.0,
          tun.safety_factor * dm.overhead_ns / 1000.0);
}

// ==============================================================================
// T2b：冷启动常量下，T4b 那批形状的决策分布（诊断 + 手册数字来源）
//
// 不喂任何样本 ⇒ 全部用引导常量（conv/pool 0.5、concat 0.2 ns/单位；grain 150 µs；
// safety 1.8）。这些形状正是 T4b 静态阈值会切块的形状——T4c 下它们被判「不值得」，
// 这就是 @160 退步的根因证据；本用例把每个形状的 serial/grain/budget/save/reject 打出来。
// ==============================================================================

DEBUG_TEST_F(sched_fixture, default_tuning_decision_distribution_on_t4b_shapes) {
    struct Item {
        core::intraop_op_kind kind;
        long long work;
        long long units;
        const char* tag;
    };
    const std::vector<Item> items = {
        // conv2d：N*Hout 个行单元，work = MAC 数
        {core::intraop_op_kind::conv2d, 4718592, 32, "conv2d stride2 64→32（T4b 会切 4 块）"},
        {core::intraop_op_kind::conv2d, 1327104, 48, "conv2d batch=2 24→24（T4b 会切 2 块）"},
        {core::intraop_op_kind::conv2d, 8028160, 48, "conv2d 大特征图 96→48（T4b 会切 4 块）"},
        // pooling：输出行，work = 输出元素 × k*k
        {core::intraop_op_kind::pooling, 921600, 768, "pooling max k5s1p2 48→48（T4b 会切块）"},
        {core::intraop_op_kind::pooling, 819200, 512, "pooling avg k5s1p2 64→64（T4b 会切块）"},
        // concat：输出行，work = 输出元素
        {core::intraop_op_kind::concat, 131072, 128, "concat dim1 两输入 32x32（T4b 会切块）"},
        {core::intraop_op_kind::concat, 8192, 4, "concat dim3 两输入（T4b 会切块）"},
    };

    const auto tun = core::intraop_sched_tuning();
    const int threads = pool_threads();
    size_t parallel_count = 0;

    for (const auto& it : items) {
        // 探针前置：喂与冷启动常量**等值**的单线程成本样本，避开「单线程探针」
        // （本用例观察的是规模/开销判据，不是学习期那一跳）。
        core::feed_work_sample(it.kind, 1000,
                               it.kind == core::intraop_op_kind::concat ? 200 : 500);
        core::intraop_work_desc wd;
        wd.kind = it.kind;
        wd.work_units = it.work;
        wd.total_units = it.units;
        wd.hint = 16;
        const core::intraop_decision d = core::decide_intraop(wd);   // 只读，不记账
        if (d.parallel()) ++parallel_count;

        DEBUG_EXPECT_GT(d.serial_ns, 0.0);
        DEBUG_EXPECT_GE(d.blocks, 1);
        DEBUG_EXPECT_LE(d.blocks, 16);
        DEBUG_EXPECT_GE(d.grain_blocks, 1);

        print(MES::_inf,
              "<test_intraop_scheduler> T2b [{}] {}：work={} units={} serial={:.0f}ns "
              "grain={} budget={} blocks={} save={:.0f}ns overhead={:.0f}ns reject={}",
              core::intraop_op_kind::conv2d == it.kind
                  ? "conv2d"
                  : (core::intraop_op_kind::pooling == it.kind ? "pooling" : "concat"),
              it.tag, it.work, it.units, d.serial_ns, d.grain_blocks, d.width_budget,
              d.blocks, d.save_ns, d.overhead_ns, core::intraop_reject_name(d.reject));
    }

    print(MES::_inf,
          "<test_intraop_scheduler> T2b 汇总（冷启动常量、无样本、hint=16、池线程={}）："
          "{}/{} 个形状判并行",
          threads, parallel_count, items.size());
    // 本用例是「分布观测」：不预设并行/拒绝的偏好（各形状的结论以打印为准，
    // 同时也是手册 core/intraop_scheduler.md 的数字来源）。
    DEBUG_EXPECT_GT(items.size(), static_cast<size_t>(0));

    // 第二遍：把实测开销样本抬到 300 µs（Windows 池唤醒 + 派发/收割的典型量级）。
    // 这复现了 T4b 用例里的真实状态——conv2d 先并行过一次、滑窗里已有几百 µs 的
    // 开销样本后，pooling 那些 save 只有 204~307 µs 的形状就被收益闸门挡下
    // （not_worthwhile），concat 则在第一遍就已因 grain 被挡。
    core::feed_overhead_sample(300000);
    for (const auto& it : items) {
        core::intraop_work_desc wd;
        wd.kind = it.kind;
        wd.work_units = it.work;
        wd.total_units = it.units;
        wd.hint = 16;
        const core::intraop_decision d = core::decide_intraop(wd);
        print(MES::_inf,
              "<test_intraop_scheduler> T2b [oh=300µs] {}：save={:.0f}ns "
              "gate={:.0f}ns reject={}",
              it.tag, d.save_ns, 300000.0 * tun.safety_factor,
              core::intraop_reject_name(d.reject));
    }
}

// ==============================================================================
// T3：高负载削减（feed_load_sample 与 set_frame_context 两条路径）
// ==============================================================================

DEBUG_TEST_F(sched_fixture, high_load_compresses_width_budget) {
    const int threads = pool_threads();
    DEBUG_EXPECT_GE(threads, 2);
    const int hint = 64;   // > 任何可能的池线程数 ⇒ 预算不受 hint 封顶，只看负载
    const core::intraop_work_desc wd = make_desc(40000000, 64, hint);

    // 基线：无帧上下文、滑窗空 ⇒ 有效负载 0 ⇒ budget = 池线程数
    const core::intraop_decision base = core::decide_intraop(wd);
    DEBUG_EXPECT_EQ(base.load_instant, 0);
    DEBUG_EXPECT_EQ(base.width_budget, threads);

    // ① feed_load_sample 高负载 + 瞬时同样高 ⇒ 用**窗口均值**削减（削减求稳）
    for (int i = 0; i < 8; ++i) core::feed_load_sample(9);
    core::set_frame_context(4, 8);   // 瞬时 = (4-1) 帧 + 8 就绪节点 = 11
    const core::intraop_decision high = core::decide_intraop(wd);
    DEBUG_EXPECT_EQ(high.load_instant, 11);
    DEBUG_EXPECT_FLOAT_EQ(high.load_mean, 9.0, 1e-9);
    DEBUG_EXPECT_FLOAT_EQ(high.load_effective, 9.0, 1e-9);   // 瞬时 11 ≥ 均值 9 ⇒ ceil(9)
    // T2：预算改为「差额 ÷ 在途帧数」。此处 set_frame_context(4, …) ⇒ 在途 4 帧，
    // 除数 4（**含自己**口径，见 intraop_scheduler.cpp ③ 的口径注释）。
    DEBUG_EXPECT_EQ(high.inflight_frames, 4);
    DEBUG_EXPECT_EQ(high.width_budget, expect_budget(threads, 9.0, hint, 4));
    DEBUG_EXPECT_LT(high.width_budget, base.width_budget);

    // 记账：peak_width_budget 留下「负载真的把它压下来了」的证据
    core::note_intraop_decision(high);
    auto st = core::get_intraop_sched_stats();
    DEBUG_EXPECT_EQ(st.decisions, static_cast<uint64_t>(1));
    DEBUG_EXPECT_EQ(st.peak_width_budget, static_cast<uint64_t>(high.width_budget));

    // ② 只靠 set_frame_context(inflight > 1)（不喂任何样本）也能压低
    core::reset_intraop_sched_stats();
    core::set_frame_context(6, 4);   // 瞬时 = 5 + 4 = 9；滑窗刚清空 ⇒ 均值 = 瞬时
    const core::intraop_decision ctx = core::decide_intraop(wd);
    DEBUG_EXPECT_EQ(ctx.load_instant, 9);
    DEBUG_EXPECT_FLOAT_EQ(ctx.load_effective, 9.0, 1e-9);
    // T2：在途 6 帧 ⇒ 除数 6（含自己口径）
    DEBUG_EXPECT_EQ(ctx.inflight_frames, 6);
    DEBUG_EXPECT_EQ(ctx.width_budget, expect_budget(threads, 9.0, hint, 6));
    DEBUG_EXPECT_LT(ctx.width_budget, base.width_budget);

    core::note_intraop_decision(ctx);
    st = core::get_intraop_sched_stats();
    DEBUG_EXPECT_EQ(st.peak_width_budget, static_cast<uint64_t>(ctx.width_budget));

    print(MES::_inf,
          "<test_intraop_scheduler> T3 高负载削减：基线 budget={} → feed 路径 {}（effective=9）"
          " → 仅帧上下文路径 {}（effective=9），peak_width_budget={}",
          base.width_budget, high.width_budget, ctx.width_budget,
          static_cast<unsigned long long>(st.peak_width_budget));
}

// ==============================================================================
// T4：空闲恢复 —— 负载样本回落 ⇒ load_effective 用瞬时值、宽度立刻恢复
// ==============================================================================

DEBUG_TEST_F(sched_fixture, idle_load_recovers_immediately_from_instant) {
    const int threads = pool_threads();
    DEBUG_EXPECT_GE(threads, 2);
    const int hint = 64;
    const core::intraop_work_desc wd = make_desc(40000000, 64, hint);

    // 造高负载历史：滑窗均值 = 2
    for (int i = 0; i < 8; ++i) core::feed_load_sample(2);
    core::set_frame_context(3, 0);   // 瞬时 = 2（仍在高位）
    const core::intraop_decision hot = core::decide_intraop(wd);
    DEBUG_EXPECT_EQ(hot.load_instant, 2);
    DEBUG_EXPECT_FLOAT_EQ(hot.load_mean, 2.0, 1e-9);
    DEBUG_EXPECT_FLOAT_EQ(hot.load_effective, 2.0, 1e-9);
    // T2：在途 3 帧 ⇒ 除数 3（含自己口径）
    DEBUG_EXPECT_EQ(hot.inflight_frames, 3);
    DEBUG_EXPECT_EQ(hot.width_budget, expect_budget(threads, 2.0, hint, 3));

    // 负载立刻回落：滑窗均值仍是 2（历史未退），但有效负载取瞬时值 ⇒ 宽度马上还回去
    core::set_frame_context(0, 0);
    const core::intraop_decision idle = core::decide_intraop(wd);
    DEBUG_EXPECT_EQ(idle.load_instant, 0);
    DEBUG_EXPECT_FLOAT_EQ(idle.load_mean, 2.0, 1e-9);     // 均值仍是历史高位
    DEBUG_EXPECT_FLOAT_EQ(idle.load_effective, 0.0, 1e-9); // 有效负载 = 瞬时（恢复求快）
    // 无帧上下文 ⇒ 除数退化为 1 ⇒ 预算等于「池线程数」被 hint 封顶
    // （这正是 V1 走的路径：C1 的保命机制在测试里可见）
    DEBUG_EXPECT_EQ(idle.inflight_frames, 0);
    DEBUG_EXPECT_EQ(idle.width_budget, std::min(threads, hint));
    DEBUG_EXPECT_GT(idle.width_budget, hot.width_budget);

    // 反向：瞬时冲高到均值之上时仍按均值削减（不被单次尖峰带偏）
    for (int i = 0; i < 8; ++i) core::feed_load_sample(3);
    core::set_frame_context(10, 0);   // 瞬时 = 9
    const core::intraop_decision spike = core::decide_intraop(wd);
    DEBUG_EXPECT_EQ(spike.load_instant, 9);
    DEBUG_EXPECT_FLOAT_EQ(spike.load_effective, 3.0, 1e-9);   // ceil(均值 3)
    DEBUG_EXPECT_EQ(spike.inflight_frames, 10);
    DEBUG_EXPECT_EQ(spike.width_budget, expect_budget(threads, 3.0, hint, 10));

    print(MES::_inf,
          "<test_intraop_scheduler> T4 空闲恢复：高位 budget={}（mean=2）→ 回落 budget={} "
          "（mean 仍 2 但 effective=0）→ 尖峰 budget={}（effective=ceil(mean)=3）",
          hot.width_budget, idle.width_budget, spike.width_budget);
}

// ==============================================================================
// T5：hint <= 1 ⇒ decisions 不计（V1 / 训练链零开销面，C1）
// ==============================================================================

DEBUG_TEST_F(sched_fixture, hint_le_1_is_not_counted) {
    operators::Conv2dOperator conv(16, 32, 3, 1, 1);
    fill_params(conv, 991u);
    conv.set_training(false);
    const Tensor input = make_tensor({1, 16, 48, 48}, 5u);

    // ① hint = 0 / 1（V1、训练链、num_subtasks 缺省）：算子不问决策器，note 也不计
    with_hint(0, [&] {
        auto r = conv.forward(input);
        DEBUG_EXPECT_TRUE(r.ok());
    });
    with_hint(1, [&] {
        auto r = conv.forward(input);
        DEBUG_EXPECT_TRUE(r.ok());
    });
    auto st = core::get_intraop_sched_stats();
    DEBUG_EXPECT_EQ(st.decisions, static_cast<uint64_t>(0));
    DEBUG_EXPECT_EQ(st.load_samples, static_cast<uint64_t>(0));
    DEBUG_EXPECT_EQ(st.unit_samples, static_cast<uint64_t>(0));

    // ② 防御面：直接 note 一个默认构造（hint<=1）的决策同样不计、不加锁记账
    core::note_intraop_decision(core::intraop_decision{});
    st = core::get_intraop_sched_stats();
    DEBUG_EXPECT_EQ(st.decisions, static_cast<uint64_t>(0));
    DEBUG_EXPECT_EQ(st.load_samples, static_cast<uint64_t>(0));

    // ③ hint = 8：无论并行与否都必须计一次决策（观测面真的在看这条路径）
    with_hint(8, [&] {
        auto r = conv.forward(input);
        DEBUG_EXPECT_TRUE(r.ok());
    });
    st = core::get_intraop_sched_stats();
    DEBUG_EXPECT_GE(st.decisions, static_cast<uint64_t>(1));

    print(MES::_inf,
          "<test_intraop_scheduler> T5 零开销面：hint 0/1 与默认 sched 计数=0，hint=8 后 "
          "decisions={} rejected={} parallel={}",
          static_cast<unsigned long long>(st.decisions),
          static_cast<unsigned long long>(st.rejected_calls),
          static_cast<unsigned long long>(st.parallel_calls));
}

// ==============================================================================
// T6：池任务内执行 ⇒ 决策层第一道闸判 blocks=1（in_pool_task 拒绝不切块）+ 90s 看门狗
// ==============================================================================

DEBUG_TEST_F(sched_fixture, in_pool_task_degenerates_and_never_deadlocks) {
    operators::Conv2dOperator conv(16, 32, 3, 1, 1);
    fill_params(conv, 992u);
    conv.set_training(false);
    const Tensor input = make_tensor({1, 16, 48, 48}, 6u);

    Tensor ref;
    with_hint(1, [&] {
        auto r = conv.forward(input);
        if (r.ok()) ref = r.value();
    });
    DEBUG_EXPECT_TRUE(ref.size() > 0);

    core::reset_intraop_op_stats();
    core::reset_intraop_sched_stats();

    float worst = -1.0f;
    const bool ran = run_in_pool_task_with_watchdog([&]() -> bool {
        bool ok = true;
        // 池任务内以 hint=8 调用：池内并行执行不可用是决策第一道闸 ⇒ 决策器直接判
        // blocks=1、走原单线程路径（绝不「提交 + 同步等待」），结果与单线程参考一致。
        with_hint(8, [&] {
            auto r = conv.forward(input);
            if (!r.ok()) {
                ok = false;
                return;
            }
            worst = max_abs_diff(r.value(), ref);
            if (!(worst >= 0.0f && worst <= 1e-5f)) ok = false;
        });
        return ok;
    }, "T4c 池任务内调用");
    DEBUG_EXPECT_TRUE(ran);
    DEBUG_EXPECT_GE(worst, 0.0f);
    DEBUG_EXPECT_LE(worst, 1e-5f);

    // 决策面（T4d 修复轮语义）：hint>1 ⇒ 计数；池内第一道闸在**决策层**判不并行
    // ⇒ rejected_calls 与 reject_reason[in_pool_task] 由 note_intraop_decision 直接
    // 累加，rejected_degraded 恒 0 —— 不再存在「先判并行、再让块执行器退化」的旁路
    // （那条旁路会把名义宽度的切块开销塞进池内单线程执行，@160 实测 −25.8% 吞吐）。
    const auto st = core::get_intraop_sched_stats();
    DEBUG_EXPECT_GE(st.decisions, static_cast<uint64_t>(1));
    DEBUG_EXPECT_GT(st.rejected_calls, static_cast<uint64_t>(0));
    DEBUG_EXPECT_EQ(st.rejected_degraded, static_cast<uint64_t>(0));
    DEBUG_EXPECT_GT(st.reject_reason[static_cast<size_t>(core::intraop_reject::in_pool_task)],
                    static_cast<uint64_t>(0));
    DEBUG_EXPECT_EQ(st.parallel_calls, static_cast<uint64_t>(0));   // 池内绝不真并行

    // 块执行器面：决策 blocks=1 ⇒ 根本没要求切块（比旧断言更强的「不切块」证据）；
    // 执行器自己的池内死锁防线（单线程内联、绝不提交+等待）由 T4b T4 用例
    // test_intra_op_parallel::in_pool_task_degenerates_and_never_deadlocks 直调
    // run_intraop_blocks 钉死，不在本用例重复。
    const auto ops = core::get_intraop_op_stats(core::intraop_op_kind::conv2d);
    DEBUG_EXPECT_EQ(ops.fallback_in_pool, static_cast<uint64_t>(0));
    DEBUG_EXPECT_EQ(ops.parallel_calls, static_cast<uint64_t>(0));

    print(MES::_inf,
          "<test_intraop_scheduler> T6 池任务内：diff={:.3e}，"
          "sched rejected={} rejected_degraded=0 in_pool={} parallel_calls=0，"
          "op fallback_in_pool=0（决策层拦下，未切块、无嵌套提交）",
          static_cast<double>(worst),
          static_cast<unsigned long long>(st.rejected_calls),
          static_cast<unsigned long long>(
              st.reject_reason[static_cast<size_t>(core::intraop_reject::in_pool_task)]));
}

// ==============================================================================
// T7：三算子走决策路径的逐位对拍（强制并行 → 与 hint=1 单线程 memcmp 一致）
// ==============================================================================

DEBUG_TEST_F(sched_fixture, three_ops_bit_exact_through_decision_path) {
    const int threads = pool_threads();
    DEBUG_EXPECT_GE(threads, 2);

    // 强制并行的手段：喂一个偏大的单位成本样本（测试钩子），使这些形状的
    // serial_ns 足够过 grain 与收益闸门 ⇒ 决策必给 ≥2 块。每个形状喂一次，
    // 不依赖历史滑窗（用例间统计已被夹具清空）。
    auto force = [](core::intraop_op_kind kind) {
        core::feed_work_sample(kind, 1000, 100000);   // 0.1 µs/单位
    };

    size_t compared = 0;
    size_t bitwise_fail = 0;
    float worst_diff = 0.0f;

    // ── conv2d ──
    {
        struct Case { int ic, oc, k, s, p, hw, batch; };
        const std::vector<Case> cases = {
            {16, 32, 3, 1, 1, 48, 1},
            {8, 16, 3, 1, 1, 64, 1},
            {32, 64, 3, 2, 1, 96, 1},
        };
        for (const auto& c : cases) {
            operators::Conv2dOperator op(c.ic, c.oc, c.k, c.s, c.p);
            fill_params(op, 700u + static_cast<uint32_t>(c.hw));
            op.set_training(false);
            const Tensor input = make_tensor({static_cast<size_t>(c.batch),
                                              static_cast<size_t>(c.ic),
                                              static_cast<size_t>(c.hw),
                                              static_cast<size_t>(c.hw)},
                                             11u + static_cast<uint32_t>(c.hw));
            Tensor ref;
            with_hint(1, [&] {
                auto r = op.forward(input);
                DEBUG_EXPECT_TRUE(r.ok());
                if (r.ok()) ref = r.value();
            });
            DEBUG_EXPECT_TRUE(ref.size() > 0);
            if (ref.size() == 0) continue;

            for (const int hint : {4, 16}) {
                force(core::intraop_op_kind::conv2d);
                Tensor out;
                with_hint(hint, [&] {
                    auto r = op.forward(input);
                    DEBUG_EXPECT_TRUE(r.ok());
                    if (r.ok()) out = r.value();
                });
                DEBUG_EXPECT_EQ(out.size(), ref.size());
                const float d = max_abs_diff(out, ref);
                DEBUG_EXPECT_GE(d, 0.0f);
                DEBUG_EXPECT_LE(d, 1e-5f);
                if (!bitwise_equal(out, ref)) ++bitwise_fail;
                worst_diff = std::max(worst_diff, d);
                ++compared;
            }
            const auto ops = core::get_intraop_op_stats(core::intraop_op_kind::conv2d);
            DEBUG_EXPECT_GT(ops.parallel_calls, static_cast<uint64_t>(0));
            DEBUG_EXPECT_GE(ops.peak_blocks, static_cast<uint64_t>(2));
        }
    }

    // ── pooling（max + avg）──
    {
        struct Case { size_t c, k, s, p, hw; bool is_max; };
        const std::vector<Case> cases = {
            {8, 2, 2, 0, 64, true},
            {16, 3, 1, 1, 64, true},
            {16, 2, 2, 0, 96, false},
            {8, 3, 1, 1, 64, false},
        };
        for (const auto& c : cases) {
            std::unique_ptr<operators::MaxPoolOperator> max_op;
            std::unique_ptr<operators::AvgPoolOperator> avg_op;
            if (c.is_max) max_op = std::make_unique<operators::MaxPoolOperator>(c.k, c.s, c.p);
            else          avg_op = std::make_unique<operators::AvgPoolOperator>(c.k, c.s, c.p);
            const Tensor input = make_tensor({1, c.c, c.hw, c.hw},
                                             31u + static_cast<uint32_t>(c.hw));

            Tensor ref;
            with_hint(1, [&] {
                auto r = c.is_max ? max_op->forward(input) : avg_op->forward(input);
                DEBUG_EXPECT_TRUE(r.ok());
                if (r.ok()) ref = r.value();
            });
            DEBUG_EXPECT_TRUE(ref.size() > 0);
            if (ref.size() == 0) continue;

            for (const int hint : {4, 16}) {
                force(core::intraop_op_kind::pooling);
                Tensor out;
                with_hint(hint, [&] {
                    auto r = c.is_max ? max_op->forward(input) : avg_op->forward(input);
                    DEBUG_EXPECT_TRUE(r.ok());
                    if (r.ok()) out = r.value();
                });
                DEBUG_EXPECT_EQ(out.size(), ref.size());
                const float d = max_abs_diff(out, ref);
                DEBUG_EXPECT_GE(d, 0.0f);
                DEBUG_EXPECT_LE(d, 1e-5f);
                if (!bitwise_equal(out, ref)) ++bitwise_fail;
                worst_diff = std::max(worst_diff, d);
                ++compared;
            }
            const auto ops = core::get_intraop_op_stats(core::intraop_op_kind::pooling);
            DEBUG_EXPECT_GT(ops.parallel_calls, static_cast<uint64_t>(0));
            DEBUG_EXPECT_GE(ops.peak_blocks, static_cast<uint64_t>(2));
        }
    }

    // ── concat（dim=1/2/3、多输入、不等长切片）──
    {
        struct Case {
            int dim;
            std::vector<size_t> shape;   // 单个输入形状（dim 维由 split 覆盖）
            std::vector<size_t> split;
        };
        const std::vector<Case> cases = {
            {1, {1, 0, 32, 32}, {64, 64}},
            {1, {1, 0, 24, 24}, {8, 16, 32}},
            {2, {1, 8, 0, 64}, {64, 64}},
            {3, {1, 4, 32, 0}, {32, 32}},
        };
        for (const auto& c : cases) {
            std::vector<Tensor> inputs;
            inputs.reserve(c.split.size());
            for (size_t i = 0; i < c.split.size(); ++i) {
                std::vector<size_t> shape = c.shape;
                shape[static_cast<size_t>(c.dim)] = c.split[i];
                inputs.push_back(make_tensor(shape, 500u + static_cast<uint32_t>(i * 13 + c.dim)));
            }
            operators::ConcatOperator op(c.dim);

            Tensor ref;
            with_hint(1, [&] {
                auto r = op.forward_multi(inputs);
                DEBUG_EXPECT_TRUE(r.ok());
                if (r.ok()) ref = r.value();
            });
            DEBUG_EXPECT_TRUE(ref.size() > 0);
            if (ref.size() == 0) continue;

            for (const int hint : {4, 16}) {
                force(core::intraop_op_kind::concat);
                Tensor out;
                with_hint(hint, [&] {
                    auto r = op.forward_multi(inputs);
                    DEBUG_EXPECT_TRUE(r.ok());
                    if (r.ok()) out = r.value();
                });
                DEBUG_EXPECT_EQ(out.size(), ref.size());
                const float d = max_abs_diff(out, ref);
                DEBUG_EXPECT_GE(d, 0.0f);
                DEBUG_EXPECT_LE(d, 1e-5f);
                if (!bitwise_equal(out, ref)) ++bitwise_fail;
                worst_diff = std::max(worst_diff, d);
                ++compared;
            }
            const auto ops = core::get_intraop_op_stats(core::intraop_op_kind::concat);
            DEBUG_EXPECT_GT(ops.parallel_calls, static_cast<uint64_t>(0));
            DEBUG_EXPECT_GE(ops.peak_blocks, static_cast<uint64_t>(2));
        }
    }

    print(MES::_inf,
          "<test_intraop_scheduler> T7 三算子决策路径对拍：{} 次，最大绝对差={:.3e}，"
          "非逐位一致档数={}",
          compared, static_cast<double>(worst_diff), bitwise_fail);
    DEBUG_EXPECT_GT(compared, static_cast<size_t>(0));
    DEBUG_EXPECT_EQ(bitwise_fail, static_cast<size_t>(0));

    // 决策面自证：真的并行了（不是「全被拒绝」的假绿）
    const auto st = core::get_intraop_sched_stats();
    DEBUG_EXPECT_GT(st.parallel_calls, static_cast<uint64_t>(0));
    DEBUG_EXPECT_GE(st.peak_blocks, static_cast<uint64_t>(2));
    print(MES::_inf,
          "<test_intraop_scheduler> T7 决策统计：decisions={} parallel={} rejected={} "
          "peak_blocks={} peak_budget={}",
          static_cast<unsigned long long>(st.decisions),
          static_cast<unsigned long long>(st.parallel_calls),
          static_cast<unsigned long long>(st.rejected_calls),
          static_cast<unsigned long long>(st.peak_blocks),
          static_cast<unsigned long long>(st.peak_width_budget));
}

// ==============================================================================
// T8：并发 decide/feed 多线程冒烟 —— 无竞争、计数守恒
// ==============================================================================

DEBUG_TEST_F(sched_fixture, concurrent_decide_and_feed_are_conserved) {
    constexpr int kThreads = 4;
    constexpr int kIters = 200;

    std::atomic<int> failures{0};
    std::vector<std::thread> threads;
    threads.reserve(kThreads);
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&, t]() {
            for (int i = 0; i < kIters; ++i) {
                // 小块决策：必然 reject=grain ⇒ rejected_calls 与 reject_reason 可守恒断言
                const core::intraop_work_desc wd = make_desc(460800, 10, 8);
                const core::intraop_decision d = core::decide_intraop(wd);
                if (d.blocks != 1 ||
                    static_cast<int>(d.reject) !=
                        static_cast<int>(core::intraop_reject::grain)) {
                    failures.fetch_add(1, std::memory_order_relaxed);
                }
                core::note_intraop_decision(d);
                core::feed_work_sample(core::intraop_op_kind::conv2d, 1000, 500);
                core::feed_overhead_sample(20000);
                core::feed_load_sample(3);
                (void)t;
            }
        });
    }
    for (auto& th : threads) th.join();

    const auto st = core::get_intraop_sched_stats();
    const uint64_t expected = static_cast<uint64_t>(kThreads) * static_cast<uint64_t>(kIters);
    print(MES::_inf,
          "<test_intraop_scheduler> T8 并发冒烟：{} 线程 × {} 轮，failures={}，"
          "decisions={} rejected={} grain={} unit_samples={} overhead_samples={} "
          "load_samples={}",
          kThreads, kIters, failures.load(),
          static_cast<unsigned long long>(st.decisions),
          static_cast<unsigned long long>(st.rejected_calls),
          static_cast<unsigned long long>(
              st.reject_reason[static_cast<size_t>(core::intraop_reject::grain)]),
          static_cast<unsigned long long>(st.unit_samples),
          static_cast<unsigned long long>(st.overhead_samples),
          static_cast<unsigned long long>(st.load_samples));

    DEBUG_EXPECT_EQ(failures.load(), 0);
    DEBUG_EXPECT_EQ(st.decisions, expected);            // 每次 note 恰好一次
    DEBUG_EXPECT_EQ(st.rejected_calls, expected);       // 小块全拒
    DEBUG_EXPECT_EQ(st.reject_reason[static_cast<size_t>(core::intraop_reject::grain)],
                    expected);
    DEBUG_EXPECT_EQ(st.unit_samples, expected);         // 每次 feed_work_sample 恰好一格
    DEBUG_EXPECT_EQ(st.overhead_samples, expected);
    // load 样本 = note 里的决策负载 + feed_load_sample 各一次
    DEBUG_EXPECT_EQ(st.load_samples, expected * 2);
}

// main 入口
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    AI::neural_network::ensure_built_in_registered();
    return debug::test::run_all_tests();
}
