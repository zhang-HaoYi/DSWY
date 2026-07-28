/**
 * @file test_dag_scheduler.cpp
 * @brief DAG 执行引擎单元测试（debug::test 框架版）
 *
 * 测试内容：
 * - 线性 DAG: A→B→C
 * - 扇形 DAG: A→(B,C) 并行分支
 * - 汇聚 DAG: (A,B)→C
 * - 钻石 DAG: A→B→D, A→C→D
 * - 单节点 / 空 DAG / 零子任务节点
 * - 多子任务非阻塞 Continuation
 * - 权重更新 DAG（全无依赖）
 * - 50 节点链式压力测试
 * - dag_scheduler 复用性
 */

#include <debug/test.hpp>
#include "AI/network/core/dag_scheduler.h"
#include "AI/network/core/scheduler.h"
#include <vector>
#include <atomic>
#include <mutex>
#include <thread>
#include <chrono>
#include <algorithm>

using namespace AI::network::core;

// ==================== 公共辅助 ====================

// 执行顺序追踪器
struct exec_tracker {
    std::vector<int> order;
    std::mutex mtx;

    void record(int id) {
        std::lock_guard<std::mutex> lock(mtx);
        order.push_back(id);
    }

    bool check_order(const std::vector<int>& expected) const {
        if (order.size() != expected.size()) return false;
        for (size_t i = 0; i < order.size(); ++i)
            if (order[i] != expected[i]) return false;
        return true;
    }

    bool contains_all(int count) const {
        if (static_cast<int>(order.size()) != count) return false;
        std::vector<int> sorted = order;
        std::sort(sorted.begin(), sorted.end());
        for (int i = 0; i < count; ++i)
            if (sorted[i] != i) return false;
        return true;
    }

    void reset() { order.clear(); }
};

// ==================== 测试夹具 ====================

class dag_sched_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        // 先初始化物理线程池
        auto& pool = thread::get_pool();
        if (!pool.is_initialized()) {
            pool.init(4, true, 8);
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
        }
        // 再初始化 AI 调度器
        auto& sched = ai_scheduler::get_instance();
        if (!sched.is_initialized()) {
            sched.init(4);
        }
    }
};

// ==================== 线性 DAG ====================

DEBUG_TEST_F(dag_sched_fixture, linear_dag) {
    dag_scheduler sched;
    exec_tracker tracker;

    // A(0) → B(1) → C(2)
    sched.init(3, { {}, {0}, {1} });

    sched.set_node_fn(0, nullptr, [&](int, int) { tracker.record(0); }, 1);
    sched.set_node_fn(1, nullptr, [&](int, int) { tracker.record(1); }, 1);
    sched.set_node_fn(2, nullptr, [&](int, int) { tracker.record(2); }, 1);

    sched.execute();
    sched.wait();

    DEBUG_EXPECT_TRUE(tracker.check_order({0, 1, 2}));
}

// ==================== 扇形 DAG ====================

DEBUG_TEST_F(dag_sched_fixture, fanout_dag) {
    dag_scheduler sched;
    exec_tracker tracker;

    // A(0) → B(1), A(0) → C(2)
    sched.init(3, { {}, {0}, {0} });

    sched.set_node_fn(0, nullptr, [&](int, int) { tracker.record(0); }, 1);
    sched.set_node_fn(1, nullptr, [&](int, int) { tracker.record(1); }, 1);
    sched.set_node_fn(2, nullptr, [&](int, int) { tracker.record(2); }, 1);

    sched.execute();
    sched.wait();

    DEBUG_EXPECT_EQ(tracker.order[0], 0);
    // B(1) 和 C(2) 必须在 A(0) 之后
    auto p0 = std::find(tracker.order.begin(), tracker.order.end(), 0);
    auto p1 = std::find(tracker.order.begin(), tracker.order.end(), 1);
    auto p2 = std::find(tracker.order.begin(), tracker.order.end(), 2);
    DEBUG_EXPECT_TRUE(p1 > p0);
    DEBUG_EXPECT_TRUE(p2 > p0);
    DEBUG_EXPECT_TRUE(tracker.contains_all(3));
}

// ==================== 汇聚 DAG ====================

DEBUG_TEST_F(dag_sched_fixture, fanin_dag) {
    dag_scheduler sched;
    exec_tracker tracker;

    // A(0) → C(2), B(1) → C(2)
    sched.init(3, { {}, {}, {0, 1} });

    sched.set_node_fn(0, nullptr, [&](int, int) { tracker.record(0); }, 1);
    sched.set_node_fn(1, nullptr, [&](int, int) { tracker.record(1); }, 1);
    sched.set_node_fn(2, nullptr, [&](int, int) { tracker.record(2); }, 1);

    sched.execute();
    sched.wait();

    // C(2) 必须在 A(0) 和 B(1) 之后
    auto p0 = std::find(tracker.order.begin(), tracker.order.end(), 0);
    auto p1 = std::find(tracker.order.begin(), tracker.order.end(), 1);
    auto p2 = std::find(tracker.order.begin(), tracker.order.end(), 2);
    DEBUG_EXPECT_TRUE(p2 > p0);
    DEBUG_EXPECT_TRUE(p2 > p1);
    DEBUG_EXPECT_TRUE(tracker.contains_all(3));
}

// ==================== 钻石 DAG ====================

DEBUG_TEST_F(dag_sched_fixture, diamond_dag) {
    dag_scheduler sched;
    exec_tracker tracker;

    // A(0) → B(1) → D(3), A(0) → C(2) → D(3)
    sched.init(4, { {}, {0}, {0}, {1, 2} });

    for (int i = 0; i < 4; ++i)
        sched.set_node_fn(i, nullptr, [&, i](int, int) { tracker.record(i); }, 1);

    sched.execute();
    sched.wait();

    // A 最先, D 最后
    DEBUG_EXPECT_EQ(tracker.order[0], 0);
    DEBUG_EXPECT_EQ(tracker.order[3], 3);
    // B 和 C 在 A 之后 D 之前
    auto p0 = std::find(tracker.order.begin(), tracker.order.end(), 0);
    auto p1 = std::find(tracker.order.begin(), tracker.order.end(), 1);
    auto p2 = std::find(tracker.order.begin(), tracker.order.end(), 2);
    auto p3 = std::find(tracker.order.begin(), tracker.order.end(), 3);
    DEBUG_EXPECT_TRUE(p1 > p0);
    DEBUG_EXPECT_TRUE(p1 < p3);
    DEBUG_EXPECT_TRUE(p2 > p0);
    DEBUG_EXPECT_TRUE(p2 < p3);
    DEBUG_EXPECT_TRUE(tracker.contains_all(4));
}

// ==================== 边界情况 ====================

DEBUG_TEST_F(dag_sched_fixture, single_node) {
    dag_scheduler sched;
    int counter = 0;

    sched.init(1, { {} });
    sched.set_node_fn(0, nullptr, [&](int, int) { counter++; }, 1);
    sched.execute();
    sched.wait();

    DEBUG_EXPECT_EQ(counter, 1);
}

DEBUG_TEST_F(dag_sched_fixture, empty_dag) {
    dag_scheduler sched;
    sched.init(0, {});
    sched.execute();
    sched.wait();
    DEBUG_EXPECT_TRUE(true);  // 不应崩溃
}

DEBUG_TEST_F(dag_sched_fixture, zero_subtask) {
    dag_scheduler sched;
    exec_tracker tracker;

    // A(0, 零子任务) → B(1, 单子任务)
    sched.init(2, { {}, {0} });

    sched.set_node_fn(0,
        [&](int) { tracker.record(0); },  // prepare_fn
        nullptr, 0);                        // 零子任务

    sched.set_node_fn(1, nullptr,
        [&](int, int) { tracker.record(1); }, 1);

    sched.execute();
    sched.wait();

    DEBUG_EXPECT_TRUE(tracker.check_order({0, 1}));
}

// ==================== 多子任务 Continuation ====================

DEBUG_TEST_F(dag_sched_fixture, multi_subtask) {
    dag_scheduler sched;
    std::atomic<int> slice_counts[3] = {0, 0, 0};
    std::atomic<int> total_seen[3] = {0, 0, 0};

    // 线性链: A(0,3) → B(1,2) → C(2,4)
    sched.init(3, { {}, {0}, {1} });

    sched.set_node_fn(0, nullptr,
        [&](int sid, int total) { slice_counts[0]++; total_seen[0].store(total); }, 3);
    sched.set_node_fn(1, nullptr,
        [&](int sid, int total) { slice_counts[1]++; total_seen[1].store(total); }, 2);
    sched.set_node_fn(2, nullptr,
        [&](int sid, int total) { slice_counts[2]++; total_seen[2].store(total); }, 4);

    sched.execute();
    sched.wait();

    DEBUG_EXPECT_EQ(slice_counts[0].load(), 3);
    DEBUG_EXPECT_EQ(total_seen[0].load(), 3);
    DEBUG_EXPECT_EQ(slice_counts[1].load(), 2);
    DEBUG_EXPECT_EQ(total_seen[1].load(), 2);
    DEBUG_EXPECT_EQ(slice_counts[2].load(), 4);
    DEBUG_EXPECT_EQ(total_seen[2].load(), 4);
}

// ==================== 权重更新 DAG（全无依赖）====================

DEBUG_TEST_F(dag_sched_fixture, weight_update_dag) {
    dag_scheduler sched;
    constexpr int N = 2;
    std::atomic<int> exec_count{0};

    std::vector<std::vector<int>> no_deps(N);
    sched.init(N, no_deps);

    for (int i = 0; i < N; ++i) {
        sched.set_node_fn(i, nullptr,
            [&](int, int) { exec_count.fetch_add(1); }, 2);
    }

    sched.execute();
    sched.wait();

    DEBUG_EXPECT_EQ(exec_count.load(), N * 2);
}

// ==================== 50 节点链式压力 ====================

DEBUG_TEST_F(dag_sched_fixture, chain_50) {
    dag_scheduler sched;
    constexpr int N = 50;
    std::atomic<int> counter{0};

    std::vector<std::vector<int>> deps(N);
    for (int i = 1; i < N; ++i) deps[i].push_back(i - 1);

    sched.init(N, deps);
    for (int i = 0; i < N; ++i)
        sched.set_node_fn(i, nullptr, [&](int, int) { counter.fetch_add(1); }, 1);

    sched.execute();
    sched.wait();

    DEBUG_EXPECT_EQ(counter.load(), N);
}

// ==================== 复杂 DAG 压力 ====================

DEBUG_TEST_F(dag_sched_fixture, complex_stress) {
    dag_scheduler sched;
    exec_tracker tracker;

    // 0 → 1,2 → 3 → 4,5 → 6
    sched.init(7, {
        {},       // 0: 根
        {0},      // 1: 依赖 0
        {0},      // 2: 依赖 0
        {1, 2},   // 3: 汇聚
        {3},      // 4: 依赖 3
        {3},      // 5: 依赖 3
        {4, 5}    // 6: 汇聚
    });

    for (int i = 0; i < 7; ++i)
        sched.set_node_fn(i, nullptr, [&, i](int, int) { tracker.record(i); }, 2);

    sched.execute();
    sched.wait();

    // 验证依赖关系
    auto p0 = std::find(tracker.order.begin(), tracker.order.end(), 0);
    auto p3 = std::find(tracker.order.begin(), tracker.order.end(), 3);
    auto p6 = std::find(tracker.order.begin(), tracker.order.end(), 6);

    DEBUG_EXPECT_TRUE(p0 < p3);
    DEBUG_EXPECT_TRUE(p3 < p6);

    // 每个节点应出现至少一次
    for (int i = 0; i < 7; ++i)
        DEBUG_EXPECT_TRUE(std::find(tracker.order.begin(), tracker.order.end(), i) != tracker.order.end());
}

// ==================== 复用性 ====================

DEBUG_TEST_F(dag_sched_fixture, reuse) {
    dag_scheduler sched;
    exec_tracker tracker;

    // 第一次: 线性 DAG
    sched.init(2, { {}, {0} });
    sched.set_node_fn(0, nullptr, [&](int, int) { tracker.record(0); }, 1);
    sched.set_node_fn(1, nullptr, [&](int, int) { tracker.record(1); }, 1);
    sched.execute();
    sched.wait();
    DEBUG_EXPECT_TRUE(tracker.check_order({0, 1}));

    tracker.reset();

    // 第二次: 全并行 DAG
    sched.reset();
    sched.init(3, { {}, {}, {} });
    sched.set_node_fn(0, nullptr, [&](int, int) { tracker.record(0); }, 1);
    sched.set_node_fn(1, nullptr, [&](int, int) { tracker.record(1); }, 1);
    sched.set_node_fn(2, nullptr, [&](int, int) { tracker.record(2); }, 1);
    sched.execute();
    sched.wait();

    DEBUG_EXPECT_TRUE(tracker.contains_all(3));
}

// ==================== 主函数 ====================

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
