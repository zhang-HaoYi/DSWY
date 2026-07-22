// dag_scheduler.h - DAG执行引擎
// 基于ai_scheduler实现非阻塞Continuation模式的算子间并行
// 对应设计规范:
//   [S4] 核心调度流程 (inter-op任务绝不阻塞等待intra-op子任务)
//   [S5] 死锁规避 (线程角色隔离,不可重入/自旋)
//   [S6] 数据流 (完成回调→递减依赖计数→提交就绪节点)

#pragma once

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

namespace AI {
namespace network {
namespace core {

/**
 * dag_scheduler - DAG执行引擎
 *
 * 基于ai_scheduler的Inter-op/Intra-op任务调度体系,
 * 实现非阻塞Continuation模式的算子间并行。
 *
 * 用法示例:
 *   dag_scheduler sched;
 *   sched.init(layer_count, dependencies); // dependencies[i] = i的前置层索引列表
 *   for (int i = 0; i < layer_count; ++i)
 *       sched.set_node_fn(i, prepare_fn, slice_fn, num_slices);
 *   sched.execute();
 *   sched.wait();
 *
 * 执行流程:
 *   1. execute() 找出prereq_count==0的根节点,提交为inter-op任务
 *   2. inter-op任务执行prepare_fn(同步快路径),然后提交intra-op切片
 *   3. inter-op任务返回,不阻塞等待intra-op
 *   4. 最后一个intra-op切片完成时,触发on_node_complete回调
 *   5. on_node_complete递减依赖节点的prereq_count;若为0则提交该节点
 *   6. 所有节点完成时,wait()被唤醒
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

private:
    // 每个节点的状态
    // 注意: std::atomic不可拷贝/移动,因此通过unique_ptr间接存储
    struct node_state {
        std::atomic<int> prereq_count{0};       // 剩余未完成的前置节点数
        std::vector<int> dependents;             // 依赖本节点的节点索引列表
        std::function<void(int)> prepare_fn;     // 准备函数(inter-op中同步执行)
        std::function<void(int,int)> subtask_fn; // 子任务函数(intra-op中执行)
        int num_subtasks = 0;                    // 子任务总数
        std::atomic<int> pending_subtasks{0};    // 剩余未完成的子任务数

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

        // wait()同步
        std::mutex cv_mutex;
        std::condition_variable cv;
    };

    std::shared_ptr<shared_state> state_;

    // 提交节点为inter-op任务(静态方法,通过shared_state操作)
    static void submit_node(std::shared_ptr<shared_state> state, int node_index);

    // 节点完成回调(最后一个intra-op子任务调用,触发Continuation)
    static void on_node_complete(std::shared_ptr<shared_state> state, int node_index);
};

} // namespace core
} // namespace network
} // namespace AI
