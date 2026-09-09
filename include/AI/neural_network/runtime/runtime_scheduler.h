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
#include <string>
#include <vector>
#include "dag_node.h"
#include "AI/network/core/bitmap_manager.h"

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
     * @brief 设置位图管理器（可选，用于动态子任务数计算）
     * @param bm 位图管理器指针，传 nullptr 表示禁用位图感知
     */
    void set_bitmap(AI::network::core::bitmap_manager* bm) { bitmap_ = bm; }

    /**
     * @brief 获取位图管理器指针
     * @return 位图管理器指针（可能为 nullptr）
     */
    AI::network::core::bitmap_manager* bitmap() const { return bitmap_; }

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

    /**
     * @brief 获取最近一次执行（build_dag/forward/backward）的错误信息
     * @return 错误描述；空串表示无错误
     */
    std::string last_error() const;

private:
    // PIMPL 私有实现（依赖图 + 并发执行状态）
    struct scheduler_state;
    std::shared_ptr<scheduler_state> st_;

    bool initialized_ = false;
    ExecutionMode mode_ = ExecutionMode::CPU_DAG;
    size_t core_threads_ = 0;
    std::vector<std::shared_ptr<DAGNode>> nodes_;

    // 位图管理器（可选，用于动态子任务数计算）
    AI::network::core::bitmap_manager* bitmap_ = nullptr;

    // 记录执行错误（仅记录首个错误，便于定位）
    std::string last_error_;
    mutable std::mutex error_mutex_;

    // 从 nodes_ 编译依赖图（校验依赖索引合法性，失败返回 nullptr 并设置 last_error_）
    std::shared_ptr<scheduler_state> compile_graph();
    // 记录错误信息（只保留第一条）
    void set_error(const std::string& msg);
    // 触发一次 DAG 执行（CPU_DAG/AUTO 异步提交，GPU_SERIAL 串行同步）
    void execute();
    // 串行执行（GPU 模式：拓扑序顺序执行每个节点的 prepare + 子任务）
    void execute_serial();
    // 提交单个节点：inter-op 执行 prepare，分发 intra-op 子任务到线程池
    static void submit_node(std::shared_ptr<scheduler_state> st, int index);
    // 节点完成回调（Continuation）：派生就绪下游依赖 + 完成计数递减
    static void on_node_complete(std::shared_ptr<scheduler_state> st, int index);
};

} // namespace runtime
} // namespace AI::neural_network
