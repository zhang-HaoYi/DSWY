// dag_node.h - DAG节点接口定义
// 提供DAG执行引擎的节点抽象
//
// 功能：
// - DAGNode DAG节点（准备函数、子任务函数、依赖关系、权重）

#pragma once

#include <cstdint>
#include <functional>
#include <vector>

namespace AI::neural_network {

// 前向声明
class Tensor;

namespace runtime {

/**
 * @brief DAG节点
 *
 * 表示DAG中的一个计算节点，包含：
 * - prepare_fn: 准备函数（在inter-op中同步执行）
 * - subtask_fn: 子任务函数（在intra-op中执行）
 * - dependencies: 依赖节点索引列表
 * - weight: 节点权重（用于优先级调度）
 */
class DAGNode {
public:
    DAGNode();
    ~DAGNode() = default;

    // 禁止拷贝（允许移动）
    DAGNode(const DAGNode&) = delete;
    DAGNode& operator=(const DAGNode&) = delete;
    DAGNode(DAGNode&&) = default;
    DAGNode& operator=(DAGNode&&) = default;

    /**
     * @brief 设置准备函数
     * @param fn 准备函数 void(int node_index)
     */
    void set_prepare_fn(std::function<void(int)> fn);

    /**
     * @brief 设置子任务函数
     * @param fn 子任务函数 void(int subtask_id, int total_subtasks)
     */
    void set_subtask_fn(std::function<void(int, int)> fn);

    /**
     * @brief 设置子任务数量
     * @param num 子任务数量
     */
    void set_num_subtasks(int num);

    /**
     * @brief 根据位图动态设置子任务数量
     *
     * 当 bitmap 可用时，num_subtasks 由位图中置位（set bit）的数量动态决策，
     * 而非静态配置。适用于 intra-op 并行度随运行时可用资源（如空闲线程、
     * 亲和掩码）变化的场景。
     *
     * @param bitmap 位图，每个 set bit 代表一个活跃子任务
     * @return 实际设置的子任务数量（popcount）
     */
    int set_subtasks_by_bitmap(uint64_t bitmap);

    /**
     * @brief 设置节点权重
     * @param weight 权重值（越大越优先）
     */
    void set_weight(int weight);

    /**
     * @brief 添加依赖节点
     * @param node_index 依赖节点索引
     */
    void add_dependency(int node_index);

    /**
     * @brief 获取准备函数
     * @return 准备函数
     */
    const std::function<void(int)>& prepare_fn() const { return prepare_fn_; }

    /**
     * @brief 获取子任务函数
     * @return 子任务函数
     */
    const std::function<void(int, int)>& subtask_fn() const { return subtask_fn_; }

    /**
     * @brief 获取子任务数量
     * @return 子任务数量
     */
    int num_subtasks() const { return num_subtasks_; }

    /**
     * @brief 获取节点权重
     * @return 权重值
     */
    int weight() const { return weight_; }

    /**
     * @brief 获取依赖节点列表
     * @return 依赖节点索引列表
     */
    const std::vector<int>& dependencies() const { return dependencies_; }

private:
    std::function<void(int)> prepare_fn_;           ///< 准备函数
    std::function<void(int, int)> subtask_fn_;      ///< 子任务函数
    int num_subtasks_ = 0;                          ///< 子任务数量
    int weight_ = 1;                                ///< 节点权重
    std::vector<int> dependencies_;                 ///< 依赖节点索引列表
};

} // namespace runtime
} // namespace AI::neural_network
