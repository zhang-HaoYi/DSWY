// dag_scheduler.cpp - DAG执行引擎实现
// 基于ai_scheduler实现非阻塞Continuation模式的算子间并行

#include "AI/network/core/dag_scheduler.h"
#include "AI/network/core/scheduler.h"

#include <cassert>
#include <memory>
#include <utility>

namespace AI {
namespace network {
namespace core {

// ============================================================================
// 构造函数/析构函数
// ============================================================================

dag_scheduler::dag_scheduler() = default;
dag_scheduler::~dag_scheduler() = default;

// ============================================================================
// 初始化: 解析依赖关系,构建DAG的prereq_count和dependents
// ============================================================================

void dag_scheduler::init(int num_nodes,
                         const std::vector<std::vector<int>>& dependencies) {
    auto state = std::make_shared<shared_state>();
    state->nodes.resize(static_cast<size_t>(num_nodes));
    state->total_nodes = num_nodes;

    for (int i = 0; i < num_nodes; ++i) {
        auto& np = state->nodes[static_cast<size_t>(i)];
        np = std::make_unique<node_state>();

        int prereq = static_cast<int>(dependencies[static_cast<size_t>(i)].size());
        np->prereq_count.store(prereq, std::memory_order_relaxed);

        // 为每个前置节点的dependents添加当前节点
        for (int dep : dependencies[static_cast<size_t>(i)]) {
            assert(dep >= 0 && dep < num_nodes);
            state->nodes[static_cast<size_t>(dep)]->dependents.push_back(i);
        }
    }

    state_ = std::move(state);
}

// ============================================================================
// 设置节点执行函数
// ============================================================================

void dag_scheduler::set_node_fn(int node_index,
                                std::function<void(int)> prepare_fn,
                                std::function<void(int, int)> subtask_fn,
                                int num_subtasks) {
    assert(state_ && "dag_scheduler not initialized");
    assert(node_index >= 0 &&
           node_index < static_cast<int>(state_->nodes.size()));
    assert(num_subtasks >= 0 && "num_subtasks must be >= 0");

    auto& np = state_->nodes[static_cast<size_t>(node_index)];
    np->prepare_fn = std::move(prepare_fn);
    np->subtask_fn = std::move(subtask_fn);
    np->num_subtasks = num_subtasks;
}

// ============================================================================
// 执行: 提交所有根节点(prereq_count==0)为inter-op任务
// ============================================================================

void dag_scheduler::execute() {
    assert(state_ && "dag_scheduler not initialized");

    // 复位完成计数
    state_->completed_count.store(0, std::memory_order_relaxed);

    // 确保ai_scheduler已初始化
    auto& scheduler = ai_scheduler::get_instance();
    if (!scheduler.is_initialized()) {
        scheduler.init();
    }

    // 提交所有根节点(无前置依赖)
    for (int i = 0; i < state_->total_nodes; ++i) {
        auto& np = state_->nodes[static_cast<size_t>(i)];
        if (np && np->prereq_count.load(std::memory_order_acquire) == 0) {
            submit_node(state_, i);
        }
    }
}

// ============================================================================
// 等待: 阻塞直至所有节点完成
// ============================================================================

void dag_scheduler::wait() {
    assert(state_ && "dag_scheduler not initialized");

    std::unique_lock<std::mutex> lock(state_->cv_mutex);
    state_->cv.wait(lock, [this]() {
        return state_->completed_count.load(std::memory_order_acquire) >=
               state_->total_nodes;
    });
}

// ============================================================================
// 复位
// ============================================================================

void dag_scheduler::reset() {
    state_.reset();
}

// ============================================================================
// 提交节点为inter-op任务(静态)
//
// 设计规范[S6]数据流:
//   1. CAS原子化确保单次提交(防execute()和on_node_complete()同时提交同一节点)
//   2. 提交inter-op任务(所有子任务在inter-op内按序执行)
//   3. inter-op执行prepare_fn + 所有subtask_fn
//   4. inter-op完成后触发on_node_complete(Continuation)
//
// 不提交intra-op任务的原因:
//   ai_scheduler的bi-thread角色中,INTER线程不读取自己的intra_deque,
//   若inter-op提交intra-op,会导致INTER线程忙等active_tasks_而饿死INTRA线程.
//   因此所有子任务在inter-op内按序执行,inter-op间仍可通过DAG调度并行.
//
// 设计规范[S5]死锁规避:
//   - 所有工作均在inter-op内完成,无需inter/intra角色交互
//   - inter-op绝不阻塞等待
// ============================================================================

void dag_scheduler::submit_node(std::shared_ptr<shared_state> state,
                                int node_index) {
    assert(state && "shared_state is null");
    assert(node_index >= 0 &&
           node_index < static_cast<int>(state->nodes.size()));

    auto& node = state->nodes[static_cast<size_t>(node_index)];

    // 使用CAS原子操作确保单次提交:
    // pending_subtasks == 0 (初始态) → 设为 num_subtasks, 当前线程获得提交权
    // pending_subtasks != 0           → 已有线程提交, 当前线程跳过
    int expected = 0;
    if (!node->pending_subtasks.compare_exchange_strong(
            expected, node->num_subtasks, std::memory_order_acq_rel)) {
        return; // 已被其他线程提交,跳过重复
    }

    if (node->num_subtasks > 0) {
        // 所有子任务在inter-op内按序执行:
        // 不提交intra-op任务以避免线程角色不匹配(INTER线程不读取自己的intra_deque)
        // 导致的竞态: INTER线程提交intra-op后忙等active_tasks_, INTRA线程被饿死
        ai_scheduler::get_instance().submit_inter(
            [state, node_index]() {
                auto& n = state->nodes[static_cast<size_t>(node_index)];

                if (n->prepare_fn) {
                    n->prepare_fn(node_index);
                }

                for (int s = 0; s < n->num_subtasks; ++s) {
                    if (n->subtask_fn) {
                        n->subtask_fn(s, n->num_subtasks);
                    }
                }

                on_node_complete(state, node_index);
            });
    } else {
        // 零子任务: prepare_fn后直接完成
        ai_scheduler::get_instance().submit_inter(
            [state, node_index]() {
                auto& n = state->nodes[static_cast<size_t>(node_index)];

                if (n->prepare_fn) {
                    n->prepare_fn(node_index);
                }

                on_node_complete(state, node_index);
            });
    }
}

// ============================================================================
// 节点完成回调(Continuation)
//
// 设计规范[S6]数据流:
//   1. 遍历当前节点的所有dependents
//   2. 对每个dependent递减prereq_count
//   3. 若递减后为0,该dependent的所有前置已满足,提交它
//   4. 递增completed_count;若全部完成则唤醒wait()
// ============================================================================

void dag_scheduler::on_node_complete(std::shared_ptr<shared_state> state,
                                     int node_index) {
    assert(state && "shared_state is null");
    assert(node_index >= 0 &&
           node_index < static_cast<int>(state->nodes.size()));

    auto& node = state->nodes[static_cast<size_t>(node_index)];

    // 通知所有依赖本节点的节点
    for (int dep_idx : node->dependents) {
        auto& dep = state->nodes[static_cast<size_t>(dep_idx)];
        int prev = dep->prereq_count.fetch_sub(1, std::memory_order_acq_rel);
        // 若prev==1,递减后为0,表示所有前置依赖已满足
        if (prev == 1) {
            submit_node(state, dep_idx);
        }
    }

    // 追踪整体完成进度
    int completed = state->completed_count.fetch_add(1, std::memory_order_release) + 1;
    if (completed == state->total_nodes) {
        // 所有节点完成,唤醒wait()
        std::lock_guard<std::mutex> lock(state->cv_mutex);
        state->cv.notify_all();
    }
}

} // namespace core
} // namespace network
} // namespace AI
