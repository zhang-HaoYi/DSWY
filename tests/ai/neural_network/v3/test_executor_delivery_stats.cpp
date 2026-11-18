// test_executor_delivery_stats.cpp - T4 门 3/4：交付策略、stats 对照、inline_waits 反例
//
// 覆盖（方案 §6 T4 / §9.4）：
// 1) ordered 交付：两帧按提交序交付；
// 2) latest 交付：只交付最新完成帧，更早的已完成帧计 dropped（过期帧丢弃）；
// 3) 在途上限：满且无未开始帧可丢 ⇒ V3R1008 确定性背压错误；
// 4) stats() 字段与 plan 对照（plan_hash/rule_set_version/bitmap_version/
//    每节点块数/槽数/arena/策略/在途上限）；
// 5) inline_waits 检测：生产调用方（主线程）run_frame 恒 0；把同一个 run_frame
//    放进池任务（「1 线程等 K 块」坏形态，仅测试路径）后计数必须 >0 —— 证明
//    计数器接线有效；
// 6) train 变体计划被确定性拒绝（V3R1006）；
// 7) 别名借用安全校验（G13）：编译期别名 + init 期依赖可达性校验——
//    安全别名（新生产者依赖前一占用者最后消费者）⇒ Session 有效、结果位级一致；
//    不安全别名（新生产者与前一占用者最后消费者相互独立）⇒ V3R1014 确定性拒绝。

#include "debug/test.hpp"

#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/v3/compile/exec_plan.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/run/executor.h"
#include "AI/neural_network/v3/run/interpreter.h"
#include "runtime/thread_pool.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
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

// 纯确定性测试算子（无状态、无 spin；只用于交付/统计语义）
class ScaleOp : public OperatorBase {
public:
    explicit ScaleOp(float scale) : scale_(scale) {}
    mylib::result<Tensor> forward(const Tensor& input) override {
        std::vector<float> v(input.size());
        for (std::size_t i = 0; i < v.size(); ++i) v[i] = input.data()[i] * scale_;
        return mylib::result<Tensor>::success(Tensor(input.shape(), v));
    }
    mylib::result<Tensor> backward(const Tensor&) override {
        return mylib::result<Tensor>::failure(mylib::error_code::unavailable,
                                              "ScaleOp 不支持反向");
    }
    const std::vector<Parameter*>& parameters() override { return params_; }
    std::string type() const override { return "t4_scale_op"; }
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
    float scale_ = 1.0f;
    std::vector<Parameter*> params_;
};

Tensor make_input(float base) {
    return Tensor({1, 4}, {base, base + 1.0f, base + 2.0f, base + 3.0f});
}

// 4 节点独立 DAG；每节点块数由 blocks 指定（含 >1 的完成令牌块）
v3ns::ExecPlan make_plan(const std::vector<int>& blocks) {
    v3ns::ExecPlan plan;
    plan.schema_version = 1;
    plan.ir_hash = "t4-delivery-ir";
    plan.rule_set_version = "t4-delivery-rules";
    plan.variant = v3ns::PlanVariant::infer;
    plan.input_values = {"input"};

    v3ns::Value in;
    in.name = "input";
    in.kind = v3ns::ValueKind::input;
    in.shape = {1, 4};
    plan.values.push_back(in);

    v3ns::MemorySlot input_slot;
    input_slot.slot = 0;
    input_slot.value = "input";
    input_slot.dynamic = true;
    input_slot.first_step = -1;
    input_slot.last_step = static_cast<int>(blocks.size()) - 1;
    plan.memory.slots.push_back(input_slot);

    for (std::size_t i = 0; i < blocks.size(); ++i) {
        const std::string node_name = "n" + std::to_string(i);
        const std::string value_name = "v" + std::to_string(i);
        v3ns::PlanNode pn;
        pn.name = node_name;
        pn.op_key = "t4_scale_op";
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
        se.blocks = blocks[i];
        se.width = blocks[i];
        se.cost = 4096;
        plan.schedule.push_back(se);
        plan.bitmap.entries.push_back(
            {node_name, v3ns::BitmapSpace::none, blocks[i], blocks[i], 4096});

        v3ns::MemorySlot s;
        s.slot = static_cast<int>(i) + 1;
        s.value = value_name;
        s.dynamic = true;
        s.first_step = static_cast<int>(i);
        s.last_step = static_cast<int>(blocks.size()) - 1;
        plan.memory.slots.push_back(s);

        plan.operators.push_back(
            std::make_shared<ScaleOp>(static_cast<float>(i) + 1.5f));
    }
    plan.bitmap.thread_budget = 4;
    plan.bitmap.version = v3ns::bitmap_version_of(plan.bitmap);
    plan.bitmap_version = plan.bitmap.version;
    return plan;
}

void ensure_pool() {
    auto& pool = ::runtime::get_pool();
    if (pool.is_initialized()) return;
    unsigned hw = std::thread::hardware_concurrency();
    if (hw == 0) hw = 4;
    unsigned n = (hw >= 8) ? (hw / 2) : hw;
    pool.init(n, true, static_cast<size_t>(n) * 2);
}

// 别名借用安全校验（G13）的合成计划：
//   safe=true ：n0(input→v0) → n1(v0→v1) → n2(v1→v2)，v2 复用 v0 的槽
//               （新生产者 n2 依赖 v0 的最后消费者 n1 ⇒ 可达，安全）；
//   safe=false：n0(input→v0) → n1(v0→v1)，n2(input→v2) 与 n1 相互独立；v2 复用
//               v0 的槽（n2 不依赖 n1 ⇒ 不安全，Session init 必须以 V3R1014 拒绝）。
// 两种计划都满足「前占用者 last_step < 新 first_step」的编译期别名条件——区别只在
// 执行期的依赖可达性，正是 T5 多分支图可能命中、而 office 单链图不会命中的形态。
v3ns::ExecPlan make_alias_plan(bool safe) {
    v3ns::ExecPlan plan;
    plan.schema_version = 1;
    plan.ir_hash = safe ? "t4-alias-safe-ir" : "t4-alias-unsafe-ir";
    plan.rule_set_version = "t4-alias-rules";
    plan.variant = v3ns::PlanVariant::infer;
    plan.input_values = {"input"};

    v3ns::Value in;
    in.name = "input";
    in.kind = v3ns::ValueKind::input;
    in.shape = {1, 4};
    plan.values.push_back(in);

    const char* names[3] = {"n0", "n1", "n2"};
    const char* outs[3] = {"v0", "v1", "v2"};
    for (int i = 0; i < 3; ++i) {
        v3ns::PlanNode pn;
        pn.name = names[i];
        pn.op_key = "t4_scale_op";
        // n0 消费图输入；safe 链 n1←v0、n2←v1；unsafe 图 n1/n2 都独立消费图输入
        const char* src = (i == 0) ? "input"
                                   : (safe ? outs[i - 1] : "input");
        pn.inputs = {{"input_00", src}};
        pn.outputs = {{"output_00", outs[i]}};
        plan.nodes.push_back(std::move(pn));

        v3ns::Value v;
        v.name = outs[i];
        v.kind = v3ns::ValueKind::activation;
        v.shape = {1, 4};
        v.producer = names[i];
        plan.values.push_back(v);
        plan.outputs.push_back(outs[i]);

        v3ns::ScheduleEntry se;
        se.node = names[i];
        se.blocks = 1;
        se.width = 1;
        se.cost = 4096;
        plan.schedule.push_back(se);
        plan.bitmap.entries.push_back(
            {names[i], v3ns::BitmapSpace::none, 1, 1, 4096});
        plan.operators.push_back(
            std::make_shared<ScaleOp>(static_cast<float>(i) + 2.0f));
    }
    plan.bitmap.thread_budget = 1;
    plan.bitmap.version = v3ns::bitmap_version_of(plan.bitmap);
    plan.bitmap_version = plan.bitmap.version;
    // outputs 只声明链尾（图中间值不对外）
    plan.outputs = {outs[2]};

    // 槽表：v2 复用 v0 的槽（slot 1）；输入 slot 0、v1 slot 2。
    v3ns::MemorySlot input_slot;
    input_slot.slot = 0;
    input_slot.value = "input";
    input_slot.size_bytes = 16;
    input_slot.first_step = -1;
    input_slot.last_step = 0;
    plan.memory.slots.push_back(input_slot);

    v3ns::MemorySlot s0;
    s0.slot = 1;
    s0.value = "v0";
    s0.size_bytes = 16;
    s0.first_step = 0;
    s0.last_step = 1;
    plan.memory.slots.push_back(s0);

    v3ns::MemorySlot s1;
    s1.slot = 2;
    s1.value = "v1";
    s1.size_bytes = 16;
    s1.first_step = 1;
    s1.last_step = 2;
    plan.memory.slots.push_back(s1);

    v3ns::MemorySlot s2;
    s2.slot = 1;  // 别名：复用 v0 的槽
    s2.value = "v2";
    s2.size_bytes = 16;
    s2.first_step = 2;
    s2.last_step = 2;
    plan.memory.slots.push_back(s2);

    plan.memory.aliases = {{"v2", 1}};
    plan.memory.peak_bytes = 48;
    plan.memory.arena_bytes = 48;
    return plan;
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

bool wait_completed(v3run::Session& session, std::uint64_t want) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < deadline) {
        if (session.stats().frames_completed >= want) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

}  // namespace

class executor_delivery_fixture : public debug::test::test_fixture {
protected:
    void set_up() override { ensure_pool(); }
};

DEBUG_TEST_F(executor_delivery_fixture, ordered_latest_and_stats) {
    const std::vector<int> blocks = {1, 2, 3, 1};
    const v3ns::ExecPlan plan = make_plan(blocks);

    // ── 1) ordered：两帧按提交序交付 ──
    {
        v3run::SessionOptions so;
        so.max_inflight = 2;
        so.policy = v3run::DeliveryPolicy::ordered;
        v3run::Session session(plan, so);
        DEBUG_ASSERT_TRUE(session.valid());
        if (!session.valid()) return;

        auto s1 = session.submit({make_input(1.0f)});
        auto s2 = session.submit({make_input(10.0f)});
        DEBUG_ASSERT_TRUE(s1.ok() && s2.ok());
        if (!s1.ok() || !s2.ok()) return;
        auto d1 = session.wait_take(std::chrono::milliseconds(10000));
        auto d2 = session.wait_take(std::chrono::milliseconds(10000));
        DEBUG_ASSERT_TRUE(d1.has_value() && d2.has_value());
        if (!d1.has_value() || !d2.has_value()) return;
        DEBUG_EXPECT_EQ(d1->seq, s1.value());
        DEBUG_EXPECT_EQ(d2->seq, s2.value());
        DEBUG_EXPECT_TRUE(d1->ok && d2->ok);
        DEBUG_EXPECT_EQ(d1->outputs.size(), plan.outputs.size());

        const v3run::SessionStats st = session.stats();
        const std::uint64_t expected_blocks = [&] {
            std::uint64_t n = 0;
            for (int b : blocks) n += static_cast<std::uint64_t>(b);
            return n * 2;
        }();
        DEBUG_EXPECT_EQ(st.blocks_dispatched, expected_blocks);
        DEBUG_EXPECT_EQ(st.blocks_completed, expected_blocks);
        DEBUG_EXPECT_EQ(st.inline_waits, static_cast<std::uint64_t>(0));
        DEBUG_EXPECT_EQ(st.frames_submitted, static_cast<std::uint64_t>(2));
        DEBUG_EXPECT_EQ(st.frames_delivered, static_cast<std::uint64_t>(2));
        DEBUG_EXPECT_EQ(st.frames_dropped, static_cast<std::uint64_t>(0));
        DEBUG_EXPECT_EQ(st.frames_failed, static_cast<std::uint64_t>(0));
        DEBUG_EXPECT_EQ(st.max_inflight, 2);
        DEBUG_EXPECT_STREQ(st.delivery_policy.c_str(), "ordered");
        DEBUG_EXPECT_STREQ(st.plan_hash.c_str(), plan.plan_hash().c_str());
        DEBUG_EXPECT_STREQ(st.rule_set_version.c_str(), plan.rule_set_version.c_str());
        DEBUG_EXPECT_STREQ(st.bitmap_version.c_str(), plan.bitmap_version.c_str());
        DEBUG_EXPECT_EQ(st.arena_bytes, plan.memory.arena_bytes);
        DEBUG_EXPECT_EQ(st.frame_slots, plan.memory.slots.size());
        DEBUG_EXPECT_EQ(st.node_blocks.size(), plan.schedule.size());
        for (std::size_t i = 0; i < plan.schedule.size() && i < st.node_blocks.size(); ++i) {
            DEBUG_EXPECT_EQ(st.node_blocks[i].first, plan.schedule[i].node);
            DEBUG_EXPECT_EQ(st.node_blocks[i].second, plan.schedule[i].blocks);
        }
        std::cout << "[ordered] blocks=" << st.blocks_dispatched << "/"
                  << st.blocks_completed << " frames=" << st.frames_submitted
                  << " delivered=" << st.frames_delivered
                  << " slots=" << st.frame_slots << " hash=" << st.plan_hash << std::endl;
    }

    // ── 2) latest：只交付最新完成帧，过期帧计 dropped ──
    {
        v3run::SessionOptions so;
        so.max_inflight = 2;
        so.policy = v3run::DeliveryPolicy::latest;
        v3run::Session session(plan, so);
        DEBUG_ASSERT_TRUE(session.valid());
        if (!session.valid()) return;
        auto s1 = session.submit({make_input(2.0f)});
        auto s2 = session.submit({make_input(20.0f)});
        DEBUG_ASSERT_TRUE(s1.ok() && s2.ok());
        if (!s1.ok() || !s2.ok()) return;
        DEBUG_ASSERT_TRUE(wait_completed(session, 2));
        auto d = session.wait_take(std::chrono::milliseconds(10000));
        DEBUG_ASSERT_TRUE(d.has_value());
        if (!d.has_value()) return;
        DEBUG_EXPECT_EQ(d->seq, s2.value());  // 取最新
        DEBUG_EXPECT_TRUE(d->ok);
        const v3run::SessionStats st = session.stats();
        DEBUG_EXPECT_GE(st.frames_dropped, static_cast<std::uint64_t>(1));
        DEBUG_EXPECT_EQ(st.frames_delivered + st.frames_dropped,
                        static_cast<std::uint64_t>(2));
        auto none = session.try_take();
        DEBUG_EXPECT_FALSE(none.has_value());
        std::cout << "[latest] delivered_seq=" << d->seq
                  << " dropped=" << st.frames_dropped << std::endl;
    }

    // ── 3) 在途上限：满且无未开始帧可丢 ⇒ V3R1008 ──
    {
        v3run::SessionOptions so;
        so.max_inflight = 1;
        v3run::Session session(plan, so);
        DEBUG_ASSERT_TRUE(session.valid());
        if (!session.valid()) return;
        auto s1 = session.submit({make_input(3.0f)});
        DEBUG_ASSERT_TRUE(s1.ok());
        if (!s1.ok()) return;
        auto s2 = session.submit({make_input(30.0f)});
        DEBUG_EXPECT_FALSE(s2.ok());
        if (!s2.ok()) {
            std::cout << "[backpressure] " << s2.message() << std::endl;
            DEBUG_EXPECT_TRUE(s2.message().find("V3R1008") != std::string::npos);
        }
        auto d = session.wait_take(std::chrono::milliseconds(10000));
        DEBUG_EXPECT_TRUE(d.has_value());
    }

    // ── 4) inline_waits：主线程 0；池任务内 run_frame 必须被计数 ──
    {
        v3run::SessionOptions so;
        so.max_inflight = 1;
        v3run::Session session(plan, so);
        DEBUG_ASSERT_TRUE(session.valid());
        if (!session.valid()) return;
        auto good = session.run_frame({make_input(4.0f)});
        DEBUG_ASSERT_TRUE(good.ok());
        DEBUG_EXPECT_EQ(session.stats().inline_waits, static_cast<std::uint64_t>(0));

        std::atomic<int> bad_ok{0};
        auto& pool = ::runtime::get_pool();
        auto tok = pool.submit([&session, &bad_ok]() {
            auto r = session.run_frame({make_input(5.0f)});
            bad_ok.store(r.ok() ? 1 : 0);
        });
        tok.get();
        DEBUG_EXPECT_EQ(bad_ok.load(), 1);
        const v3run::SessionStats st = session.stats();
        std::cout << "[inline_waits] main=0 pool_task=" << st.inline_waits << std::endl;
        DEBUG_EXPECT_GE(st.inline_waits, static_cast<std::uint64_t>(1));
    }

    // ── 5) train 变体被确定性拒绝（V3R1006）──
    {
        v3ns::ExecPlan train_plan = plan;
        train_plan.variant = v3ns::PlanVariant::train;
        v3run::Session session(train_plan);
        DEBUG_EXPECT_FALSE(session.valid());
        std::cout << "[train] " << session.error() << std::endl;
        DEBUG_EXPECT_TRUE(session.error().find("V3R1006") != std::string::npos);
    }
}

// ── 7) 别名借用安全校验（G13）正反用例 ─────────────────────────────────────
DEBUG_TEST_F(executor_delivery_fixture, alias_borrow_safety_validation) {
    // 安全别名：init 期可达性校验通过，Session 有效，执行结果与解释器位级一致
    {
        const v3ns::ExecPlan plan = make_alias_plan(/*safe=*/true);
        v3run::Session session(plan);
        DEBUG_ASSERT_TRUE(session.valid());
        if (!session.valid()) {
            std::cout << "[alias-safe] session 无效: " << session.error() << std::endl;
            return;
        }
        const Tensor input = make_input(1.0f);
        auto got = session.run_frame({input});
        DEBUG_ASSERT_TRUE(got.ok());
        if (!got.ok()) return;
        v3run::Interpreter interp(plan);
        auto ref = interp.forward({input});
        DEBUG_ASSERT_TRUE(ref.ok());
        if (!ref.ok()) return;
        const std::size_t diff = diff_outputs(got.value(), ref.value());
        std::cout << "[alias-safe] valid=1 blocks="
                  << session.stats().blocks_dispatched << "/"
                  << session.stats().blocks_completed << " diff=" << diff << std::endl;
        DEBUG_EXPECT_EQ(diff, static_cast<std::size_t>(0));
        DEBUG_EXPECT_EQ(session.stats().inline_waits, static_cast<std::uint64_t>(0));
    }
    // 不安全别名：新生产者与前一占用者最后消费者相互独立 ⇒ V3R1014 确定性拒绝
    {
        const v3ns::ExecPlan plan = make_alias_plan(/*safe=*/false);
        v3run::Session session(plan);
        DEBUG_EXPECT_FALSE(session.valid());
        std::cout << "[alias-unsafe] " << session.error() << std::endl;
        DEBUG_EXPECT_TRUE(session.error().find("V3R1014") != std::string::npos);
    }
}

// ── 哲学修复轮 R1：单节点计划（ScaleOp）带 plan.block_kernel_kind ───────────
// 用于证明执行器**只按 plan 字段**选择块内核，而不是按 op_key 字符串：
// kind 有实现（conv2d）且实例类型相符才走块内核；否则回落整节点前向并计数。
v3ns::ExecPlan make_kind_plan(const std::string& kind, int blocks) {
    v3ns::ExecPlan plan;
    plan.schema_version = 1;
    plan.ir_hash = "t4-kind-ir";
    plan.rule_set_version = "t4-kind-rules";
    plan.variant = v3ns::PlanVariant::infer;
    plan.input_values = {"input"};

    v3ns::Value in;
    in.name = "input";
    in.kind = v3ns::ValueKind::input;
    in.shape = {1, 4};
    plan.values.push_back(in);

    v3ns::MemorySlot input_slot;
    input_slot.slot = 0;
    input_slot.value = "input";
    input_slot.dynamic = true;
    input_slot.first_step = -1;
    input_slot.last_step = 0;
    plan.memory.slots.push_back(input_slot);

    v3ns::PlanNode pn;
    pn.name = "n0";
    pn.op_key = "t4_scale_op";
    pn.block_kernel_kind = kind;
    pn.inputs = {{"input_00", "input"}};
    pn.outputs = {{"output_00", "v0"}};
    plan.nodes.push_back(pn);

    v3ns::Value v;
    v.name = "v0";
    v.kind = v3ns::ValueKind::activation;
    v.shape = {1, 4};
    v.producer = "n0";
    plan.values.push_back(v);
    plan.outputs = {"v0"};

    v3ns::ScheduleEntry se;
    se.node = "n0";
    se.blocks = blocks;
    se.width = blocks;
    se.cost = 4096;
    plan.schedule.push_back(se);
    plan.bitmap.entries.push_back({"n0", v3ns::BitmapSpace::none, blocks, blocks, 4096});
    plan.bitmap.thread_budget = 1;

    v3ns::MemorySlot s;
    s.slot = 1;
    s.value = "v0";
    s.dynamic = true;
    s.first_step = 0;
    s.last_step = 0;
    plan.memory.slots.push_back(s);

    plan.operators.push_back(std::make_shared<ScaleOp>(3.0f));
    plan.bitmap.version = v3ns::bitmap_version_of(plan.bitmap);
    plan.bitmap_version = plan.bitmap.version;
    return plan;
}

DEBUG_TEST_F(executor_delivery_fixture, block_kernel_selection_is_plan_driven) {
    const Tensor input = make_input(1.0f);

    // ① plan 声明 kind="conv2d" 但实例不是 Conv2dOperator ⇒ 回落整节点前向并计数
    {
        const v3ns::ExecPlan plan = make_kind_plan("conv2d", 2);
        v3run::Session session(plan);
        DEBUG_ASSERT_TRUE(session.valid());
        if (!session.valid()) return;
        auto got = session.run_frame({input});
        DEBUG_ASSERT_TRUE(got.ok());
        if (!got.ok()) return;
        v3run::Interpreter interp(plan);
        auto ref = interp.forward({input});
        DEBUG_ASSERT_TRUE(ref.ok());
        if (!ref.ok()) return;
        const std::size_t diff = diff_outputs(got.value(), ref.value());
        const v3run::SessionStats st = session.stats();
        std::cout << "[kind-conv2d-fallback] valid=1 blocks=" << st.blocks_dispatched
                  << "/" << st.blocks_completed << " kernel_nodes=" << st.block_kernel_nodes
                  << " fallback_nodes=" << st.block_kernel_fallback_nodes
                  << " diff=" << diff << std::endl;
        DEBUG_EXPECT_EQ(diff, static_cast<std::size_t>(0));
        DEBUG_EXPECT_EQ(st.block_kernel_nodes, 0);
        DEBUG_EXPECT_EQ(st.block_kernel_fallback_nodes, 1);
    }

    // ② plan 声明未知 kind ⇒ 同样回落整节点前向并计数
    {
        const v3ns::ExecPlan plan = make_kind_plan("future_kernel", 1);
        v3run::Session session(plan);
        DEBUG_ASSERT_TRUE(session.valid());
        if (!session.valid()) return;
        auto got = session.run_frame({input});
        DEBUG_ASSERT_TRUE(got.ok());
        if (!got.ok()) return;
        const v3run::SessionStats st = session.stats();
        std::cout << "[kind-unknown-fallback] kernel_nodes=" << st.block_kernel_nodes
                  << " fallback_nodes=" << st.block_kernel_fallback_nodes << std::endl;
        DEBUG_EXPECT_EQ(st.block_kernel_nodes, 0);
        DEBUG_EXPECT_EQ(st.block_kernel_fallback_nodes, 1);
    }

    // ③ plan 无 kind（空）⇒ 普通整节点路径，不计回退
    {
        const v3ns::ExecPlan plan = make_kind_plan("", 1);
        v3run::Session session(plan);
        DEBUG_ASSERT_TRUE(session.valid());
        if (!session.valid()) return;
        auto got = session.run_frame({input});
        DEBUG_ASSERT_TRUE(got.ok());
        if (!got.ok()) return;
        const v3run::SessionStats st = session.stats();
        std::cout << "[kind-none] kernel_nodes=" << st.block_kernel_nodes
                  << " fallback_nodes=" << st.block_kernel_fallback_nodes << std::endl;
        DEBUG_EXPECT_EQ(st.block_kernel_nodes, 0);
        DEBUG_EXPECT_EQ(st.block_kernel_fallback_nodes, 0);
    }

    // ④ 开关 use_block_kernels=false ⇒ 开关优先（不计为回退）
    {
        const v3ns::ExecPlan plan = make_kind_plan("conv2d", 1);
        v3run::SessionOptions so;
        so.use_block_kernels = false;
        v3run::Session session(plan, so);
        DEBUG_ASSERT_TRUE(session.valid());
        if (!session.valid()) return;
        auto got = session.run_frame({input});
        DEBUG_ASSERT_TRUE(got.ok());
        if (!got.ok()) return;
        const v3run::SessionStats st = session.stats();
        std::cout << "[kind-switch-off] kernel_nodes=" << st.block_kernel_nodes
                  << " fallback_nodes=" << st.block_kernel_fallback_nodes << std::endl;
        DEBUG_EXPECT_EQ(st.block_kernel_nodes, 0);
        DEBUG_EXPECT_EQ(st.block_kernel_fallback_nodes, 0);
    }
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}