// dag_scheduler.cpp - DAG执行引擎实现
// 非阻塞Continuation模式：inter-op 提交 subtask 到 thread::pool 后立即返回，
// 最后一个 subtask 自动触发 on_node_complete

#include "AI/network/core/dag_scheduler.h"
#include "AI/network/core/bitmap_manager.h"
#include "thread/pool.hpp"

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
    state->bitmap_ = bitmap_; // 注入位图管理器

    // 两阶段初始化：先创建所有节点，再设置依赖关系。
    // 这是必要的，因为反向传播的依赖方向与拓扑序相反（消费者索引 > 生产者），
    // 导致依赖节点可能在当前节点之后才被创建。
    for (int i = 0; i < num_nodes; ++i) {
        state->nodes[static_cast<size_t>(i)] = std::make_unique<node_state>();
        int prereq = static_cast<int>(dependencies[static_cast<size_t>(i)].size());
        state->nodes[static_cast<size_t>(i)]->prereq_count.store(prereq, std::memory_order_relaxed);
    }

    for (int i = 0; i < num_nodes; ++i) {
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
// 设置节点权重（计算量加权调度）
// ============================================================================

void dag_scheduler::set_node_weight(int node_index, int weight) {
    assert(state_ && "dag_scheduler not initialized");
    assert(node_index >= 0 &&
           node_index < static_cast<int>(state_->nodes.size()));

    state_->nodes[static_cast<size_t>(node_index)]->weight = weight;
}

// ============================================================================
// 执行: 提交所有根节点(prereq_count==0)为inter-op任务
// ============================================================================

void dag_scheduler::execute() {
    assert(state_ && "dag_scheduler not initialized");

    print(MES::_log, "<dag_scheduler> [DIAG] execute 开始 total_nodes={}", state_->total_nodes);

    // 复位完成计数
    state_->completed_count.store(0, std::memory_order_relaxed);

    // 检查物理线程池是否已初始化（不自动初始化，由应用层管理）
    auto& pool = thread::get_pool();
    if (!pool.is_initialized()) {
        print(MES::_err, "<dag_scheduler> 错误：物理线程池未初始化，请先调用 thread::get_pool().init()");
        return;
    }

    // 收集所有根节点到优先级队列（加锁初始化，但 execute 单线程时只是防御性）
    std::vector<int> initial_ready;
    {
        std::lock_guard<std::mutex> lock(state_->ready_mutex);
        for (int i = 0; i < state_->total_nodes; ++i) {
            auto& np = state_->nodes[static_cast<size_t>(i)];
            if (np && np->prereq_count.load(std::memory_order_acquire) == 0) {
                state_->ready_nodes_.emplace(np->weight, i);
            }
        }

        // 在锁内全部取出，锁外提交（避免 submit 后 on_node_complete 重入死锁）
        while (!state_->ready_nodes_.empty()) {
            auto [weight, idx] = state_->ready_nodes_.top();
            state_->ready_nodes_.pop();
            initial_ready.push_back(idx);
        }
    }
    print(MES::_log, "<dag_scheduler> [DIAG] execute 初始就绪节点数={}", initial_ready.size());
    for (int idx : initial_ready) {
        print(MES::_log, "<dag_scheduler> [DIAG] execute 提交根节点 idx={}", idx);
        submit_node(state_, idx);
    }
    print(MES::_log, "<dag_scheduler> [DIAG] execute 完成");
}

// ============================================================================
// 等待: 阻塞直至所有节点完成
// ============================================================================

void dag_scheduler::wait() {
    assert(state_ && "dag_scheduler not initialized");

    print(MES::_log, "<dag_scheduler> [DIAG] wait 开始 total_nodes={}", state_->total_nodes);
    std::unique_lock<std::mutex> lock(state_->cv_mutex);
    state_->cv.wait(lock, [this]() {
        return state_->completed_count.load(std::memory_order_acquire) >=
               state_->total_nodes;
    });
    print(MES::_log, "<dag_scheduler> [DIAG] wait 结束 completed={}", state_->completed_count.load());
}

// ============================================================================
// 复位
// ============================================================================

void dag_scheduler::reset() {
    print(MES::_log, "<dag_scheduler> [DIAG] reset 开始 state_={}", (void*)state_.get());
    // 清空优先级队列
    if (state_) {
        state_->ready_nodes_ = decltype(state_->ready_nodes_){};
    }
    state_.reset();
    print(MES::_log, "<dag_scheduler> [DIAG] reset 完成");
}

// ============================================================================
// 提交节点（非阻塞Continuation模式）
//
// 设计要点：
//   1. CAS原子化确保单次提交
//   2. inter-op 执行 prepare_fn 后分发 subtask 到 thread::pool
//   3. inter-op 立即返回，不等待 subtask
//   4. 最后一个 subtask 触发 on_node_complete（Continuation）
//   5. 零子任务节点：prepare_fn 后直接完成
//
// 安全依据：
//   - 所有 subtask 写不相交的 channels/slice 区间（conv_layer 已保证）
//   - pending_subtasks 的 fetch_sub 为原子操作，无竞争
//   - 无线程角色隔离，所有线程平等消费任务
// ============================================================================

void dag_scheduler::submit_node(std::shared_ptr<shared_state> state,
                                int node_index) {
    assert(state && "shared_state is null");
    assert(node_index >= 0 &&
           node_index < static_cast<int>(state->nodes.size()));

    auto& node = state->nodes[static_cast<size_t>(node_index)];

    // [DIAG] submit_node 入口
    print(MES::_log, "<dag_scheduler> [DIAG] submit_node 入口 node={} subtasks={} pending_subtasks={}",
          node_index, node->num_subtasks, node->pending_subtasks.load());

    // CAS: 0 → -1，确保单次提交
    int expected = 0;
    if (!node->pending_subtasks.compare_exchange_strong(
            expected, -1, std::memory_order_acq_rel)) {
        print(MES::_log, "<dag_scheduler> [DIAG] submit_node CAS失败 node={} expected=0 actual={}", node_index, expected);
        return; // 已被提交，跳过
    }

    print(MES::_log, "<dag_scheduler> [DIAG] submit_node CAS成功 node={}", node_index);

    // ===== 动态微调逻辑：去中心化 + 采样 =====
    int effective_subtasks = node->num_subtasks;
    if (state->bitmap_ && node->num_subtasks > 1) {
        // 静态采样：使用节点自己的原子计数器（去中心化）
        int count = node->submit_count.fetch_add(1, std::memory_order_relaxed);

        // 每 8 次提交检查一次（count & 7 == 0）
        if ((count & 7) == 0) {
            // 削减用均值（稳），恢复用瞬时值（快）
            size_t avg_pending = state->bitmap_->pending_intra_avg();
            size_t pending = state->bitmap_->pending_intra_tasks();
            size_t core = state->bitmap_->core_threads();

            int new_effective;
            // 削减用均值：平滑波动
            if (avg_pending > core * 3) {
                new_effective = std::max(1, node->num_subtasks / 2);
            } else if (avg_pending > core * 2) {
                new_effective = std::max(1, node->num_subtasks * 3 / 4);
            } else {
                // 恢复用瞬时值：负载降下来立即恢复全量
                new_effective = (pending <= core) ? node->num_subtasks : node->effective_subtasks.load(std::memory_order_relaxed);
            }

            // 原子写，其他线程读到的要么是旧值要么是新值
            node->effective_subtasks.store(new_effective, std::memory_order_release);
        }

        // 读取当前生效值（可能被更新）
        int cached = node->effective_subtasks.load(std::memory_order_acquire);
        if (cached > 0) {
            effective_subtasks = cached;
        }
    } else {
        // 无位图或单子任务：直接使用原始值
        node->effective_subtasks.store(node->num_subtasks, std::memory_order_release);
    }
    // ===== 动态微调逻辑结束 =====

    if (effective_subtasks > 0) {
        auto& pool = thread::get_pool();
        // inter-op：prepare_fn + 分发 subtask
        // 注意：lambda 捕获 effective_subtasks（值拷贝），确保一致性
        pool.submit([state, node_index, effective_subtasks]() {
            auto& n = state->nodes[static_cast<size_t>(node_index)];

            print(MES::_log, "<dag_scheduler> [DIAG] inter-op lambda 开始 node={} effective_subtasks={}", node_index, effective_subtasks);

            // prepare（im2col 等同步操作）
            if (n->prepare_fn) {
                print(MES::_log, "<dag_scheduler> [DIAG] prepare_fn 执行 node={}", node_index);
                n->prepare_fn(node_index);
                print(MES::_log, "<dag_scheduler> [DIAG] prepare_fn 完成 node={}", node_index);
            }

            // 分发 subtask 到线程池（本线程立即返回）
            int total = effective_subtasks;
            print(MES::_log, "<dag_scheduler> [DIAG] inter-op 开始分发 subtask node={} total={}", node_index, total);
            // 局部原子计数器，初始化在 subtask 提交之前，无竞态
            auto counter = std::make_shared<std::atomic<int>>(total);
            for (int s = 0; s < total; ++s) {
                // 通知位图管理器：intra-op 任务已提交
                if (state->bitmap_) {
                    state->bitmap_->on_task_submitted(task_tag::INTRA_OP);
                }
                print(MES::_log, "<dag_scheduler> [DIAG] 提交 subtask node={}/{}", node_index, s);
                thread::get_pool().submit_lightweight([state, node_index, s, total, counter]() {
                    print(MES::_log, "<dag_scheduler> [DIAG] subtask lambda 开始 node={}/{}", node_index, s);
                    auto& n = state->nodes[static_cast<size_t>(node_index)];
                    try {
                        if (n->subtask_fn) {
                            print(MES::_log, "<dag_scheduler> [DIAG] subtask_fn 执行 node={}/{}", node_index, s);
                            n->subtask_fn(s, total);
                            print(MES::_log, "<dag_scheduler> [DIAG] subtask_fn 完成 node={}/{}", node_index, s);
                        }
                    } catch (const std::exception& e) {
                        print(MES::_err, "<dag_scheduler> 节点 {} 的 subtask[{}] 异常: {}", node_index, s, e.what());
                    } catch (...) {
                        print(MES::_err, "<dag_scheduler> 节点 {} 的 subtask[{}] 异常(未知类型)", node_index, s);
                    }
                    // 统一走 counter 递减路径：无论成功或异常，都递减并检查是否为最后一个
                    int remaining = counter->fetch_sub(1, std::memory_order_acq_rel);
                    print(MES::_log, "<dag_scheduler> [DIAG] subtask 完成 node={}/{} remaining={}", node_index, s, remaining);
                    if (remaining == 1) {
                        print(MES::_log, "<dag_scheduler> [DIAG] 最后一个subtask, 触发 on_node_complete node={}", node_index);
                        on_node_complete(state, node_index);
                    }
                    // 通知位图管理器：intra-op 任务已完成
                    if (state->bitmap_) {
                        state->bitmap_->on_task_completed(task_tag::INTRA_OP);
                    }
                    print(MES::_log, "<dag_scheduler> [DIAG] subtask lambda 退出 node={}/{}", node_index, s);
                });
            }
            print(MES::_log, "<dag_scheduler> [DIAG] inter-op 分发完毕 node={}", node_index);
        });
    } else {
        // 零子任务：prepare_fn 后直接完成
        auto& pool = thread::get_pool();
        pool.submit([state, node_index]() {
            auto& n = state->nodes[static_cast<size_t>(node_index)];
            print(MES::_log, "<dag_scheduler> [DIAG] 零子任务 lambda 开始 node={}", node_index);
            if (n->prepare_fn) {
                try {
                    n->prepare_fn(node_index);
                } catch (const std::exception& e) {
                    print(MES::_err, "<dag_scheduler> 节点 {} 的 prepare_fn 异常: {}", node_index, e.what());
                    on_node_complete(state, node_index);
                    throw;
                } catch (...) {
                    print(MES::_err, "<dag_scheduler> 节点 {} 的 prepare_fn 异常(未知类型)", node_index);
                    on_node_complete(state, node_index);
                    throw;
                }
            }
            print(MES::_log, "<dag_scheduler> [DIAG] 零子任务完成, 触发 on_node_complete node={}", node_index);
            on_node_complete(state, node_index);
        });
    }
}

// ============================================================================
// 节点完成回调(Continuation)
// ============================================================================

void dag_scheduler::on_node_complete(std::shared_ptr<shared_state> state,
                                     int node_index) {
    assert(state && "shared_state is null");
    assert(node_index >= 0 &&
           node_index < static_cast<int>(state->nodes.size()));

    auto& node = state->nodes[static_cast<size_t>(node_index)];

    print(MES::_log, "<dag_scheduler> [DIAG] on_node_complete 入口 node={}", node_index);

    // 通知所有依赖本节点的节点 + 收集就绪节点（加锁保护 priority_queue）
    std::vector<int> ready_nodes;
    {
        std::lock_guard<std::mutex> lock(state->ready_mutex);

        print(MES::_log, "<dag_scheduler> [DIAG] on_node_complete dependents.size={} node={}",
              node->dependents.size(), node_index);

        for (int dep_idx : node->dependents) {
            auto& dep = state->nodes[static_cast<size_t>(dep_idx)];
            int prev = dep->prereq_count.fetch_sub(1, std::memory_order_acq_rel);
            if (prev == 1) {
                // 节点就绪：推入优先级队列（按权重排序）
                print(MES::_log, "<dag_scheduler> [DIAG] 节点就绪 dep={} weight={}", dep_idx, dep->weight);
                state->ready_nodes_.emplace(dep->weight, dep_idx);
            }
        }

        // 在锁内全部取出，锁外提交（避免 submit_node 后 on_node_complete 重入死锁）
        while (!state->ready_nodes_.empty()) {
            auto [weight, idx] = state->ready_nodes_.top();
            state->ready_nodes_.pop();
            ready_nodes.push_back(idx);
        }
    }
    print(MES::_log, "<dag_scheduler> [DIAG] on_node_complete ready_nodes.size={}", ready_nodes.size());
    for (int idx : ready_nodes) {
        print(MES::_log, "<dag_scheduler> [DIAG] on_node_complete 提交后续节点 idx={}", idx);
        submit_node(state, idx);
    }

    // 更新整体完成进度
    int completed = state->completed_count.fetch_add(1, std::memory_order_release) + 1;
    print(MES::_log, "<dag_scheduler> [DIAG] on_node_complete 完成进度 {}/{}", completed, state->total_nodes);
    if (completed == state->total_nodes) {
        print(MES::_log, "<dag_scheduler> [DIAG] 所有节点完成, 通知 wait");
        std::lock_guard<std::mutex> lock(state->cv_mutex);
        state->cv.notify_all();
    }
}

} // namespace core
} // namespace network
} // namespace AI
