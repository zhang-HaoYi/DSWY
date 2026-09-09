// test_runtime_scheduler.cpp - 运行时调度器单元测试
// 验证 RuntimeScheduler 和 DAGNode 的接口正确性
//
// 测试内容：
// - RuntimeScheduler 初始化与模式设置
// - RuntimeScheduler DAG节点管理
// - RuntimeScheduler 核心线程数检测
// - DAGNode 创建与属性设置

#include "debug/test.hpp"
#include "AI/neural_network/runtime/runtime_scheduler.h"
#include "AI/neural_network/runtime/dag_node.h"
#include "AI/neural_network/basic/basic_network.h"
#include "AI/neural_network/core/tensor.h"

#include <mutex>
#include <vector>

using namespace AI::neural_network;

// ==============================================================================
// 测试夹具
// ==============================================================================

class runtime_scheduler_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

// ==============================================================================
// RuntimeScheduler 初始化测试
// ==============================================================================

DEBUG_TEST_F(runtime_scheduler_fixture, scheduler_creation) {
    runtime::RuntimeScheduler scheduler;
    DEBUG_EXPECT_FALSE(scheduler.is_initialized());
}

DEBUG_TEST_F(runtime_scheduler_fixture, scheduler_init_cpu_dag) {
    runtime::RuntimeScheduler scheduler;
    scheduler.init(runtime::ExecutionMode::CPU_DAG, 4);
    DEBUG_EXPECT_TRUE(scheduler.is_initialized());
    DEBUG_EXPECT_TRUE(scheduler.mode() == runtime::ExecutionMode::CPU_DAG);
    DEBUG_EXPECT_EQ(scheduler.core_threads(), static_cast<size_t>(4));
}

DEBUG_TEST_F(runtime_scheduler_fixture, scheduler_init_gpu_serial) {
    runtime::RuntimeScheduler scheduler;
    scheduler.init(runtime::ExecutionMode::GPU_SERIAL, 2);
    DEBUG_EXPECT_TRUE(scheduler.is_initialized());
    DEBUG_EXPECT_TRUE(scheduler.mode() == runtime::ExecutionMode::GPU_SERIAL);
    DEBUG_EXPECT_EQ(scheduler.core_threads(), static_cast<size_t>(2));
}

DEBUG_TEST_F(runtime_scheduler_fixture, scheduler_init_auto_mode) {
    runtime::RuntimeScheduler scheduler;
    scheduler.init(runtime::ExecutionMode::AUTO);
    DEBUG_EXPECT_TRUE(scheduler.is_initialized());
    DEBUG_EXPECT_TRUE(scheduler.mode() == runtime::ExecutionMode::AUTO);
}

// ==============================================================================
// RuntimeScheduler 节点管理测试
// ==============================================================================

DEBUG_TEST_F(runtime_scheduler_fixture, scheduler_initial_node_count) {
    runtime::RuntimeScheduler scheduler;
    scheduler.init(runtime::ExecutionMode::CPU_DAG, 4);
    DEBUG_EXPECT_EQ(scheduler.node_count(), static_cast<size_t>(0));
}

DEBUG_TEST_F(runtime_scheduler_fixture, scheduler_add_node) {
    runtime::RuntimeScheduler scheduler;
    scheduler.init(runtime::ExecutionMode::CPU_DAG, 4);

    auto node = std::make_shared<runtime::DAGNode>();
    int index = scheduler.add_node(node);
    DEBUG_EXPECT_EQ(index, 0);
    DEBUG_EXPECT_EQ(scheduler.node_count(), static_cast<size_t>(1));
}

DEBUG_TEST_F(runtime_scheduler_fixture, scheduler_add_multiple_nodes) {
    runtime::RuntimeScheduler scheduler;
    scheduler.init(runtime::ExecutionMode::CPU_DAG, 4);

    auto node0 = std::make_shared<runtime::DAGNode>();
    auto node1 = std::make_shared<runtime::DAGNode>();
    auto node2 = std::make_shared<runtime::DAGNode>();

    int idx0 = scheduler.add_node(node0);
    int idx1 = scheduler.add_node(node1);
    int idx2 = scheduler.add_node(node2);

    DEBUG_EXPECT_EQ(idx0, 0);
    DEBUG_EXPECT_EQ(idx1, 1);
    DEBUG_EXPECT_EQ(idx2, 2);
    DEBUG_EXPECT_EQ(scheduler.node_count(), static_cast<size_t>(3));
}

DEBUG_TEST_F(runtime_scheduler_fixture, scheduler_get_node) {
    runtime::RuntimeScheduler scheduler;
    scheduler.init(runtime::ExecutionMode::CPU_DAG, 4);

    auto node = std::make_shared<runtime::DAGNode>();
    scheduler.add_node(node);

    auto retrieved = scheduler.node(0);
    DEBUG_EXPECT_TRUE(retrieved != nullptr);
    DEBUG_EXPECT_TRUE(retrieved.get() == node.get());
}

DEBUG_TEST_F(runtime_scheduler_fixture, scheduler_get_node_out_of_range) {
    runtime::RuntimeScheduler scheduler;
    scheduler.init(runtime::ExecutionMode::CPU_DAG, 4);

    auto retrieved = scheduler.node(0);
    DEBUG_EXPECT_TRUE(retrieved == nullptr);
}

DEBUG_TEST_F(runtime_scheduler_fixture, scheduler_get_node_negative_index) {
    runtime::RuntimeScheduler scheduler;
    scheduler.init(runtime::ExecutionMode::CPU_DAG, 4);

    auto retrieved = scheduler.node(-1);
    DEBUG_EXPECT_TRUE(retrieved == nullptr);
}

// ==============================================================================
// RuntimeScheduler wait 测试
// ==============================================================================

DEBUG_TEST_F(runtime_scheduler_fixture, scheduler_wait_without_init) {
    runtime::RuntimeScheduler scheduler;
    // wait 不应崩溃（未初始化状态下直接返回）
    scheduler.wait();
    DEBUG_EXPECT_FALSE(scheduler.is_initialized());
}

// ==============================================================================
// DAGNode 测试
// ==============================================================================

DEBUG_TEST_F(runtime_scheduler_fixture, dag_node_creation) {
    runtime::DAGNode node;
    DEBUG_EXPECT_EQ(node.num_subtasks(), 0);
    DEBUG_EXPECT_EQ(node.weight(), 1);
    DEBUG_EXPECT_TRUE(node.dependencies().empty());
}

DEBUG_TEST_F(runtime_scheduler_fixture, dag_node_set_num_subtasks) {
    runtime::DAGNode node;
    node.set_num_subtasks(4);
    DEBUG_EXPECT_EQ(node.num_subtasks(), 4);
}

DEBUG_TEST_F(runtime_scheduler_fixture, dag_node_set_weight) {
    runtime::DAGNode node;
    node.set_weight(2);
    DEBUG_EXPECT_EQ(node.weight(), 2);
}

DEBUG_TEST_F(runtime_scheduler_fixture, dag_node_set_prepare_fn) {
    runtime::DAGNode node;
    bool called = false;
    node.set_prepare_fn([&called](int /*idx*/) { called = true; });

    // 调用 prepare_fn
    node.prepare_fn()(0);
    DEBUG_EXPECT_TRUE(called);
}

DEBUG_TEST_F(runtime_scheduler_fixture, dag_node_set_subtask_fn) {
    runtime::DAGNode node;
    int captured_id = -1;
    int captured_total = -1;
    node.set_subtask_fn([&captured_id, &captured_total](int id, int total) {
        captured_id = id;
        captured_total = total;
    });

    // 调用 subtask_fn
    node.subtask_fn()(2, 8);
    DEBUG_EXPECT_EQ(captured_id, 2);
    DEBUG_EXPECT_EQ(captured_total, 8);
}

DEBUG_TEST_F(runtime_scheduler_fixture, dag_node_add_dependency) {
    runtime::DAGNode node;
    node.add_dependency(0);
    node.add_dependency(3);

    const auto& deps = node.dependencies();
    DEBUG_EXPECT_EQ(deps.size(), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(deps[0], 0);
    DEBUG_EXPECT_EQ(deps[1], 3);
}

DEBUG_TEST_F(runtime_scheduler_fixture, dag_node_move_semantics) {
    runtime::DAGNode node;
    node.set_num_subtasks(4);
    node.set_weight(5);
    node.add_dependency(0);

    // 移动构造
    runtime::DAGNode moved_node(std::move(node));
    DEBUG_EXPECT_EQ(moved_node.num_subtasks(), 4);
    DEBUG_EXPECT_EQ(moved_node.weight(), 5);
    DEBUG_EXPECT_EQ(moved_node.dependencies().size(), static_cast<size_t>(1));
}

// ==============================================================================
// DAG 并发执行测试（验证 build_dag + forward 的实际调度与拓扑正确性）
// ==============================================================================

DEBUG_TEST_F(runtime_scheduler_fixture, dag_execution_chain_forward) {
    runtime::RuntimeScheduler scheduler;
    scheduler.init(runtime::ExecutionMode::CPU_DAG, 4);

    std::vector<int> order;
    std::mutex m;

    // 链式依赖：0 <- 1 <- 2（2 依赖 1，1 依赖 0）
    auto n0 = std::make_shared<runtime::DAGNode>();
    n0->set_subtask_fn([&](int /*s*/, int /*tot*/) { std::lock_guard<std::mutex> lk(m); order.push_back(0); });
    n0->set_num_subtasks(1);

    auto n1 = std::make_shared<runtime::DAGNode>();
    n1->add_dependency(0);
    n1->set_subtask_fn([&](int /*s*/, int /*tot*/) { std::lock_guard<std::mutex> lk(m); order.push_back(1); });
    n1->set_num_subtasks(1);

    auto n2 = std::make_shared<runtime::DAGNode>();
    n2->add_dependency(1);
    n2->set_subtask_fn([&](int /*s*/, int /*tot*/) { std::lock_guard<std::mutex> lk(m); order.push_back(2); });
    n2->set_num_subtasks(1);

    scheduler.add_node(n0);
    scheduler.add_node(n1);
    scheduler.add_node(n2);

    BasicNetwork net("test", "1");
    Tensor input;
    scheduler.build_dag(net);
    scheduler.forward(net, input);

    // 链式执行必须严格按拓扑序 0,1,2
    DEBUG_EXPECT_EQ(order.size(), static_cast<size_t>(3));
    if (order.size() == 3) {
        DEBUG_EXPECT_EQ(order[0], 0);
        DEBUG_EXPECT_EQ(order[1], 1);
        DEBUG_EXPECT_EQ(order[2], 2);
    }
}

DEBUG_TEST_F(runtime_scheduler_fixture, dag_execution_diamond_order) {
    runtime::RuntimeScheduler scheduler;
    scheduler.init(runtime::ExecutionMode::CPU_DAG, 4);

    std::vector<int> order;
    std::mutex m;
    auto record = [&](int idx) {
        return [&, idx](int /*s*/, int /*tot*/) { std::lock_guard<std::mutex> lk(m); order.push_back(idx); };
    };

    // 菱形：0 根 -> 1、2（并行）；3 依赖 1 与 2
    auto n0 = std::make_shared<runtime::DAGNode>();
    n0->set_subtask_fn(record(0));
    n0->set_num_subtasks(1);

    auto n1 = std::make_shared<runtime::DAGNode>();
    n1->add_dependency(0);
    n1->set_subtask_fn(record(1));
    n1->set_num_subtasks(1);

    auto n2 = std::make_shared<runtime::DAGNode>();
    n2->add_dependency(0);
    n2->set_subtask_fn(record(2));
    n2->set_num_subtasks(1);

    auto n3 = std::make_shared<runtime::DAGNode>();
    n3->add_dependency(1);
    n3->add_dependency(2);
    n3->set_subtask_fn(record(3));
    n3->set_num_subtasks(1);

    scheduler.add_node(n0);
    scheduler.add_node(n1);
    scheduler.add_node(n2);
    scheduler.add_node(n3);

    BasicNetwork net("test", "1");
    Tensor input;
    scheduler.forward(net, input);

    DEBUG_EXPECT_EQ(order.size(), static_cast<size_t>(4));
    if (order.size() == 4) {
        // 根节点 0 必须先执行，汇聚节点 3 必须最后执行
        DEBUG_EXPECT_EQ(order[0], 0);
        DEBUG_EXPECT_EQ(order[3], 3);
        // 1、2 必须在 3 之前
        DEBUG_EXPECT_TRUE(order[1] == 1 || order[1] == 2);
        DEBUG_EXPECT_TRUE(order[2] == 1 || order[2] == 2);
        DEBUG_EXPECT_TRUE(order[1] != order[2]);
    }
}

DEBUG_TEST_F(runtime_scheduler_fixture, dag_prepare_and_subtasks_run_once) {
    runtime::RuntimeScheduler scheduler;
    scheduler.init(runtime::ExecutionMode::CPU_DAG, 4);

    std::atomic<int> prepare_count{0};
    std::atomic<int> subtask_count{0};

    auto node = std::make_shared<runtime::DAGNode>();
    node->set_prepare_fn([&](int /*idx*/) { ++prepare_count; });
    node->set_subtask_fn([&](int /*s*/, int /*tot*/) { ++subtask_count; });
    node->set_num_subtasks(3);

    scheduler.add_node(node);

    BasicNetwork net("test", "1");
    Tensor input;
    scheduler.forward(net, input);

    // prepare 恰好 1 次，子任务 3 次
    DEBUG_EXPECT_EQ(prepare_count.load(), 1);
    DEBUG_EXPECT_EQ(subtask_count.load(), 3);
}

DEBUG_TEST_F(runtime_scheduler_fixture, dag_serial_chain_execution) {
    runtime::RuntimeScheduler scheduler;
    scheduler.init(runtime::ExecutionMode::GPU_SERIAL, 2);

    std::vector<int> order;
    std::mutex m;

    auto n0 = std::make_shared<runtime::DAGNode>();
    n0->set_subtask_fn([&](int /*s*/, int /*tot*/) { std::lock_guard<std::mutex> lk(m); order.push_back(0); });
    n0->set_num_subtasks(1);

    auto n1 = std::make_shared<runtime::DAGNode>();
    n1->add_dependency(0);
    n1->set_subtask_fn([&](int /*s*/, int /*tot*/) { std::lock_guard<std::mutex> lk(m); order.push_back(1); });
    n1->set_num_subtasks(1);

    auto n2 = std::make_shared<runtime::DAGNode>();
    n2->add_dependency(1);
    n2->set_subtask_fn([&](int /*s*/, int /*tot*/) { std::lock_guard<std::mutex> lk(m); order.push_back(2); });
    n2->set_num_subtasks(1);

    scheduler.add_node(n0);
    scheduler.add_node(n1);
    scheduler.add_node(n2);

    BasicNetwork net("test", "1");
    Tensor input;
    scheduler.forward(net, input);

    DEBUG_EXPECT_EQ(order.size(), static_cast<size_t>(3));
    if (order.size() == 3) {
        DEBUG_EXPECT_EQ(order[0], 0);
        DEBUG_EXPECT_EQ(order[1], 1);
        DEBUG_EXPECT_EQ(order[2], 2);
    }
}

DEBUG_TEST_F(runtime_scheduler_fixture, dag_invalid_dependency_reports_error) {
    runtime::RuntimeScheduler scheduler;
    scheduler.init(runtime::ExecutionMode::CPU_DAG, 4);

    // 依赖索引越界，build_dag 应报错并记录 last_error
    auto node = std::make_shared<runtime::DAGNode>();
    node->add_dependency(5);
    scheduler.add_node(node);

    BasicNetwork net("test", "1");
    scheduler.build_dag(net);

    DEBUG_EXPECT_FALSE(scheduler.last_error().empty());
}

// ==============================================================================
// DAG 环检测测试
// ==============================================================================

DEBUG_TEST_F(runtime_scheduler_fixture, dag_cycle_detection_two_node) {
    runtime::RuntimeScheduler scheduler;
    scheduler.init(runtime::ExecutionMode::CPU_DAG, 4);

    // 两节点环：0 → 1 → 0
    auto n0 = std::make_shared<runtime::DAGNode>();
    n0->add_dependency(1);
    n0->set_num_subtasks(1);

    auto n1 = std::make_shared<runtime::DAGNode>();
    n1->add_dependency(0);
    n1->set_num_subtasks(1);

    scheduler.add_node(n0);
    scheduler.add_node(n1);

    BasicNetwork net("test", "1");
    Tensor input;
    scheduler.forward(net, input);

    // 环应被检测到，last_error 非空
    DEBUG_EXPECT_FALSE(scheduler.last_error().empty());
}

DEBUG_TEST_F(runtime_scheduler_fixture, dag_cycle_detection_three_node) {
    runtime::RuntimeScheduler scheduler;
    scheduler.init(runtime::ExecutionMode::CPU_DAG, 4);

    // 三节点环：0 → 1 → 2 → 0
    auto n0 = std::make_shared<runtime::DAGNode>();
    n0->add_dependency(2);
    n0->set_num_subtasks(1);

    auto n1 = std::make_shared<runtime::DAGNode>();
    n1->add_dependency(0);
    n1->set_num_subtasks(1);

    auto n2 = std::make_shared<runtime::DAGNode>();
    n2->add_dependency(1);
    n2->set_num_subtasks(1);

    scheduler.add_node(n0);
    scheduler.add_node(n1);
    scheduler.add_node(n2);

    BasicNetwork net("test", "1");
    Tensor input;
    scheduler.forward(net, input);

    DEBUG_EXPECT_FALSE(scheduler.last_error().empty());
}

DEBUG_TEST_F(runtime_scheduler_fixture, dag_cycle_detection_partial_cycle) {
    runtime::RuntimeScheduler scheduler;
    scheduler.init(runtime::ExecutionMode::CPU_DAG, 4);

    // 部分节点有环：0 → 1 → 2 → 1（环），3 依赖 0（无环但不可达）
    auto n0 = std::make_shared<runtime::DAGNode>();
    n0->set_num_subtasks(1);

    auto n1 = std::make_shared<runtime::DAGNode>();
    n1->add_dependency(0);
    n1->add_dependency(2);  // 2→1 形成环
    n1->set_num_subtasks(1);

    auto n2 = std::make_shared<runtime::DAGNode>();
    n2->add_dependency(1);
    n2->set_num_subtasks(1);

    auto n3 = std::make_shared<runtime::DAGNode>();
    n3->add_dependency(0);
    n3->set_num_subtasks(1);

    scheduler.add_node(n0);
    scheduler.add_node(n1);
    scheduler.add_node(n2);
    scheduler.add_node(n3);

    BasicNetwork net("test", "1");
    Tensor input;
    scheduler.forward(net, input);

    DEBUG_EXPECT_FALSE(scheduler.last_error().empty());
}

DEBUG_TEST_F(runtime_scheduler_fixture, dag_cycle_detection_build_dag) {
    runtime::RuntimeScheduler scheduler;
    scheduler.init(runtime::ExecutionMode::CPU_DAG, 4);

    // 两节点环通过 build_dag 路径检测
    auto n0 = std::make_shared<runtime::DAGNode>();
    n0->add_dependency(1);

    auto n1 = std::make_shared<runtime::DAGNode>();
    n1->add_dependency(0);

    scheduler.add_node(n0);
    scheduler.add_node(n1);

    BasicNetwork net("test", "1");
    scheduler.build_dag(net);

    // build_dag 应检测到环并记录 last_error
    DEBUG_EXPECT_FALSE(scheduler.last_error().empty());
}

DEBUG_TEST_F(runtime_scheduler_fixture, dag_cycle_detection_gpu_serial) {
    runtime::RuntimeScheduler scheduler;
    scheduler.init(runtime::ExecutionMode::GPU_SERIAL, 2);

    // 三节点环在 GPU_SERIAL 模式下也应被检测
    auto n0 = std::make_shared<runtime::DAGNode>();
    n0->add_dependency(2);
    n0->set_num_subtasks(1);

    auto n1 = std::make_shared<runtime::DAGNode>();
    n1->add_dependency(0);
    n1->set_num_subtasks(1);

    auto n2 = std::make_shared<runtime::DAGNode>();
    n2->add_dependency(1);
    n2->set_num_subtasks(1);

    scheduler.add_node(n0);
    scheduler.add_node(n1);
    scheduler.add_node(n2);

    BasicNetwork net("test", "1");
    Tensor input;
    scheduler.forward(net, input);

    DEBUG_EXPECT_FALSE(scheduler.last_error().empty());
}

// ==============================================================================
// main 入口
// ==============================================================================

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
