// test_intra_op_parallel.cpp - T4b 算子内多线程内核对拍与安全性测试
//
// 覆盖内容（方案 §6 T4b 质量门）：
// 1. **结果一致性**：conv2d / pooling（max + avg）/ concat 三类算子的算子内多线程内核
//    与单线程路径（num_subtasks = 0/1）逐元素比较 —— 要求 ≤1e-5，并**同时断言逐位一致**
//    （切分只改「谁算哪块」，不改任何输出元素内部的累加/扫描顺序，见各算子 .cpp 论证）。
// 2. **形状覆盖**：小/中/大特征图、多通道、多 batch、stride/padding 组合、1×1 卷积、
//    max/avg 两种池化、concat 的 dim=1/2/3 与多输入（含不等长切片）。
// 3. **并行档位覆盖**：hint = 0（关闭）/1（缺省单线程）/2/4/8/16，每个算子多档对拍。
// 4. **池任务内调用不崩不死锁**（两面，T4d 修复轮起分工）：
//    ① 生产路径面：在 `runtime::thread_pool` 的任务里以 hint>1 调 forward ——
//    决策器第一道闸判 blocks=1、回原单线程路径（不进块执行器、绝不并行）；
//    ② 块执行器直调面：在池任务里直接调 `run_intraop_blocks(blocks>=2)` ——
//    块执行器检测到 `in_pool_task()` 必须退化为单线程（不得嵌套「提交 + 等待」）。
//    两面都带 90s 看门狗，死锁即 `std::_Exit(3)` 而不是挂住 CI。
// 5. **观测计数自证**：`core::get_intraop_op_stats()` 证明「并行真的发生了」
//    （peak_blocks ≥ 2）与「池内退化真的被计入」（fallback_in_pool > 0，由 ② 的
//    执行器直调面提供——决策层收口后生产路径不再进执行器，见用例 T4 注释）。
// 6. **与 AssetSkip 语义无关**：全部用 LCG 合成确定性数据，不依赖 res/ 任何资产。
//
// 只跑 CPU，不碰 GPU / RHI（算子 forward 是纯 CPU 路径）。

#include "debug/test.hpp"

#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/pooling_operator.h"
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/core/gemm.h"
#include "AI/neural_network/core/intraop_parallel.h"
// T4c：切块数由 core::decide_intraop 决策（静态阈值已删）；用例用它的采样钩子
// （feed_work_sample / reset_intraop_sched_stats）把形状稳定推进决策并行路径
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
#include <random>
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

// 最大绝对差；形状不一致返回 false
bool max_abs_diff(const Tensor& a, const Tensor& b, float& diff_out) {
    if (a.size() != b.size()) return false;
    const auto& av = a.values();
    const auto& bv = b.values();
    float worst = 0.0f;
    for (size_t i = 0; i < av.size(); ++i) {
        const float cur = std::fabs(av[i] - bv[i]);
        if (!(cur == cur)) return false;   // NaN
        if (cur > worst) worst = cur;
    }
    diff_out = worst;
    return true;
}

// 逐位一致（bitwise；-0.0 与 +0.0 视为不同 ⇒ 比 == 更严）
bool bitwise_equal(const Tensor& a, const Tensor& b) {
    if (a.size() != b.size()) return false;
    if (a.size() == 0) return true;
    return std::memcmp(static_cast<const void*>(a.data()),
                       static_cast<const void*>(b.data()),
                       a.size() * sizeof(float)) == 0;
}

// 确保线程池已初始化（无参 init() = 本机硬件并发数；幂等；绝不二次 init）
bool ensure_pool() {
    auto& pool = runtime::get_pool();
    if (!pool.is_initialized()) {
        pool.init();
    }
    return pool.is_initialized();
}

// 在指定 intra-op 提示下执行一次 body（作用域析构后恢复线程原提示）
template <typename Fn>
void with_hint(int hint, Fn&& fn) {
    core::intraop_subtask_scope scope(hint);
    fn();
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
            print(MES::_err, "<test_intra_op_parallel> {} 90s 未完成（疑似池内嵌套提交⇒死锁）",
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
// 夹具
// ==============================================================================

class intraop_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        ensure_built_in_registered();
        ensure_pool();
        core::reset_intraop_op_stats();
    }
    void tear_down() override {}
};

// 并行档位表（0 = 关闭、1 = 缺省单线程、其余 = 声明多线程）
const std::vector<int> kHints = {0, 1, 2, 4, 8, 16};

} // namespace

// ==============================================================================
// T1：conv2d 算子内多线程内核 —— 单线程 vs 多档并行，逐位一致
// ==============================================================================

DEBUG_TEST_F(intraop_fixture, conv2d_intraop_matches_single_thread) {
    struct Case {
        size_t in_c, out_c, k, s, p, hw, batch;
        const char* tag;
    };
    const std::vector<Case> cases = {
        {3, 8, 3, 1, 1, 32, 1, "小特征图 32x32"},          // out 32x32 → 4 块（hint≥4）
        {16, 32, 3, 2, 1, 64, 1, "stride2 64→32"},          // out 32x32
        {8, 16, 1, 1, 0, 48, 1, "1x1 卷积（K=C）"},         // out 48x48
        {3, 4, 2, 2, 0, 8, 1, "极小图 8→4（切不出块⇒原路径）"},
        {8, 16, 3, 1, 1, 24, 2, "batch=2 多样本"},
        {16, 24, 3, 2, 1, 96, 1, "大特征图 96→48"},
        // ── T4 修复轮：**tail ≠ 0** 形状（末尾追加，不改上面 6 个既有形状）────────────
        // 既有 6 个形状的 out_spatial 为 1024/1024/2304/16/576/2304 —— 全是 16 的倍数
        // ⇒ tail = out_spatial % 16 == 0 ⇒ T4 新写的「尾部单列单元」块体（块列区间落在
        // j0 >= nvec 的那些列单元）在任何常驻用例里都**没被执行过**（441 只在实现轮的
        // 临时探针里出现过，探针已删）。以下三个形状专门覆盖它：
        //   · out_spatial = 441 = 21×21 ⇒ tail=9、nvec=432、ntiles=27、units=36；
        //   · out_spatial = 25 = 5×5   ⇒ tail=9、nvec=16、 ntiles=1、 units=10
        //     （tile 区极小的极端，块几乎全落在尾部单列上）；
        //   · out_spatial = 81 = 9×9   ⇒ tail=1、nvec=80、 ntiles=5、 units=6
        //     （**单列**尾单元——实现轮遗留风险里点名要压的「1 列块」形态）。
        // 三者都满足既有断言口径（hint 0/1/2/4/8/16 六档对拍、max_abs ≤1e-5 且逐位相等），
        // 并计入既有 `对拍 N 次` 汇总；喂单位成本样本 + 清空滑窗的手法与上面既有形状
        // 完全一致（同一处 `feed_work_sample`，不另发明机制）⇒ 稳进决策并行路径。
        {3, 8, 6, 1, 0, 26, 1, "tail=9：26→21（out_spatial=441）"},
        {3, 8, 3, 1, 1, 5, 1, "tail=9 小图：5→5（out_spatial=25）"},
        {4, 8, 3, 1, 1, 9, 1, "tail=1：9→9（out_spatial=81，单列尾单元）"},
    };

    float worst_diff = 0.0f;
    size_t compared = 0;
    size_t bitwise_fail = 0;

    for (const auto& c : cases) {
        operators::Conv2dOperator op(c.in_c, c.out_c, c.k, c.s, c.p);
        fill_params(op, 100u + static_cast<uint32_t>(c.hw));
        op.set_training(false);

        const Tensor input = make_tensor({c.batch, c.in_c, c.hw, c.hw}, 7u + static_cast<uint32_t>(c.hw));

        Tensor ref;
        with_hint(1, [&] {
            auto r = op.forward(input);
            DEBUG_EXPECT_TRUE(r.ok());
            if (r.ok()) ref = r.value();
        });
        DEBUG_EXPECT_TRUE(ref.size() > 0);
        if (ref.size() == 0) continue;

        float case_worst = 0.0f;
        // T4c 适配：切块数改由 core::decide_intraop 给出（旧静态阈值已删）。默认引导
        // 常量下这些形状会被判「不值得并行」，故每个形状进 hint 循环前用测试钩子喂一个
        // 单位成本样本并清空滑窗 ⇒ 本形状稳定走决策并行路径（逐位对拍必须真的在并行
        // 路径上跑才有意义）。hint 0/1 仍走原单线程路径，照常参与对拍。
        core::reset_intraop_sched_stats();
        core::feed_work_sample(core::intraop_op_kind::conv2d, 1000, 100000);
        for (const int hint : kHints) {
            Tensor out;
            with_hint(hint, [&] {
                auto r = op.forward(input);
                DEBUG_EXPECT_TRUE(r.ok());
                if (r.ok()) out = r.value();
            });
            DEBUG_EXPECT_TRUE(out.size() == ref.size());
            float d = 0.0f;
            DEBUG_EXPECT_TRUE(max_abs_diff(out, ref, d));
            DEBUG_EXPECT_LE(d, 1e-5f);
            if (!bitwise_equal(out, ref)) ++bitwise_fail;
            case_worst = std::max(case_worst, d);
            worst_diff = std::max(worst_diff, d);
            ++compared;
        }
        print(MES::_inf,
              "<test_intra_op_parallel> conv2d {}：in={}x{}x{} out={} k{}s{}p{}，"
              "hint 档 {} 个，最大绝对差={:.3e}",
              c.tag, c.batch, c.in_c, c.hw, c.out_c, c.k, c.s, c.p,
              kHints.size(), static_cast<double>(case_worst));
    }

    print(MES::_inf,
          "<test_intra_op_parallel> conv2d 汇总：对拍 {} 次，最大绝对差={:.3e}，"
          "非逐位一致的档数={}",
          compared, static_cast<double>(worst_diff), bitwise_fail);

    DEBUG_EXPECT_GT(compared, static_cast<size_t>(0));
    DEBUG_EXPECT_TRUE(worst_diff <= 1e-5f);
    DEBUG_EXPECT_EQ(bitwise_fail, static_cast<size_t>(0));   // 强于 ≤1e-5：逐位一致

    // 并行确实发生了（否则本用例没有覆盖意义）
    const auto st = core::get_intraop_op_stats(core::intraop_op_kind::conv2d);
    DEBUG_EXPECT_GT(st.parallel_calls, static_cast<uint64_t>(0));
    DEBUG_EXPECT_GE(st.peak_blocks, static_cast<uint64_t>(2));
    print(MES::_inf,
          "<test_intra_op_parallel> conv2d 统计：parallel_calls={} fallback_calls={} "
          "fallback_in_pool={} peak_blocks={}",
          st.parallel_calls, st.fallback_calls, st.fallback_in_pool, st.peak_blocks);
}

// ==============================================================================
// T2：pooling 算子内多线程内核 —— MaxPool / AvgPool，逐位一致（含 argmax 索引）
// ==============================================================================

DEBUG_TEST_F(intraop_fixture, pooling_intraop_matches_single_thread) {
    struct Case {
        size_t c, k, s, p, hw, batch;
        bool is_max;
        const char* tag;
    };
    const std::vector<Case> cases = {
        {8, 2, 2, 0, 64, 1, true, "max k2s2 64→32"},
        {4, 3, 1, 1, 32, 1, true, "max k3s1p1 32→32（重叠窗口）"},
        {16, 5, 1, 2, 48, 1, true, "max k5s1p2 48→48（SPPF 形态）"},
        {16, 2, 2, 0, 96, 1, false, "avg k2s2 96→48"},
        {8, 5, 1, 2, 64, 1, false, "avg k5s1p2 64→64"},
        {4, 3, 2, 1, 40, 2, false, "avg k3s2p1 batch=2"},
        {8, 2, 2, 0, 8, 1, true, "极小图 8→4（切不出块⇒原路径）"},
    };

    float worst_diff = 0.0f;
    size_t compared = 0;
    size_t bitwise_fail = 0;

    for (const auto& c : cases) {
        std::unique_ptr<operators::MaxPoolOperator> max_op;
        std::unique_ptr<operators::AvgPoolOperator> avg_op;
        if (c.is_max) max_op = std::make_unique<operators::MaxPoolOperator>(c.k, c.s, c.p);
        else          avg_op = std::make_unique<operators::AvgPoolOperator>(c.k, c.s, c.p);

        const Tensor input = make_tensor({c.batch, c.c, c.hw, c.hw}, 31u + static_cast<uint32_t>(c.hw));
        auto forward_once = [&](int hint) -> Tensor {
            Tensor out;
            with_hint(hint, [&] {
                auto r = c.is_max ? max_op->forward(input) : avg_op->forward(input);
                DEBUG_EXPECT_TRUE(r.ok());
                if (r.ok()) out = r.value();
            });
            return out;
        };

        const Tensor ref = forward_once(1);
        DEBUG_EXPECT_TRUE(ref.size() > 0);
        if (ref.size() == 0) continue;

        float case_worst = 0.0f;
        // T4c 适配：切块数由决策器给出（静态阈值已删）；喂单位成本样本 + 清空滑窗，
        // 让本形状稳定走决策并行路径（理由同 conv2d 用例的同名注释）。
        core::reset_intraop_sched_stats();
        core::feed_work_sample(core::intraop_op_kind::pooling, 1000, 100000);
        for (const int hint : kHints) {
            const Tensor out = forward_once(hint);
            float d = 0.0f;
            DEBUG_EXPECT_TRUE(out.size() == ref.size());
            DEBUG_EXPECT_TRUE(max_abs_diff(out, ref, d));
            DEBUG_EXPECT_LE(d, 1e-5f);
            if (!bitwise_equal(out, ref)) ++bitwise_fail;
            case_worst = std::max(case_worst, d);
            worst_diff = std::max(worst_diff, d);
            ++compared;
        }

        // MaxPool：并行前向记录的 argmax 索引必须与单线程一致 ⇒ 反向也逐位一致
        if (c.is_max) {
            const Tensor ref_fwd = forward_once(1);
            auto ref_bwd = max_op->backward(make_tensor(ref_fwd.shape(), 77u));
            const Tensor par_fwd = forward_once(8);
            auto par_bwd = max_op->backward(make_tensor(par_fwd.shape(), 77u));
            DEBUG_EXPECT_TRUE(ref_bwd.ok() && par_bwd.ok());
            if (ref_bwd.ok() && par_bwd.ok()) {
                float d = 0.0f;
                DEBUG_EXPECT_TRUE(max_abs_diff(par_bwd.value(), ref_bwd.value(), d));
                DEBUG_EXPECT_TRUE(bitwise_equal(par_bwd.value(), ref_bwd.value()));
                worst_diff = std::max(worst_diff, d);
                ++compared;
            }
        }

        print(MES::_inf,
              "<test_intra_op_parallel> pooling {}：batch={} C={} {}x{}，最大绝对差={:.3e}",
              c.tag, c.batch, c.c, c.hw, c.hw, static_cast<double>(case_worst));
    }

    print(MES::_inf,
          "<test_intra_op_parallel> pooling 汇总：对拍 {} 次，最大绝对差={:.3e}，"
          "非逐位一致的档数={}",
          compared, static_cast<double>(worst_diff), bitwise_fail);
    DEBUG_EXPECT_GT(compared, static_cast<size_t>(0));
    DEBUG_EXPECT_TRUE(worst_diff <= 1e-5f);
    DEBUG_EXPECT_EQ(bitwise_fail, static_cast<size_t>(0));

    const auto st = core::get_intraop_op_stats(core::intraop_op_kind::pooling);
    DEBUG_EXPECT_GT(st.parallel_calls, static_cast<uint64_t>(0));
    DEBUG_EXPECT_GE(st.peak_blocks, static_cast<uint64_t>(2));
    print(MES::_inf,
          "<test_intra_op_parallel> pooling 统计：parallel_calls={} fallback_calls={} "
          "fallback_in_pool={} peak_blocks={}",
          st.parallel_calls, st.fallback_calls, st.fallback_in_pool, st.peak_blocks);
}

// ==============================================================================
// T3：concat 算子内多线程内核 —— dim=1/2/3、多输入、不等长切片，逐位一致
// ==============================================================================

DEBUG_TEST_F(intraop_fixture, concat_intraop_matches_single_thread) {
    struct Case {
        int dim;
        std::vector<size_t> shape;   // 单个输入形状（dim 维由 split 覆盖）
        std::vector<size_t> split;   // 每个输入在 dim 维上的大小
        const char* tag;
    };
    const std::vector<Case> cases = {
        {1, {1, 0, 32, 32}, {64, 64}, "dim1 两输入等长 32x32"},
        {1, {1, 0, 24, 24}, {8, 16, 32}, "dim1 三输入不等长"},
        {2, {1, 8, 0, 64}, {64, 64}, "dim2 两输入 64 高"},
        {3, {1, 4, 32, 0}, {32, 32}, "dim3 两输入 32 宽"},
        {1, {2, 0, 16, 16}, {16, 48, 16, 32}, "dim1 batch=2 四输入"},
        {1, {1, 0, 8, 8}, {8, 8}, "极小图 8x8（切不出块⇒原路径）"},
    };

    float worst_diff = 0.0f;
    size_t compared = 0;
    size_t bitwise_fail = 0;

    for (const auto& c : cases) {
        std::vector<Tensor> inputs;
        inputs.reserve(c.split.size());
        for (size_t i = 0; i < c.split.size(); ++i) {
            std::vector<size_t> shape = c.shape;
            shape[static_cast<size_t>(c.dim)] = c.split[i];
            inputs.push_back(make_tensor(shape, 500u + static_cast<uint32_t>(i * 13 + c.dim)));
        }

        operators::ConcatOperator op(c.dim);
        auto forward_once = [&](int hint) -> Tensor {
            Tensor out;
            with_hint(hint, [&] {
                auto r = op.forward_multi(inputs);
                DEBUG_EXPECT_TRUE(r.ok());
                if (r.ok()) out = r.value();
            });
            return out;
        };

        const Tensor ref = forward_once(1);
        DEBUG_EXPECT_TRUE(ref.size() > 0);
        if (ref.size() == 0) continue;

        float case_worst = 0.0f;
        // T4c 适配：切块数由决策器给出（静态阈值已删）。concat 的默认单位成本是
        // 0.2 ns/元素，这批形状（≤131k 元素）serial 只有 1.6~26 µs ⇒ 必被判 grain；
        // 喂单位成本样本 + 清空滑窗后才能稳定走决策并行路径（理由同 conv2d 用例）。
        core::reset_intraop_sched_stats();
        core::feed_work_sample(core::intraop_op_kind::concat, 1000, 100000);
        for (const int hint : kHints) {
            const Tensor out = forward_once(hint);
            float d = 0.0f;
            DEBUG_EXPECT_TRUE(out.size() == ref.size());
            DEBUG_EXPECT_TRUE(max_abs_diff(out, ref, d));
            DEBUG_EXPECT_LE(d, 1e-5f);
            if (!bitwise_equal(out, ref)) ++bitwise_fail;
            case_worst = std::max(case_worst, d);
            worst_diff = std::max(worst_diff, d);
            ++compared;
        }
        print(MES::_inf,
              "<test_intra_op_parallel> concat {}：输入 {} 个，输出元素 {}，最大绝对差={:.3e}",
              c.tag, inputs.size(), ref.size(), static_cast<double>(case_worst));
    }

    print(MES::_inf,
          "<test_intra_op_parallel> concat 汇总：对拍 {} 次，最大绝对差={:.3e}，"
          "非逐位一致的档数={}",
          compared, static_cast<double>(worst_diff), bitwise_fail);
    DEBUG_EXPECT_GT(compared, static_cast<size_t>(0));
    DEBUG_EXPECT_TRUE(worst_diff <= 1e-5f);
    DEBUG_EXPECT_EQ(bitwise_fail, static_cast<size_t>(0));

    const auto st = core::get_intraop_op_stats(core::intraop_op_kind::concat);
    DEBUG_EXPECT_GT(st.parallel_calls, static_cast<uint64_t>(0));
    DEBUG_EXPECT_GE(st.peak_blocks, static_cast<uint64_t>(2));
    print(MES::_inf,
          "<test_intra_op_parallel> concat 统计：parallel_calls={} fallback_calls={} "
          "fallback_in_pool={} peak_blocks={}",
          st.parallel_calls, st.fallback_calls, st.fallback_in_pool, st.peak_blocks);
}

// ==============================================================================
// T4：池任务内调用（in_pool_task）—— 不崩、不死锁、结果一致、退化被计数
//
// 这是硬约束的运行时证据，T4d 修复轮起分两面（缺一不可）：
//   ① 生产路径面：池任务内 hint=8 调三个算子 —— 决策器第一道闸判 blocks=1 ⇒
//      回原单线程路径、根本不进块执行器（fallback_in_pool==0、parallel_calls==0）；
//   ② 块执行器直调面：池任务内直接调 run_intraop_blocks(8) —— 执行器在池任务
//      上下文内**必须**退化为单线程（reason=in_pool_task、fallback_in_pool 计入、
//      块体全量跑完）。若有人把执行器改成「提交 + 同步等待」，worker 会等自己派发的
//      任务 ⇒ 看门狗 90s 后 _Exit(3)。
// 决策面（in_pool_task 拒绝计数）由 test_intraop_scheduler T6 单独钉死。
// ==============================================================================

DEBUG_TEST_F(intraop_fixture, in_pool_task_degenerates_and_never_deadlocks) {
    // 三个算子各准备一份参考输出（调用线程内、单线程 hint=1）
    operators::Conv2dOperator conv(16, 32, 3, 1, 1);
    fill_params(conv, 999u);
    conv.set_training(false);
    const Tensor conv_in = make_tensor({1, 16, 48, 48}, 11u);
    Tensor conv_ref;
    with_hint(1, [&] {
        auto r = conv.forward(conv_in);
        if (r.ok()) conv_ref = r.value();
    });
    DEBUG_EXPECT_TRUE(conv_ref.size() > 0);

    operators::MaxPoolOperator maxpool(3, 1, 1);
    const Tensor pool_in = make_tensor({8, 48, 48}, 12u);
    Tensor pool_ref;
    with_hint(1, [&] {
        auto r = maxpool.forward(pool_in);
        if (r.ok()) pool_ref = r.value();
    });
    DEBUG_EXPECT_TRUE(pool_ref.size() > 0);

    operators::ConcatOperator concat(1);
    std::vector<Tensor> concat_in = {make_tensor({1, 32, 32, 32}, 13u),
                                     make_tensor({1, 32, 32, 32}, 14u)};
    Tensor concat_ref;
    with_hint(1, [&] {
        auto r = concat.forward_multi(concat_in);
        if (r.ok()) concat_ref = r.value();
    });
    DEBUG_EXPECT_TRUE(concat_ref.size() > 0);

    core::reset_intraop_op_stats();

    // ── ① 池任务内以 hint=8 调用三个算子（T4d 修复轮：决策层拦下 ⇒ 回原单线程路径）──
    float conv_diff = -1.0f, pool_diff = -1.0f, concat_diff = -1.0f;
    const bool ran = run_in_pool_task_with_watchdog([&]() -> bool {
        bool ok = true;
        with_hint(8, [&] {
            auto rc = conv.forward(conv_in);
            if (!rc.ok() || !max_abs_diff(rc.value(), conv_ref, conv_diff)) ok = false;
            auto rp = maxpool.forward(pool_in);
            if (!rp.ok() || !max_abs_diff(rp.value(), pool_ref, pool_diff)) ok = false;
            auto rk = concat.forward_multi(concat_in);
            if (!rk.ok() || !max_abs_diff(rk.value(), concat_ref, concat_diff)) ok = false;
        });
        return ok;
    }, "T4 池任务内调用");
    DEBUG_EXPECT_TRUE(ran);

    // 结果一致（退化只改「串行还是并行」，不改数值）
    DEBUG_EXPECT_GE(conv_diff, 0.0f);
    DEBUG_EXPECT_LE(conv_diff, 1e-5f);
    DEBUG_EXPECT_GE(pool_diff, 0.0f);
    DEBUG_EXPECT_LE(pool_diff, 1e-5f);
    DEBUG_EXPECT_GE(concat_diff, 0.0f);
    DEBUG_EXPECT_LE(concat_diff, 1e-5f);

    // ① 生产路径面：池内 hint=8 由决策器第一道闸拦下（blocks=1 ⇒ 不进块执行器）
    const auto sc = core::get_intraop_op_stats(core::intraop_op_kind::conv2d);
    const auto sp = core::get_intraop_op_stats(core::intraop_op_kind::pooling);
    const auto sk = core::get_intraop_op_stats(core::intraop_op_kind::concat);
    DEBUG_EXPECT_EQ(sc.fallback_in_pool, static_cast<uint64_t>(0));
    DEBUG_EXPECT_EQ(sp.fallback_in_pool, static_cast<uint64_t>(0));
    DEBUG_EXPECT_EQ(sk.fallback_in_pool, static_cast<uint64_t>(0));
    DEBUG_EXPECT_EQ(sc.parallel_calls, static_cast<uint64_t>(0));   // 池内绝不并行
    DEBUG_EXPECT_EQ(sp.parallel_calls, static_cast<uint64_t>(0));
    DEBUG_EXPECT_EQ(sk.parallel_calls, static_cast<uint64_t>(0));

    // ② 块执行器直调面：池任务内直接调 run_intraop_blocks(8) —— T4b 硬约束的运行时
    //    证据（决策层收口后，执行器的池内防线只服务直接调用方，覆盖不丢）：
    //    必须退化为单线程内联、fallback_in_pool 计入、全部块在调用线程各跑一次。
    constexpr int kRawBlocks = 8;
    std::vector<int> out_c(kRawBlocks, 0), out_p(kRawBlocks, 0), out_k(kRawBlocks, 0);
    auto raw_body = [](void* raw, int begin, int end) {
        auto* v = static_cast<std::vector<int>*>(raw);
        for (int b = begin; b < end; ++b) (*v)[static_cast<size_t>(b)] = b + 1;
    };
    core::intraop_run_report rep_c, rep_p, rep_k;
    const bool ran_direct = run_in_pool_task_with_watchdog([&]() -> bool {
        rep_c = core::run_intraop_blocks(kRawBlocks, 0, core::intraop_op_kind::conv2d,
                                         raw_body, &out_c);
        rep_p = core::run_intraop_blocks(kRawBlocks, 0, core::intraop_op_kind::pooling,
                                         raw_body, &out_p);
        rep_k = core::run_intraop_blocks(kRawBlocks, 0, core::intraop_op_kind::concat,
                                         raw_body, &out_k);
        return true;
    }, "T4 池任务内直调块执行器");
    DEBUG_EXPECT_TRUE(ran_direct);
    DEBUG_EXPECT_EQ(static_cast<int>(rep_c.reason),
                    static_cast<int>(core::intraop_fallback::in_pool_task));
    DEBUG_EXPECT_EQ(static_cast<int>(rep_p.reason),
                    static_cast<int>(core::intraop_fallback::in_pool_task));
    DEBUG_EXPECT_EQ(static_cast<int>(rep_k.reason),
                    static_cast<int>(core::intraop_fallback::in_pool_task));
    DEBUG_EXPECT_EQ(rep_c.blocks, 1);
    DEBUG_EXPECT_EQ(rep_p.blocks, 1);
    DEBUG_EXPECT_EQ(rep_k.blocks, 1);
    for (int b = 0; b < kRawBlocks; ++b) {
        DEBUG_EXPECT_EQ(out_c[static_cast<size_t>(b)], b + 1);   // 块体一个不漏
        DEBUG_EXPECT_EQ(out_p[static_cast<size_t>(b)], b + 1);
        DEBUG_EXPECT_EQ(out_k[static_cast<size_t>(b)], b + 1);
    }
    const auto sc2 = core::get_intraop_op_stats(core::intraop_op_kind::conv2d);
    const auto sp2 = core::get_intraop_op_stats(core::intraop_op_kind::pooling);
    const auto sk2 = core::get_intraop_op_stats(core::intraop_op_kind::concat);
    DEBUG_EXPECT_GT(sc2.fallback_in_pool, static_cast<uint64_t>(0));
    DEBUG_EXPECT_GT(sp2.fallback_in_pool, static_cast<uint64_t>(0));
    DEBUG_EXPECT_GT(sk2.fallback_in_pool, static_cast<uint64_t>(0));
    DEBUG_EXPECT_EQ(sc2.parallel_calls, static_cast<uint64_t>(0));   // 池内绝不并行
    DEBUG_EXPECT_EQ(sp2.parallel_calls, static_cast<uint64_t>(0));
    DEBUG_EXPECT_EQ(sk2.parallel_calls, static_cast<uint64_t>(0));

    print(MES::_inf,
          "<test_intra_op_parallel> T4 池任务内调用：conv_diff={:.3e} pool_diff={:.3e} "
          "concat_diff={:.3e}；①生产路径 fallback_in_pool=0（决策层拦下）"
          "②执行器直调 reason={} blocks={} 计入 conv={}/pooling={}/concat={}"
          "（0 次并行 ⇒ 无嵌套提交）",
          static_cast<double>(conv_diff), static_cast<double>(pool_diff),
          static_cast<double>(concat_diff), core::intraop_fallback_name(rep_c.reason),
          rep_c.blocks, sc2.fallback_in_pool, sp2.fallback_in_pool, sk2.fallback_in_pool);
}

// ==============================================================================
// T5：多线程并发调用的正确性 —— 多个调用线程各自并行（不同算子实例）
//
// 覆盖「块执行器可被多个调用线程同时使用」：每线程自己的算子实例 + 自己的 hint，
// 输出与单线程基线逐位一致、无异常、无死锁。
// ==============================================================================

DEBUG_TEST_F(intraop_fixture, concurrent_callers_each_parallel_are_correct) {
    constexpr int kThreads = 4;
    constexpr int kIters = 3;

    operators::Conv2dOperator conv(8, 16, 3, 1, 1);
    fill_params(conv, 4242u);
    conv.set_training(false);
    const Tensor input = make_tensor({1, 8, 32, 32}, 21u);

    Tensor ref;
    with_hint(1, [&] {
        auto r = conv.forward(input);
        if (r.ok()) ref = r.value();
    });
    DEBUG_EXPECT_TRUE(ref.size() > 0);
    if (ref.size() == 0) return;

    std::atomic<int> failures{0};
    std::atomic<float> worst{0.0f};
    std::vector<std::thread> threads;
    threads.reserve(kThreads);
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&, t]() {
            operators::Conv2dOperator local(8, 16, 3, 1, 1);
            fill_params(local, 4242u);   // 与基线同权
            local.set_training(false);
            const int hint = 2 + 2 * t;  // 2/4/6/8
            for (int it = 0; it < kIters; ++it) {
                with_hint(hint, [&] {
                    auto r = local.forward(input);
                    float d = -1.0f;
                    if (!r.ok() || !max_abs_diff(r.value(), ref, d) || d > 1e-5f) {
                        failures.fetch_add(1, std::memory_order_relaxed);
                    } else if (d > worst.load(std::memory_order_relaxed)) {
                        worst.store(d, std::memory_order_relaxed);
                    }
                });
            }
        });
    }
    for (auto& th : threads) th.join();

    print(MES::_inf,
          "<test_intra_op_parallel> T5 并发调用：{} 线程 × {} 轮，失败={}，最大绝对差={:.3e}",
          kThreads, kIters, failures.load(), static_cast<double>(worst.load()));
    DEBUG_EXPECT_EQ(failures.load(), 0);
}

// main 入口
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    AI::neural_network::ensure_built_in_registered();
    return debug::test::run_all_tests();
}
