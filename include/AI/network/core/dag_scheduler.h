// dag_scheduler.h - DAG执行引擎
// 非阻塞Continuation模式：inter-op 提交 subtask 到 thread::pool 后立即返回，
// 最后一个 subtask 自动触发 on_node_complete
// 不再依赖 ai_scheduler 的角色隔离，直接使用 thread::pool

#pragma once

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <queue>
#include <vector>

namespace AI {
namespace network {
namespace core {

class bitmap_manager; // 前向声明

/**
 * dag_scheduler - DAG执行引擎
 *
 * 非阻塞Continuation模式：
 *   inter-op 只执行 prepare_fn（im2col 等同步快路径），
 *   将 subtask 分发到 thread::pool 后立即返回（无线程角色隔离）。
 *   最后一个 subtask 自动触发 on_node_complete，驱动 DAG 拓扑推进。
 *
 * 用法示例:
 *   dag_scheduler sched;
 *   sched.init(layer_count, dependencies);
 *   for (int i = 0; i < layer_count; ++i)
 *       sched.set_node_fn(i, prepare_fn, slice_fn, num_slices);
 *   sched.execute();
 *   sched.wait();
 *
 * 执行流程:
 *   1. execute() 找出根节点,提交到 thread::pool
 *   2. inter-op 执行 prepare_fn,分发 subtask 到线程池,立即返回
 *   3. 最后一个 subtask 完成时触发 on_node_complete
 *   4. on_node_complete 递减依赖计数,就绪节点被提交
 *   5. 全部节点完成时 wait() 被唤醒
 */
class dag_scheduler {
public:
    dag_scheduler();
    ~dag_scheduler();

    // 不可拷贝(允许移动,资源为shared_ptr,天然可移动)
    dag_scheduler(const dag_scheduler&) = delete;
    dag_scheduler& operator=(const dag_scheduler&) = delete;
    dag_scheduler(dag_scheduler&&) = default;
    dag_scheduler& operator=(dag_scheduler&&) = default;

    /**
     * 初始化DAG
     * @param num_nodes     节点总数
     * @param dependencies  dependencies[i]是节点i的前置节点索引列表
     */
    void init(int num_nodes, const std::vector<std::vector<int>>& dependencies);

    /**
     * 设置节点执行函数
     * @param node_index   节点索引
     * @param prepare_fn   准备函数,在inter-op任务中同步执行(如im2col),可为nullptr
     *                     prepare_fn(node_index)
     * @param subtask_fn   子任务函数,在intra-op任务中执行
     *                     subtask_fn(subtask_id, total_subtasks)
     * @param num_subtasks 该节点需要多少个intra-op子任务(0表示无子任务)
     */
    void set_node_fn(int node_index,
                     std::function<void(int)> prepare_fn,
                     std::function<void(int, int)> subtask_fn,
                     int num_subtasks);

    /**
     * 设置节点权重（计算量加权调度）
     * 权重越大表示计算量越大（FLOPs越高），优先调度执行。
     * 必须在 init() 之后、execute() 之前调用。
     * 默认权重为 0。
     * @param node_index 节点索引
     * @param weight     权重值（越大越优先）
     */
    void set_node_weight(int node_index, int weight);

    /**
     * 以DAG并行执行所有节点
     * 非阻塞返回(wait()阻塞等待完成)
     */
    void execute();

    /**
     * 阻塞等待所有节点执行完毕
     */
    void wait();

    /**
     * 复位,允许复用
     */
    void reset();

    /**
     * 检查是否已初始化
     */
    bool is_initialized() const { return state_ != nullptr; }

    /**
     * 关联位图管理器（用于任务计数追踪）
     * 必须在 init() 之后、execute() 之前调用
     */
    void set_bitmap(bitmap_manager* bm) { bitmap_ = bm; }

private:
    // 每个节点的状态
    // 注意: std::atomic不可拷贝/移动,因此通过unique_ptr间接存储
    struct node_state {
        std::atomic<int> prereq_count{0};       // 剩余未完成的前置节点数
        std::vector<int> dependents;             // 依赖本节点的节点索引列表
        std::function<void(int)> prepare_fn;     // 准备函数(inter-op中同步执行)
        std::function<void(int,int)> subtask_fn; // 子任务函数(intra-op中执行)
        int num_subtasks = 0;                    // 子任务总数
        int weight = 0;                          // 节点权重（FLOPs 加权）
        std::atomic<int> pending_subtasks{0};    // CAS提交守卫（0=未提交, -1=已提交）

        // 动态微调状态
        std::atomic<int> submit_count{0};        // 提交计数（采样用，每8次检查一次）
        std::atomic<int> effective_subtasks{0};  // 生效的子任务数（0=未计算）

        node_state() = default;
        // 禁止拷贝/移动(因atomic成员)
        node_state(const node_state&) = delete;
        node_state& operator=(const node_state&) = delete;
        node_state(node_state&&) = delete;
        node_state& operator=(node_state&&) = delete;
    };

    // 跨线程共享状态(通过shared_ptr传递给异步lambda)
    struct shared_state {
        std::vector<std::unique_ptr<node_state>> nodes;
        std::atomic<int> completed_count{0};
        int total_nodes = 0;
        bitmap_manager* bitmap_ = nullptr; // 位图管理器（可选，任务计数追踪）

        // 优先级队列：按权重降序排列（高 FLOPs 节点优先）
        // 比较器：权重相同时按节点索引升序（FIFO 保序）
        struct ready_node_cmp {
            bool operator()(const std::pair<int, int>& a,
                            const std::pair<int, int>& b) const {
                if (a.first != b.first) return a.first < b.first; // 权重升序（堆顶最大）
                return a.second > b.second; // 权重相同：索引大的排后面
            }
        };
        std::priority_queue<std::pair<int, int>,
                            std::vector<std::pair<int, int>>,
                            ready_node_cmp> ready_nodes_;

        // ready_nodes_ 互斥锁（防止 on_node_complete 多线程并发 push/pop）
        std::mutex ready_mutex;

        // wait()同步
        std::mutex cv_mutex;
        std::condition_variable cv;
    };

    std::shared_ptr<shared_state> state_;
    bitmap_manager* bitmap_ = nullptr; // 保存引用，在 init 时注入到 state_

    // 提交节点为inter-op任务(静态方法,通过shared_state操作)
    static void submit_node(std::shared_ptr<shared_state> state, int node_index);

    // 节点完成回调(最后一个intra-op子任务调用,触发Continuation)
    static void on_node_complete(std::shared_ptr<shared_state> state, int node_index);
};

} // namespace core
} // namespace network
} // namespace AI
