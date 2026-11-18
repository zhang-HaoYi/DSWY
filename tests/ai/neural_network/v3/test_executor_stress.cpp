// test_executor_stress.cpp - T4 门 2/5：64 节点 × 3 帧压力（无饥饿 + 位级一致 + 重复一致）
//
// 口径（方案 §9.4，2026-11-15 修复轮修正公式；线程池 init 口径不动）：
// - 计划为手工构造的 64 节点独立 DAG（每节点 1 块、确定性测试算子，单块耗时固定
//   spin_ms），3 帧同时在途（max_inflight=3）提交；
// - 无饥饿：完成时间 ≈ ceil(总块数 / 池线程数) × 块耗时（允许 ±20%，另打印实测比值）。
//   池的线程数有区间：allow_expand=true 时 worker 数在 [core_threads, max_threads]
//   之间伸缩，因此「±20%」按两条口径同时断言（不靠改池参数凑 ideal）：
//     · 上界（防饥饿）：ratio_upper = actual / ideal(core_threads) ≤ 1.20
//       —— 池至少以核心线程数工作，慢于该理想值 20% 即视为饥饿；
//     · 下界（防测量失真）：ratio_lower = actual / ideal(max_threads) ≥ 0.80
//       —— 即使全部 max_threads 个 worker 都参与，也不可能快过这个理想值，
//          实测快于其 80% 说明口径/计时失真（不是真实并行收益）。
//   两条 ideal 只在**测试公式**里计算，线程池 init/max_threads/allow_expand 一律不动；
// - 结果位级一致：每帧输出与参考解释器逐字节 memcmp；3 帧输入互异 ⇒ 同时检出
//   「多帧在途缓冲踩踏」；
// - 重复运行位级一致：同一批输入连跑两批，逐字节比较。
//
// 测试算子只存在于本测试进程（生产代码零引用）；它无实例级前向缓存，
// 因此可用来验证「块＝池任务」的调度时间形态。

#include "debug/test.hpp"

#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/v3/compile/exec_plan.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/run/executor.h"
#include "AI/neural_network/v3/run/interpreter.h"
#include "runtime/thread_pool.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace AI::neural_network;
namespace v3ns = AI::neural_network::v3;
namespace v3run = AI::neural_network::v3::run;

namespace {

constexpr int kNodes = 64;
constexpr int kFrames = 3;
constexpr double kSpinMs = 4.0;

// 确定性测试算子：无实例级前向缓存（块任务/解释器可安全并发调用）；固定 spin 工作量
class SpinOp : public OperatorBase {
public:
    SpinOp(int idx, double spin_ms) : idx_(idx), spin_ms_(spin_ms) {}

    mylib::result<Tensor> forward(const Tensor& input) override {
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                  std::chrono::duration<double, std::milli>(spin_ms_));
        while (std::chrono::steady_clock::now() < deadline) {
        }
        std::vector<float> v(input.size());
        const float scale = static_cast<float>(idx_ + 1);
        const float bias = static_cast<float>(idx_);
        for (std::size_t i = 0; i < v.size(); ++i) {
            v[i] = input.data()[i] * scale + bias;
        }
        return mylib::result<Tensor>::success(Tensor(input.shape(), v));
    }

    mylib::result<Tensor> backward(const Tensor&) override {
        return mylib::result<Tensor>::failure(mylib::error_code::unavailable,
                                              "SpinOp 不支持反向");
    }

    const std::vector<Parameter*>& parameters() override { return params_; }

    std::string type() const override { return "t4_spin_op"; }

    mylib::result<void> init_params(std::mt19937&) override {
        return mylib::result<void>::success();
    }

    mylib::result<std::string> serialize() const override {
        return mylib::result<std::string>::success(std::string());
    }

    mylib::result<void> deserialize(const std::string&) override {
        return mylib::result<void>::success();
    }

private:
    int idx_ = 0;
    double spin_ms_ = 0.0;
    std::vector<Parameter*> params_;
};

v3ns::ExecPlan make_stress_plan() {
    v3ns::ExecPlan plan;
    plan.schema_version = 1;
    plan.ir_hash = "t4-stress-ir";
    plan.rule_set_version = "t4-stress-rules";
    plan.variant = v3ns::PlanVariant::infer;
    plan.input_values = {"input"};

    v3ns::Value in;
    in.name = "input";
    in.kind = v3ns::ValueKind::input;
    in.shape = {1, 4};
    plan.values.push_back(in);

    for (int i = 0; i < kNodes; ++i) {
        const std::string node_name = "n" + std::to_string(i);
        const std::string value_name = "v" + std::to_string(i);
        v3ns::PlanNode pn;
        pn.name = node_name;
        pn.op_key = "t4_spin_op";
        pn.inputs = {{"input_00", "input"}};
        pn.outputs = {{"output_00", value_name}};
        plan.nodes.push_back(std::move(pn));

        v3ns::Value v;
        v.name = value_name;
        v.kind = v3ns::ValueKind::activation;
        v.shape = {1, 4};
        v.producer = node_name;
        plan.values.push_back(v);
        plan.outputs.push_back(value_name);

        v3ns::ScheduleEntry se;
        se.node = node_name;
        se.blocks = 1;
        se.width = 1;
        se.cost = 4096;
        plan.schedule.push_back(se);
        plan.bitmap.entries.push_back(
            {node_name, v3ns::BitmapSpace::none, 1, 1, 4096});
        plan.bitmap.thread_budget = 4;

        v3ns::MemorySlot s;
        s.slot = i + 1;
        s.value = value_name;
        s.dynamic = true;
        s.first_step = i;
        s.last_step = kNodes - 1;
        plan.memory.slots.push_back(s);

        plan.operators.push_back(std::make_shared<SpinOp>(i, kSpinMs));
    }
    v3ns::MemorySlot input_slot;
    input_slot.slot = 0;
    input_slot.value = "input";
    input_slot.dynamic = true;
    input_slot.first_step = -1;
    input_slot.last_step = kNodes - 1;
    plan.memory.slots.push_back(input_slot);

    plan.bitmap.version = v3ns::bitmap_version_of(plan.bitmap);
    plan.bitmap_version = plan.bitmap.version;
    return plan;
}

Tensor make_input(std::uint32_t seed) {
    std::vector<float> v(4);
    std::uint32_t s = seed * 2654435761u + 7u;
    for (auto& x : v) {
        s = s * 1664525u + 1013904223u;
        x = static_cast<float>((s >> 8) & 0xFFFF) / 65535.0f;
    }
    return Tensor({1, 4}, v);
}

void ensure_pool() {
    auto& pool = ::runtime::get_pool();
    if (pool.is_initialized()) return;
    unsigned hw = std::thread::hardware_concurrency();
    if (hw == 0) hw = 4;
    unsigned n = (hw >= 8) ? (hw / 2) : hw;
    pool.init(n, true, static_cast<size_t>(n) * 2);
}

std::size_t diff_outputs(const std::vector<Tensor>& a, const std::vector<Tensor>& b) {
    if (a.size() != b.size()) return a.size() + b.size();
    std::size_t diff = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].size() != b[i].size()) {
            ++diff;
            continue;
        }
        if (a[i].size() > 0 &&
            std::memcmp(a[i].data(), b[i].data(), a[i].size() * sizeof(float)) != 0) {
            ++diff;
        }
    }
    return diff;
}

}  // namespace

class executor_stress_fixture : public debug::test::test_fixture {
protected:
    void set_up() override { ensure_pool(); }
};

DEBUG_TEST_F(executor_stress_fixture, sixty_four_nodes_three_frames) {
    v3ns::ExecPlan plan = make_stress_plan();
    v3run::Interpreter interp(plan);

    std::vector<Tensor> inputs;
    std::vector<std::vector<Tensor>> expected;
    for (int f = 0; f < kFrames; ++f) {
        inputs.push_back(make_input(static_cast<std::uint32_t>(f + 11)));
        auto r = interp.forward({inputs.back()});
        DEBUG_ASSERT_TRUE(r.ok());
        if (!r.ok()) return;
        expected.push_back(std::move(r).value());
    }

    v3run::SessionOptions so;
    so.max_inflight = kFrames;
    so.policy = v3run::DeliveryPolicy::ordered;
    v3run::Session session(plan, so);
    DEBUG_ASSERT_TRUE(session.valid());
    if (!session.valid()) {
        std::cout << "[stress] session 无效: " << session.error() << std::endl;
        return;
    }

    const std::size_t pool_threads = ::runtime::get_pool().core_threads();
    const std::size_t pool_max = ::runtime::get_pool().max_threads();
    const std::size_t total_blocks = static_cast<std::size_t>(kNodes) * kFrames;
    // 上界口径（防饥饿）：池至少以 core_threads 工作 ⇒ 不会快过（也不该慢过）该理想值
    const double ideal_ms =
        std::ceil(static_cast<double>(total_blocks) / static_cast<double>(pool_threads)) *
        kSpinMs;
    // 下界口径（防失真）：全部 max_threads 参与的极限理想值 ⇒ 实测不应快过它的 80%
    const double ideal_min_ms =
        std::ceil(static_cast<double>(total_blocks) / static_cast<double>(pool_max)) *
        kSpinMs;

    double best_ratio = 1e9;   // 上界比值（越小越好；断言 ≤1.20）
    double best_lower = 1e9;   // 下界比值（越大越好；断言 ≥0.80）
    double last_ms = 0.0;
    std::size_t total_diff = 0;
    std::size_t total_elems = 0;
    std::vector<std::vector<std::vector<Tensor>>> batches;
    for (int rep = 0; rep < 2; ++rep) {
        std::vector<std::vector<Tensor>> got;
        const auto t0 = std::chrono::steady_clock::now();
        for (int f = 0; f < kFrames; ++f) {
            auto s = session.submit({inputs[static_cast<std::size_t>(f)]});
            DEBUG_ASSERT_TRUE(s.ok());
            if (!s.ok()) return;
        }
        for (int f = 0; f < kFrames; ++f) {
            auto d = session.wait_take(std::chrono::milliseconds(120000));
            DEBUG_ASSERT_TRUE(d.has_value());
            if (!d.has_value()) return;
            DEBUG_EXPECT_TRUE(d->ok);
            if (!d->ok) {
                std::cout << "[stress] 帧失败: " << d->error << std::endl;
                return;
            }
            got.push_back(d->outputs);
        }
        const auto t1 = std::chrono::steady_clock::now();
        const double actual_ms =
            std::chrono::duration<double, std::milli>(t1 - t0).count();
        last_ms = actual_ms;
        const double ratio = actual_ms / ideal_ms;
        const double lower_ratio = actual_ms / ideal_min_ms;
        best_ratio = std::min(best_ratio, ratio);
        best_lower = std::min(best_lower, lower_ratio);
        // 3 帧输入互异：逐帧对解释器
        std::size_t diff = 0;
        std::size_t elems = 0;
        for (int f = 0; f < kFrames; ++f) {
            diff += diff_outputs(got[static_cast<std::size_t>(f)], expected[f]);
            for (const auto& t : expected[f]) elems += t.size();
        }
        total_diff += diff;
        total_elems += elems;
        batches.push_back(std::move(got));
        std::cout << "[stress] rep=" << rep << " frames=" << kFrames
                  << " nodes=" << kNodes << " threads=" << pool_threads
                  << " max_threads=" << pool_max << " total_blocks=" << total_blocks
                  << " ideal_ms=" << ideal_ms << " ideal_min_ms=" << ideal_min_ms
                  << " actual_ms=" << actual_ms << " ratio_upper=" << ratio
                  << " ratio_lower=" << lower_ratio << " diff=" << diff
                  << " elems=" << elems << std::endl;
    }

    // 重复运行位级一致（跨批次缓冲踩踏反证）
    std::size_t repeat_diff = 0;
    for (int f = 0; f < kFrames; ++f) {
        repeat_diff += diff_outputs(batches[0][static_cast<std::size_t>(f)],
                                    batches[1][static_cast<std::size_t>(f)]);
    }
    std::cout << "[stress] repeat_diff=" << repeat_diff << " last_actual_ms=" << last_ms
              << " best_ratio_upper=" << best_ratio << " best_ratio_lower=" << best_lower
              << std::endl;

    const v3run::SessionStats st = session.stats();
    DEBUG_EXPECT_EQ(total_diff, static_cast<std::size_t>(0));
    DEBUG_EXPECT_EQ(repeat_diff, static_cast<std::size_t>(0));
    DEBUG_EXPECT_GT(total_elems, static_cast<std::size_t>(0));
    DEBUG_EXPECT_EQ(st.blocks_dispatched,
                    static_cast<std::uint64_t>(total_blocks * 2));
    DEBUG_EXPECT_EQ(st.blocks_completed, st.blocks_dispatched);
    DEBUG_EXPECT_EQ(st.frames_submitted, static_cast<std::uint64_t>(kFrames * 2));
    DEBUG_EXPECT_EQ(st.frames_delivered, static_cast<std::uint64_t>(kFrames * 2));
    DEBUG_EXPECT_EQ(st.frames_failed, static_cast<std::uint64_t>(0));
    DEBUG_EXPECT_EQ(st.frames_dropped, static_cast<std::uint64_t>(0));
    DEBUG_EXPECT_EQ(st.inline_waits, static_cast<std::uint64_t>(0));
    // 换算成千分整数比较（框架的通用比较断言按字符串比较，浮点数不适用）。
    // 上界：防饥饿（与修正前的既有上界一致，不放宽）；下界：防测量失真（补断）。
    DEBUG_EXPECT_LE(static_cast<int>(best_ratio * 1000.0), 1200);
    DEBUG_EXPECT_GE(static_cast<int>(best_lower * 1000.0), 800);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
