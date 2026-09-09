// runtime_scheduler.cpp - 运行时调度器实现
// 基于DAG的非阻塞 Continuation 并发执行引擎：
//   - CPU_DAG / AUTO：inter-op 提交（prepare + 分发 intra-op 子任务到线程池）后立即返回，
//     最后一个子任务自动触发 on_node_complete（Continuation），并按权重优先派生就绪下游。
//   - GPU_SERIAL：串行执行（拓扑序顺序执行每个节点的 prepare + 子任务）。
//   - 全节点完成计数由 pending_tasks_ 维护，wait() 阻塞直至归零。
//
// 参考已有 cpu 并发模型（dag_scheduler），在 new branch 内独立实现，不依赖旧模块位图管理器。

#include "AI/neural_network/runtime/runtime_scheduler.h"
#include "AI/neural_network/core/cpu_dispatch.h"
#include "AI/neural_network/core/gemm.h"
#include "AI/network/core/bitmap_manager.h"
#include "thread/pool.hpp"

#include <queue>
#include <mutex>
#include <cassert>

namespace AI::neural_network::runtime {

// ==============================================================================
// RuntimeScheduler::scheduler_state（私有实现）
//   - nodes:          节点快照（shared_ptr，保证异步执行期间生命周期稳定）
//   - prereq:         每节点未满足的前置依赖数（就绪调度用）
//   - dependents:     反向依赖表（节点完成时派生下游）
//   - ready:          就绪队列（按节点权重降序，动态负载均衡的基础）
//
// 提交唯一性由调度不变量保证：每个节点的 prereq 仅在最后一个前置依赖完成时归零一次，
// 从而只被推入 ready 队列一次、提交一次，无需额外的防重入原子标志。
// ==============================================================================
struct RuntimeScheduler::scheduler_state {
    std::vector<std::shared_ptr<DAGNode>> nodes;      // 节点快照
    std::vector<std::size_t> prereq;                  // 前置依赖计数（仅在 ready_mutex 内读改写）
    std::vector<std::vector<int>> dependents;         // 反向依赖（index 完成 -> 通知 dependents）
    std::mutex ready_mutex;                           // ready 队列保护（提交在锁外进行，防重入死锁）
    std::priority_queue<std::pair<int, int>> ready;   // (weight, index) 权重大者优先

    // 位图管理器快照（从 RuntimeScheduler::bitmap_ 复制，供 static 回调访问）
    AI::network::core::bitmap_manager* bitmap = nullptr;

    // wait() 完成同步（static 回调经本状态访问，避免依赖调度器实例）
    std::atomic<int> pending_nodes{0};                // 尚未完成的节点数（归零表示全部完成）
    std::mutex completion_mutex;                      // wait 条件变量锁
    std::condition_variable completion_cv;            // wait 唤醒条件
};

RuntimeScheduler::RuntimeScheduler() = default;

RuntimeScheduler::~RuntimeScheduler() = default;

// ==============================================================================
// 初始化：设置执行模式、核心线程数，并确保物理线程池就绪（幂等，不重复 init）
// ==============================================================================
void RuntimeScheduler::init(ExecutionMode mode, size_t core_threads) {
    initialized_ = false;
    mode_ = mode;
    last_error_.clear();

    // 核心线程数：0 表示取线程池当前核心线程数（自动检测）
    auto& pool = thread::get_pool();
    if (core_threads == 0) {
        core_threads_ = pool.is_initialized() ? pool.core_threads() : 0;
    } else {
        core_threads_ = core_threads;
    }
    if (core_threads_ == 0) {
        core_threads_ = std::thread::hardware_concurrency();
    }

    // 物理线程池仅在未初始化时初始化一次（thread_pool::init 重复调用会抛异常）
    if (!pool.is_initialized()) {
        pool.init(core_threads_);
    }

    // CPU 能力检测（只执行一次，结果缓存到 CPUDispatch 单例），自动选择最佳 GEMM 实现
    core::CPUDispatch::instance().init();
    auto best_impl = core::CPUDispatch::instance().best_gemm_impl();
    print(MES::_inf, "<RuntimeScheduler> CPU GEMM实现: {}",
          core::gemm_impl_to_string(best_impl));

    initialized_ = true;
}

// ==============================================================================
// 记录错误（只保留第一条，便于定位根因）
// ==============================================================================
void RuntimeScheduler::set_error(const std::string& msg) {
    std::lock_guard<std::mutex> lock(error_mutex_);
    if (last_error_.empty()) {
        last_error_ = msg;
    }
}

std::string RuntimeScheduler::last_error() const {
    std::lock_guard<std::mutex> lock(error_mutex_);
    return last_error_;
}

// ==============================================================================
// 编译依赖图：从 nodes_ 构建 prereq / dependents，校验依赖索引合法性
// 返回新分配的 scheduler_state（每次执行独立副本，天然支持多次执行复位）
// ==============================================================================
std::shared_ptr<RuntimeScheduler::scheduler_state> RuntimeScheduler::compile_graph() {
    auto st = std::make_shared<scheduler_state>();
    const size_t n = nodes_.size();

    st->nodes = nodes_;
    st->prereq.assign(n, 0);
    st->dependents.assign(n, {});

    for (size_t i = 0; i < n; ++i) {
        for (int dep : nodes_[i]->dependencies()) {
            // 校验依赖索引合法性：非负、不越界、不可自依赖
            if (dep < 0 || dep >= static_cast<int>(n) || dep == static_cast<int>(i)) {
                set_error("DAG 节点 " + std::to_string(i) + " 的依赖索引无效或自依赖: " +
                          std::to_string(dep));
                return nullptr;
            }
            ++st->prereq[i];
            st->dependents[static_cast<size_t>(dep)].push_back(static_cast<int>(i));
        }
    }

    // ── Kahn 环检测 ──
    // 复制入度表，将所有入度为 0 的节点入队，逐步移除边，
    // 若最终处理的节点数 < 总节点数，则存在环。
    std::vector<std::size_t> indegree = st->prereq;
    std::queue<int> q;
    for (size_t i = 0; i < n; ++i) {
        if (indegree[i] == 0) {
            q.push(static_cast<int>(i));
        }
    }

    std::size_t visited = 0;
    while (!q.empty()) {
        int cur = q.front();
        q.pop();
        ++visited;
        for (int downstream : st->dependents[static_cast<size_t>(cur)]) {
            if (--indegree[static_cast<size_t>(downstream)] == 0) {
                q.push(downstream);
            }
        }
    }

    if (visited < n) {
        set_error("DAG 存在环，无法编译依赖图（" +
                  std::to_string(visited) + "/" + std::to_string(n) +
                  " 个节点可被调度）");
        return nullptr;
    }

    return st;
}

// ==============================================================================
// 构建 DAG：将当前节点图编译为可调度结构，供后续 forward/backward 复用
// 依赖合法性与环检测在首次执行时由 compile_graph 完成
// ==============================================================================
void RuntimeScheduler::build_dag(const Network& /*network*/) {
    if (!initialized_) {
        set_error("调度器未初始化（请先调用 init）");
        print(MES::_war, "<RuntimeScheduler> build_dag 失败：调度器未初始化");
        return;
    }

    st_ = compile_graph();
    if (!st_) {
        print(MES::_err, "<RuntimeScheduler> build_dag 失败：{}", last_error());
    }
}

// ==============================================================================
// 提交单个节点（非阻塞 Continuation）
//   - CAS 0 -> -1 保证节点单次提交
//   - inter-op：prepare_fn 在提交任务中执行；随后分发子任务到线程池
//   - 每个子任务结束时递减共享 counter，最后一个子任务触发 on_node_complete
//   - 零子任务节点：prepare_fn 完成后直接 on_node_complete
// ==============================================================================
void RuntimeScheduler::submit_node(std::shared_ptr<scheduler_state> st, int index) {
    if (!st || index < 0 || index >= static_cast<int>(st->nodes.size())) {
        return;
    }

    // 提交唯一性由调度不变量保证：节点仅在其 prereq 归零时进入 ready 队列一次
    auto& node = st->nodes[static_cast<size_t>(index)];
    int eff = node->num_subtasks();
    if (eff < 0) eff = 0;

    // 位图感知：当 bitmap_manager 可用时，动态计算子任务数以适配当前系统负载
    // （仅在原值 > 0 时覆盖，零子任务节点不受影响）
    if (eff > 0 && st->bitmap) {
        eff = st->bitmap->decide_subtask_count(eff);
        if (eff < 1) eff = 1;
    }

    if (eff > 0) {
        // inter-op：prepare + 分发 intra-op 子任务（每个子任务写不相交的切片区间）
        thread::get_pool().submit_lightweight([st, index, eff]() {
            auto& nd = st->nodes[static_cast<size_t>(index)];
            try {
                if (nd->prepare_fn()) {
                    nd->prepare_fn()(index);
                }
            } catch (const std::exception& e) {
                print(MES::_err, "<RuntimeScheduler> 节点 {} prepare 异常: {}", index, e.what());
            } catch (...) {
                print(MES::_err, "<RuntimeScheduler> 节点 {} prepare 异常(未知类型)", index);
            }

            // 局部原子计数器，在子任务提交前初始化，无竞态
            auto counter = std::make_shared<std::atomic<int>>(eff);
            for (int s = 0; s < eff; ++s) {
                thread::get_pool().submit_lightweight([st, index, s, eff, counter]() {
                    try {
                        auto& n = st->nodes[static_cast<size_t>(index)];
                        if (n->subtask_fn()) {
                            n->subtask_fn()(s, eff);
                        }
                    } catch (const std::exception& e) {
                        print(MES::_err, "<RuntimeScheduler> 节点 {}/{} 子任务异常: {}",
                              index, s, e.what());
                    } catch (...) {
                        print(MES::_err, "<RuntimeScheduler> 节点 {}/{} 子任务异常(未知类型)", index, s);
                    }
                    // 无论成功或异常，都递减并检查是否为最后一个
                    int remaining = counter->fetch_sub(1, std::memory_order_acq_rel);
                    if (remaining == 1) {
                        on_node_complete(st, index);
                    }
                });
            }
        });
    } else {
        // 零子任务节点：prepare_fn 后直接完成
        thread::get_pool().submit_lightweight([st, index]() {
            try {
                auto& n = st->nodes[static_cast<size_t>(index)];
                if (n->prepare_fn()) {
                    n->prepare_fn()(index);
                }
            } catch (const std::exception& e) {
                print(MES::_err, "<RuntimeScheduler> 节点 {} prepare 异常: {}", index, e.what());
            } catch (...) {
                print(MES::_err, "<RuntimeScheduler> 节点 {} prepare 异常(未知类型)", index);
            }
            on_node_complete(st, index);
        });
    }
}

// ==============================================================================
// 节点完成回调（Continuation）
//   - 锁内：递减下游 prereq，就绪节点按权重推入 ready；并在锁内全部取出
//   - 锁外：提交就绪节点（避免 on_node_complete 重入提交导致的死锁）
//   - 最后递减 pending_tasks_，归零时通知 wait()
// ==============================================================================
void RuntimeScheduler::on_node_complete(std::shared_ptr<scheduler_state> st, int index) {
    if (!st) {
        return;
    }

    std::vector<int> ready;
    {
        std::lock_guard<std::mutex> lock(st->ready_mutex);
        for (int dep : st->dependents[static_cast<size_t>(index)]) {
            auto& cnt = st->prereq[static_cast<size_t>(dep)];
            if (cnt > 0) {
                --cnt;
            }
            if (cnt == 0) {
                st->ready.emplace(st->nodes[static_cast<size_t>(dep)]->weight(), dep);
            }
        }
        // 在锁内全部取出，锁外提交，避免提交递归导致的锁重入
        while (!st->ready.empty()) {
            ready.push_back(st->ready.top().second);
            st->ready.pop();
        }
    }

    // 先派生下就绪下游，再递减自身完成计数，保证 pending_nodes 单调平衡
    for (int idx : ready) {
        st->pending_nodes.fetch_add(1, std::memory_order_acq_rel);
        submit_node(st, idx);
    }

    int left = st->pending_nodes.fetch_sub(1, std::memory_order_acq_rel);
    if (left == 1) {
        // 最后一个节点完成：唤醒 wait()
        std::lock_guard<std::mutex> lock(st->completion_mutex);
        st->completion_cv.notify_all();
    }
}

// ==============================================================================
// 触发一次 DAG 执行（异步并发路径）
// ==============================================================================
void RuntimeScheduler::execute() {
    if (!initialized_) {
        set_error("调度器未初始化（请先调用 init）");
        print(MES::_war, "<RuntimeScheduler> execute 失败：调度器未初始化");
        return;
    }

    auto& pool = thread::get_pool();
    if (!pool.is_initialized()) {
        set_error("物理线程池未初始化（请先调用 init）");
        print(MES::_err, "<RuntimeScheduler> execute 失败：物理线程池未初始化");
        return;
    }

    // 每次执行编译一份全新依赖图（天然复位状态，支持重复执行）
    auto st = compile_graph();
    if (!st) {
        print(MES::_err, "<RuntimeScheduler> execute 失败：{}", last_error());
        return;
    }
    if (st->nodes.empty()) {
        print(MES::_war, "<RuntimeScheduler> execute 警告：无 DAG 节点，跳过执行");
        return;
    }
    // 记录本次执行状态（供 wait() 等待完成）
    st_ = st;
    // 传播位图管理器到调度状态（供 static submit_node 动态计算子任务数）
    st->bitmap = bitmap_;

    // 复位完成计数，收集根节点（prereq==0），锁内取出、锁外提交
    st->pending_nodes.store(0, std::memory_order_release);
    std::vector<int> initial;
    {
        std::lock_guard<std::mutex> lock(st->ready_mutex);
        for (size_t i = 0; i < st->nodes.size(); ++i) {
            if (st->prereq[i] == 0) {
                st->ready.emplace(st->nodes[i]->weight(), static_cast<int>(i));
            }
        }
        while (!st->ready.empty()) {
            initial.push_back(st->ready.top().second);
            st->ready.pop();
        }
    }
    for (int idx : initial) {
        st->pending_nodes.fetch_add(1, std::memory_order_acq_rel);
        submit_node(st, idx);
    }
}

// ==============================================================================
// 串行执行（GPU_SERIAL：拓扑序顺序执行，无并发）
// ==============================================================================
void RuntimeScheduler::execute_serial() {
    if (!initialized_) {
        set_error("调度器未初始化（请先调用 init）");
        print(MES::_war, "<RuntimeScheduler> execute_serial 失败：调度器未初始化");
        return;
    }

    auto st = compile_graph();
    if (!st) {
        print(MES::_err, "<RuntimeScheduler> execute_serial 失败：{}", last_error());
        return;
    }
    if (st->nodes.empty()) {
        print(MES::_war, "<RuntimeScheduler> execute_serial 警告：无 DAG 节点，跳过执行");
        return;
    }

    // Kahn 拓扑排序（compile_graph 已保证无环，此处仅排序）
    const size_t n = st->nodes.size();
    std::vector<std::size_t> cur = st->prereq;
    std::vector<char> done(n, 0);
    std::vector<int> order;
    order.reserve(n);
    for (size_t step = 0; step < n; ++step) {
        int pick = -1;
        for (size_t i = 0; i < n; ++i) {
            if (!done[i] && cur[i] == 0) {
                pick = static_cast<int>(i);
                break;
            }
        }
        if (pick < 0) {
            // 防御性检查：compile_graph 已保证无环，此分支理论上不可达
            set_error("DAG 存在环，无法进行拓扑排序");
            print(MES::_err, "<RuntimeScheduler> 串行执行失败：DAG 存在环");
            return;
        }
        done[static_cast<size_t>(pick)] = 1;
        order.push_back(pick);
        for (int d : st->dependents[static_cast<size_t>(pick)]) {
            if (cur[static_cast<size_t>(d)] > 0) {
                --cur[static_cast<size_t>(d)];
            }
        }
    }

    // 依拓扑序顺序执行每个节点的 prepare + 子任务
    for (int idx : order) {
        auto& node = st->nodes[static_cast<size_t>(idx)];
        if (node->prepare_fn()) {
            node->prepare_fn()(idx);
        }
        int tot = node->num_subtasks();
        if (tot < 0) tot = 0;
        for (int s = 0; s < tot; ++s) {
            if (node->subtask_fn()) {
                node->subtask_fn()(s, tot);
            }
        }
    }
}

// ==============================================================================
// 前向传播：触发一次 DAG 执行并等待完成
// 注：DAG 节点的 prepare/subtask 回调内完成实际算子计算（网络结构已并入节点）
// ==============================================================================
void RuntimeScheduler::forward(Network& /*network*/, const Tensor& /*input*/) {
    if (!initialized_) {
        return;
    }
    if (mode_ == ExecutionMode::GPU_SERIAL) {
        execute_serial();
        return;
    }
    execute();
    wait();
}

// ==============================================================================
// 反向传播：触发一次 DAG 执行并等待完成
// ==============================================================================
void RuntimeScheduler::backward(Network& /*network*/, const Tensor& /*grad*/) {
    if (!initialized_) {
        return;
    }
    if (mode_ == ExecutionMode::GPU_SERIAL) {
        execute_serial();
        return;
    }
    execute();
    wait();
}

// ==============================================================================
// 等待所有任务完成（阻塞直至 pending_tasks_ 归零）
// ==============================================================================
void RuntimeScheduler::wait() {
    if (!initialized_) {
        return;
    }
    auto st = st_; // 最近一次执行的依赖图状态（execute 时设置）
    if (!st) {
        return;
    }
    std::unique_lock<std::mutex> lock(st->completion_mutex);
    st->completion_cv.wait(lock, [st]() {
        return st->pending_nodes.load(std::memory_order_acquire) <= 0;
    });
}

// ==============================================================================
// 节点管理
// ==============================================================================
int RuntimeScheduler::add_node(std::shared_ptr<DAGNode> node) {
    int index = static_cast<int>(nodes_.size());
    nodes_.push_back(std::move(node));
    return index;
}

std::shared_ptr<DAGNode> RuntimeScheduler::node(int index) const {
    if (index < 0 || index >= static_cast<int>(nodes_.size())) {
        return nullptr;
    }
    return nodes_[static_cast<size_t>(index)];
}

} // namespace AI::neural_network::runtime