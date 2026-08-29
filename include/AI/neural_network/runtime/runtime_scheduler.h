// runtime_scheduler.h - 运行时调度器接口定义
// 提供基于DAG的网络执行调度器
//
// 功能：
// - ExecutionMode 执行模式（CPU_DAG / GPU_SERIAL / AUTO）
// - RuntimeScheduler 运行时调度器（DAG构建、前向/反向传播调度）

#pragma once

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>
#include "dag_node.h"

namespace AI::neural_network {

// 前向声明
class Network;

namespace runtime {

// 执行模式
enum class ExecutionMode {
    CPU_DAG,    // CPU模式：DAG位图并发
    GPU_SERIAL, // GPU模式：串行执行
    AUTO        // 自动选择
};

/**
 * @brief 运行时调度器
 *
 * 管理网络的DAG构建和执行调度，支持：
 * - CPU模式下DAG位图并发（inter-op和intra-op两层并行）
 * - GPU模式下串行执行
 * - 动态负载均衡（通过位图管理器监控pending任务数）
 */
class RuntimeScheduler {
public:
    RuntimeScheduler();
    ~RuntimeScheduler();

    // 禁止拷贝和移动
    RuntimeScheduler(const RuntimeScheduler&) = delete;
    RuntimeScheduler& operator=(const RuntimeScheduler&) = delete;
    RuntimeScheduler(RuntimeScheduler&&) = delete;
    RuntimeScheduler& operator=(RuntimeScheduler&&) = delete;

    /**
     * @brief 初始化调度器
     * @param mode 执行模式
     * @param core_threads 核心线程数（0表示自动检测）
     */
    void init(ExecutionMode mode, size_t core_threads = 0);

    /**
     * @brief 构建DAG
     * @param network 网络引用
     */
    void build_dag(const Network& network);

    /**
     * @brief 执行前向传播
     * @param network 网络引用
     * @param input 输入张量
     */
    void forward(Network& network, const Tensor& input);

    /**
     * @brief 执行反向传播
     * @param network 网络引用
     * @param grad 梯度张量
     */
    void backward(Network& network, const Tensor& grad);

    /**
     * @brief 等待所有任务完成
     */
    void wait();

    /**
     * @brief 检查是否已初始化
     * @return true 已初始化
     */
    bool is_initialized() const { return initialized_; }

    /**
     * @brief 获取执行模式
     * @return 当前执行模式
     */
    ExecutionMode mode() const { return mode_; }

    /**
     * @brief 获取核心线程数
     * @return 核心线程数
     */
    size_t core_threads() const { return core_threads_; }

    /**
     * @brief 获取DAG节点数量
     * @return DAG节点数量
     */
    size_t node_count() const { return nodes_.size(); }

    /**
     * @brief 添加DAG节点
     * @param node DAG节点
     * @return 节点索引
     */
    int add_node(std::shared_ptr<DAGNode> node);

    /**
     * @brief 获取DAG节点
     * @param index 节点索引
     * @return DAG节点指针
     */
    std::shared_ptr<DAGNode> node(int index) const;

    /**
     * @brief 获取所有DAG节点
     * @return DAG节点列表
     */
    const std::vector<std::shared_ptr<DAGNode>>& nodes() const { return nodes_; }

private:
    bool initialized_ = false;
    ExecutionMode mode_ = ExecutionMode::CPU_DAG;
    size_t core_threads_ = 0;
    std::vector<std::shared_ptr<DAGNode>> nodes_;

    // wait() 同步机制
    std::mutex wait_mutex_;
    std::condition_variable wait_cv_;
    std::atomic<int> pending_tasks_{0};
};

} // namespace runtime
} // namespace AI::neural_network
