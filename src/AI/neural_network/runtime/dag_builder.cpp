// dag_builder.cpp - DAG构建器实现
// 将 NetworkConfig 转换为可执行的 DAG（拓扑排序 + 创建算子 + 构建调度器）
//
// 实现要点：
// 1. 拓扑排序：Kahn算法计算算子执行顺序，检测环
// 2. 创建算子：从 OperatorRegistry 按类型创建 + dynamic_cast 调 setup
// 3. 创建 DAGNode：设置依赖关系和 prepare_fn（从 router 取输入 → forward → 存入 router）
// 4. 构建 RuntimeScheduler：add_node + init(CPU_DAG)

// 注意：operator_registry.h 必须在 dag_builder.h 之前包含，
// 否则 AI::neural_network::runtime 命名空间会导致 runtime::registry::TypeRegistry 解析失败
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/core/tensor.h"

// 具体算子头文件（供 dynamic_cast + setup / forward_multi 调用）
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/dense_operator.h"
#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/operators/sppf_operator.h"
#include "AI/neural_network/operators/detect_head_operator.h"
#include "AI/neural_network/operators/concat_operator.h"

#include <queue>
#include <set>
#include <algorithm>

namespace AI::neural_network::runtime {

// ==============================================================================
// 辅助函数：对有 setup() 的算子类型调用 setup(config)
// ==============================================================================

namespace {

/**
 * @brief 尝试对算子调用 setup(config)
 *
 * 对已知需要 setup 的算子类型（Conv2d, BatchNorm, Dense, C2f, SPPF, DetectHead），
 * 通过 dynamic_cast 调用其 setup 方法。其他类型（Silu, Concat, Upsample 等）
 * 无需 setup，直接返回成功。
 */
mylib::result<void> try_setup_operator(
    const std::shared_ptr<OperatorBase>& op,
    const OperatorConfig& config)
{
    if (auto* conv = dynamic_cast<operators::Conv2dOperator*>(op.get())) {
        return conv->setup(config);
    }
    if (auto* bn = dynamic_cast<operators::BatchNormOperator*>(op.get())) {
        return bn->setup(config);
    }
    if (auto* dense = dynamic_cast<operators::DenseOperator*>(op.get())) {
        return dense->setup(config);
    }
    if (auto* c2f = dynamic_cast<operators::C2fOperator*>(op.get())) {
        return c2f->setup(config);
    }
    if (auto* sppf = dynamic_cast<operators::SPPFOperator*>(op.get())) {
        return sppf->setup(config);
    }
    if (auto* detect = dynamic_cast<operators::DetectHeadOperator*>(op.get())) {
        return detect->setup(config);
    }
    // Silu, Concat, Upsample, Pooling, Activation 等无需 setup
    return mylib::result<void>::success();
}

} // anonymous namespace

// ==============================================================================
// build_adjacency：从 connections 构建邻接表
// ==============================================================================

std::map<std::string, std::vector<std::string>> DAGBuilder::build_adjacency(
    const std::vector<Connection>& connections)
{
    std::map<std::string, std::vector<std::string>> adjacency;
    for (const auto& conn : connections) {
        adjacency[conn.from].push_back(conn.to);
    }
    return adjacency;
}

// ==============================================================================
// get_dependencies：获取某个算子的所有输入依赖名称
// ==============================================================================

std::vector<std::string> DAGBuilder::get_dependencies(
    const std::string& name,
    const std::vector<Connection>& connections)
{
    // 收集所有 to == name 的连接
    std::vector<std::pair<int, std::string>> indexed_deps; // (input_index, from_name)
    for (const auto& conn : connections) {
        if (conn.to == name) {
            indexed_deps.emplace_back(conn.input_index, conn.from);
        }
    }

    // 按 input_index 排序（-1 的排在最后，按出现顺序）
    std::stable_sort(indexed_deps.begin(), indexed_deps.end(),
        [](const auto& a, const auto& b) {
            if (a.first == -1 && b.first == -1) return false;
            if (a.first == -1) return false;
            if (b.first == -1) return true;
            return a.first < b.first;
        });

    std::vector<std::string> deps;
    deps.reserve(indexed_deps.size());
    for (const auto& [idx, from] : indexed_deps) {
        deps.push_back(from);
    }
    return deps;
}

// ==============================================================================
// topological_sort：Kahn 算法拓扑排序 + 环检测
// ==============================================================================

mylib::result<std::vector<std::string>> DAGBuilder::topological_sort(
    const std::vector<OperatorConfig>& operators,
    const std::vector<Connection>& connections)
{
    // 构建算子名称集合
    std::set<std::string> op_names;
    for (const auto& op : operators) {
        if (!op.name.empty()) {
            op_names.insert(op.name);
        }
    }

    // 构建邻接表和入度表
    auto adjacency = build_adjacency(connections);
    std::map<std::string, int> indegree;

    // 初始化所有算子的入度为 0
    for (const auto& name : op_names) {
        indegree[name] = 0;
    }

    // 根据 connections 计算入度
    for (const auto& conn : connections) {
        if (op_names.count(conn.to) && op_names.count(conn.from)) {
            indegree[conn.to]++;
        }
    }

    // Kahn 算法
    std::queue<std::string> queue;
    for (const auto& [name, deg] : indegree) {
        if (deg == 0) {
            queue.push(name);
        }
    }

    std::vector<std::string> sorted;
    sorted.reserve(op_names.size());

    while (!queue.empty()) {
        auto current = queue.front();
        queue.pop();
        sorted.push_back(current);

        if (adjacency.count(current)) {
            for (const auto& neighbor : adjacency[current]) {
                if (--indegree[neighbor] == 0) {
                    queue.push(neighbor);
                }
            }
        }
    }

    // 环检测：如果排序结果数量不等于算子数量，说明存在环
    if (sorted.size() != op_names.size()) {
        return mylib::result<std::vector<std::string>>::failure(
            mylib::error_code::invalid_argument,
            "DAGBuilder::topological_sort: 检测到环，无法进行拓扑排序。"
            " 算子数=" + std::to_string(op_names.size()) +
            "，排序结果=" + std::to_string(sorted.size()));
    }

    return mylib::result<std::vector<std::string>>::success(std::move(sorted));
}

// ==============================================================================
// build：从 NetworkConfig 构建 DAG
// ==============================================================================

mylib::result<std::unique_ptr<DAGBuildResult>> DAGBuilder::build(
    const NetworkConfig& config)
{
    // ── Step 1: 拓扑排序 ──
    auto sort_result = topological_sort(config.operators, config.connections);
    if (!sort_result.ok()) {
        return mylib::result<std::unique_ptr<DAGBuildResult>>::failure(
            sort_result.error(), sort_result.message());
    }
    const auto& sorted_names = sort_result.value();

    // 构建 算子名 → 配置 的映射
    std::map<std::string, const OperatorConfig*> name_to_config;
    for (const auto& op : config.operators) {
        if (!op.name.empty()) {
            name_to_config[op.name] = &op;
        }
    }

    // 构建 算子名 → 拓扑序索引 的映射
    std::map<std::string, int> name_to_index;
    for (int i = 0; i < static_cast<int>(sorted_names.size()); ++i) {
        name_to_index[sorted_names[i]] = i;
    }

    // ── Step 2: 创建算子实例 ──
    auto result = std::make_unique<DAGBuildResult>();
    result->scheduler = std::make_unique<RuntimeScheduler>();
    result->operators.reserve(sorted_names.size());
    result->operator_names = sorted_names;

    for (const auto& name : sorted_names) {
        auto config_it = name_to_config.find(name);
        if (config_it == name_to_config.end() || !config_it->second) {
            return mylib::result<std::unique_ptr<DAGBuildResult>>::failure(
                mylib::error_code::not_found,
                "DAGBuilder::build: 算子 [" + name + "] 未在配置中找到");
        }
        const auto& op_config = *config_it->second;

        // 从注册表创建算子
        auto create_result = registry::OperatorRegistry::create(op_config.type);
        if (!create_result.ok()) {
            return mylib::result<std::unique_ptr<DAGBuildResult>>::failure(
                create_result.error(),
                "DAGBuilder::build: 创建算子 [" + name + "] (type=" + op_config.type
                + ") 失败: " + create_result.error_string());
        }

        auto op = create_result.value();

        // 调用 setup(config)
        auto setup_result = try_setup_operator(op, op_config);
        if (!setup_result.ok()) {
            return mylib::result<std::unique_ptr<DAGBuildResult>>::failure(
                setup_result.error(),
                "DAGBuilder::build: 算子 [" + name + "] setup 失败: "
                + setup_result.error_string());
        }

        result->operators.push_back(std::move(op));
    }

    // ── Step 3: 创建 DAGNode ──
    // router 指针在 lambda 中使用，生命周期由 DAGBuildResult 保证（同构）
    TensorRouter* router_ptr = &result->router;

    for (int i = 0; i < static_cast<int>(sorted_names.size()); ++i) {
        const std::string node_name = sorted_names[i];
        auto node = std::make_shared<DAGNode>();
        auto op = result->operators[i];

        // 获取该算子的所有输入依赖名称
        auto deps = get_dependencies(node_name, config.connections);

        // 添加依赖节点索引
        for (const auto& dep_name : deps) {
            auto dep_it = name_to_index.find(dep_name);
            if (dep_it != name_to_index.end()) {
                node->add_dependency(dep_it->second);
            }
        }

        if (deps.size() <= 1) {
            // 单输入或无输入：使用 forward(input)
            std::string dep_name = deps.empty() ? std::string() : deps[0];

            node->set_prepare_fn([router_ptr, op, node_name, dep_name](int) {
                if (dep_name.empty()) {
                    return;
                }
                const Tensor& input = router_ptr->get(dep_name);
                auto fwd_result = op->forward(input);
                if (fwd_result.ok()) {
                    router_ptr->store(node_name, fwd_result.value());
                }
            });
        } else {
            // 多输入：尝试 forward_multi（Concat, DetectHead 等）
            bool is_concat = (dynamic_cast<operators::ConcatOperator*>(op.get()) != nullptr);
            bool is_detect = (dynamic_cast<operators::DetectHeadOperator*>(op.get()) != nullptr);

            if (is_concat) {
                auto concat_ptr = std::static_pointer_cast<operators::ConcatOperator>(op);
                node->set_prepare_fn([router_ptr, concat_ptr, node_name, deps](int) {
                    std::vector<Tensor> inputs = router_ptr->get_multi(deps);
                    auto fwd_result = concat_ptr->forward_multi(inputs);
                    if (fwd_result.ok()) {
                        router_ptr->store(node_name, fwd_result.value());
                    }
                });
            } else if (is_detect) {
                auto detect_ptr = std::static_pointer_cast<operators::DetectHeadOperator>(op);
                node->set_prepare_fn([router_ptr, detect_ptr, node_name, deps](int) {
                    std::vector<Tensor> inputs = router_ptr->get_multi(deps);
                    auto fwd_result = detect_ptr->forward_multi(inputs);
                    if (fwd_result.ok()) {
                        router_ptr->store(node_name, fwd_result.value());
                    }
                });
            } else {
                // 其他多输入算子：取第一个输入使用 forward
                node->set_prepare_fn([router_ptr, op, node_name, deps](int) {
                    if (!deps.empty()) {
                        const Tensor& input = router_ptr->get(deps[0]);
                        auto fwd_result = op->forward(input);
                        if (fwd_result.ok()) {
                            router_ptr->store(node_name, fwd_result.value());
                        }
                    }
                });
            }
        }

        result->scheduler->add_node(node);
    }

    // ── Step 4: 初始化调度器 ──
    result->scheduler->init(ExecutionMode::CPU_DAG);

    return mylib::result<std::unique_ptr<DAGBuildResult>>::success(std::move(result));
}

} // namespace AI::neural_network::runtime
