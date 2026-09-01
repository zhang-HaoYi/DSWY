// dag_builder.h - DAG构建器接口定义
// 将 NetworkConfig 转换为可执行的 DAG（RuntimeScheduler + TensorRouter + 算子列表）
//
// 功能：
// - DAGBuildResult 构建结果（调度器 + 路由表 + 算子列表）
// - DAGBuilder 静态工具类（拓扑排序 + 创建算子 + 构建调度器）
//
// 设计说明：
// - DAGBuilder 是纯静态工具类，build() 方法完成全部构建流程
// - 返回 unique_ptr<DAGBuildResult>（因 RuntimeScheduler 禁止拷贝/移动）
// - 全程 mylib::result，不抛异常

#pragma once

#include "AI/neural_network/core/config.h"
#include "AI/neural_network/runtime/tensor_router.h"
#include "AI/neural_network/runtime/runtime_scheduler.h"
#include "AI/neural_network/core/operator.h"
#include <vector>
#include <memory>
#include <map>
#include <string>

namespace AI::neural_network::runtime {

/**
 * @brief DAG构建结果
 *
 * 包含运行时执行所需的全部组件：
 * - scheduler: DAG调度器（管理节点、依赖和并发执行）
 * - router: 张量路由表（节点间数据传递）
 * - operators: 算子实例列表（按拓扑序排列）
 * - operator_names: 算子名称列表（与 operators 一一对应）
 */
struct DAGBuildResult {
    std::unique_ptr<RuntimeScheduler> scheduler;   ///< DAG调度器（非拷贝/移动，使用unique_ptr）
    TensorRouter router;                            ///< 张量路由表
    std::vector<std::shared_ptr<OperatorBase>> operators;  ///< 算子实例（拓扑序）
    std::vector<std::string> operator_names;        ///< 算子名称（与 operators 一一对应）
    std::vector<Connection> connections;            ///< 实际生效的连接（含自动融合后的重连；运行时路由以此为唯一准则）
};

/**
 * @brief DAG构建器（静态工具类）
 *
 * 将 NetworkConfig 转换为可执行的 DAG：
 * 1. 拓扑排序确定算子执行顺序
 * 2. 从 OperatorRegistry 创建算子实例并 setup
 * 3. 为每个算子创建 DAGNode，设置依赖和 prepare_fn
 * 4. 构建 RuntimeScheduler
 */
class DAGBuilder {
public:
    /**
     * @brief 从 NetworkConfig 构建 DAG
     * @param config 网络配置（含算子列表和连接关系）
     * @return 构建结果（调度器 + 路由表 + 算子列表）
     */
    static mylib::result<std::unique_ptr<DAGBuildResult>> build(const NetworkConfig& config);

    /**
     * @brief 从 connections 构建邻接表
     * @param connections 连接列表
     * @return 邻接表：source -> [target1, target2, ...]
     */
    static std::map<std::string, std::vector<std::string>> build_adjacency(
        const std::vector<Connection>& connections);

    /**
     * @brief Kahn算法拓扑排序
     * @param operators 算子配置列表
     * @param connections 连接列表
     * @return 拓扑排序后的算子名称列表；失败（环检测）返回错误
     */
    static mylib::result<std::vector<std::string>> topological_sort(
        const std::vector<OperatorConfig>& operators,
        const std::vector<Connection>& connections);

    /**
     * @brief 获取某个算子的所有输入依赖名称
     * @param name 算子名称
     * @param connections 连接列表
     * @return 依赖的源节点名称列表（按 input_index 排序）
     */
    static std::vector<std::string> get_dependencies(
        const std::string& name,
        const std::vector<Connection>& connections);
};

} // namespace AI::neural_network::runtime
