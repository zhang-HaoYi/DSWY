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
#include "AI/neural_network/core/layout.h"

// 具体算子头文件（供 dynamic_cast + setup / forward_multi 调用）
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/dense_operator.h"
#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/operators/sppf_operator.h"
#include "AI/neural_network/operators/detect_head_operator.h"
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/operators/conv_bn_silu_operator.h"
#include "AI/neural_network/operators/activation_operator.h"

#include "message/print.hpp"  // LOG_WARN

#include <queue>
#include <set>
#include <algorithm>
#include <optional>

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
    if (auto* cbs = dynamic_cast<operators::ConvBnSiLUOperator*>(op.get())) {
        return cbs->setup(config);
    }
    if (auto* act = dynamic_cast<operators::ActivationOperator*>(op.get())) {
        return act->setup(config);
    }
    // Silu, Concat, Upsample, Pooling 等无需 setup
    return mylib::result<void>::success();
}

/**
 * @brief 自动推导融合 pass：将首尾相连的 conv2d→batch_norm→silu 三连折叠为 conv_bn_silu
 *
 * 判定条件（防误伤）：
 * - conv 唯一后继为 batch_norm；bn 唯一前驱为 conv、唯一后继为 silu；silu 唯一前驱为 bn
 * - 即"无分支的叶子链"：组内 bn/silu 均单前驱单后驱，融合输出无缝接管 silu 的全部下游
 *
 * 非融合算子（独立 bn/silu/其它块）一律不动；被折叠的 conv/bn/silu 原子算子仍由融合算子以
 * 子算子持有（可回退、可用于反向委托）。仅在该 DAG 实例内做图折叠，config 结构不污染。
 */
NetworkConfig fuse_conv_bn_silu(const NetworkConfig& config) {
    // 邻接表（from→tos）与前驱表（to→froms）
    std::map<std::string, std::set<std::string>> succ, pred;
    for (const auto& c : config.connections) {
        succ[c.from].insert(c.to);
        pred[c.to].insert(c.from);
    }
    std::map<std::string, std::string> type_of;
    for (const auto& op : config.operators) {
        if (!op.name.empty()) type_of[op.name] = op.type;
    }

    std::set<std::string> removed;  // 被融合移除的 conv/bn 名字（silu 名保留为融合算子名）
    std::vector<OperatorConfig> new_ops = config.operators;
    std::vector<Connection> new_conn = config.connections;

    for (const auto& op : config.operators) {
        const std::string& cname = op.name;
        if (cname.empty() || type_of[cname] != "conv2d" || removed.count(cname)) continue;

        // conv 后继唯一为 batch_norm
        const auto& sc = succ[cname];
        if (sc.size() != 1) continue;
        const std::string bname = *sc.begin();
        if (removed.count(bname) || type_of[bname] != "batch_norm") continue;
        // bn 前驱唯一为 conv
        if (pred[bname].size() != 1 || pred[bname].count(cname) != 1) continue;
        // bn 后继唯一为 silu
        const auto& sb = succ[bname];
        if (sb.size() != 1) continue;
        const std::string sname = *sb.begin();
        if (removed.count(sname) || type_of[sname] != "silu") continue;
        // silu 前驱唯一为 bn
        if (pred[sname].size() != 1 || pred[sname].count(bname) != 1) continue;

        // 命中三连：融合算子采用 silu（末端）名，承载 conv 结构参数
        // 末端名保留至关重要——下游/输出路由按 silu 名取张量，删除会断路由
        removed.insert(cname);   // conv 条目移除（其参数并入融合条目）
        removed.insert(bname);   // bn 条目移除
        for (auto& o : new_ops) {
            if (o.name == sname) {          // silu 条目 → 融合算子
                o.type = "conv_bn_silu";
                o.params = op.params;       // 复用 conv 结构参数（融合 setup 由此构建子算子）
            }
        }
        // 重连：X→conv 改向融合(sname)；删 conv→bn 与 bn→silu；silu 下游原样保留
        std::vector<Connection> keep;
        keep.reserve(new_conn.size());
        for (auto& c : new_conn) {
            if (c.to == bname || c.from == bname) continue;  // bn 相关连边（c→b、b→s）
            if (c.to == cname) {                            // X→conv → X→融合(sname)
                Connection n = c;
                n.to = sname;
                keep.push_back(std::move(n));
                continue;
            }
            keep.push_back(std::move(c));
        }
        new_conn = std::move(keep);
    }

    // 移除被融合的 bn/silu 算子配置
    std::vector<OperatorConfig> ops2;
    ops2.reserve(new_ops.size());
    for (auto& o : new_ops) {
        if (!removed.count(o.name)) ops2.push_back(std::move(o));
    }

    NetworkConfig out = config;
    out.operators = std::move(ops2);
    out.connections = std::move(new_conn);
    return out;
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
    // ── Step 0: 算子自动融合 pass（conv2d→bn→silu 三连 → conv_bn_silu）──
    // 由 config.operator_fusion 控制：开启则自动折叠（推理态 CBS 快路径）；
    // 关闭则保留原始独立 conv/bn/silu 算子（训练态走各自完整 GPU forward+backward）。
    const NetworkConfig cfg = config.operator_fusion ? fuse_conv_bn_silu(config) : config;

    // ── Step 1: 拓扑排序 ──
    auto sort_result = topological_sort(cfg.operators, cfg.connections);
    if (!sort_result.ok()) {
        return mylib::result<std::unique_ptr<DAGBuildResult>>::failure(
            sort_result.error(), sort_result.message());
    }
    const auto& sorted_names = sort_result.value();

    // 构建 算子名 → 配置 的映射
    std::map<std::string, const OperatorConfig*> name_to_config;
    for (const auto& op : cfg.operators) {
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

    // ── Step 2.5: 布局兼容性校验 ──
    // 从注册表获取每个算子声明的布局，校验相邻节点布局一致
    {
        std::map<std::string, LayoutKind> node_layouts;
        // input 节点默认 image 布局
        node_layouts["input"] = LayoutKind::image;
        for (const auto& name : sorted_names) {
            auto config_it = name_to_config.find(name);
            if (config_it != name_to_config.end()) {
                auto layout_result = registry::OperatorRegistry::get_layout(config_it->second->type);
                node_layouts[name] = layout_result.ok() ? layout_result.value() : LayoutKind::image;
            }
        }

        for (const auto& conn : cfg.connections) {
            auto from_it = node_layouts.find(conn.from);
            auto to_it = node_layouts.find(conn.to);
            if (from_it != node_layouts.end() && to_it != node_layouts.end()) {
                if (!layouts_compatible(from_it->second, to_it->second)) {
                    return mylib::result<std::unique_ptr<DAGBuildResult>>::failure(
                        mylib::error_code::invalid_argument,
                        layout_mismatch_error(conn.from, from_it->second,
                                              conn.to, to_it->second));
                }
            }
        }
    }

    // ── Step 2.5.5: 通道匹配校验（尽力而为）──
    // 遍历 connections，尝试从 OperatorConfig 推断 channels（如果 params 中有 out_channels/in_channels），
    // 校验相邻算子 channels 匹配。这是尽力而为的校验，因为部分算子（如 C2f 内部构造、
    // DetectHead 的 in_channels_list）的 channels 由内部推导或采用非标准命名。
    {
        // 从 params 中提取整数值的辅助 lambda（兼容 int / double / float / size_t）
        auto extract_int_param = [](const OperatorConfig* cfg,
                                    const std::string& key) -> std::optional<int> {
            if (!cfg) return std::nullopt;
            auto it = cfg->params.find(key);
            if (it == cfg->params.end()) return std::nullopt;
            if (auto* p = std::any_cast<int>(&it->second))     return *p;
            if (auto* p = std::any_cast<double>(&it->second))  return static_cast<int>(*p);
            if (auto* p = std::any_cast<float>(&it->second))   return static_cast<int>(*p);
            if (auto* p = std::any_cast<size_t>(&it->second))  return static_cast<int>(*p);
            return std::nullopt;
        };

        for (const auto& conn : cfg.connections) {
            auto from_it = name_to_config.find(conn.from);
            auto to_it = name_to_config.find(conn.to);
            if (from_it == name_to_config.end() || to_it == name_to_config.end()) {
                continue;  // 跳过无法匹配的节点（如 "input" 虚拟节点）
            }

            auto out_ch = extract_int_param(from_it->second, "out_channels");
            auto in_ch  = extract_int_param(to_it->second,  "in_channels");

            if (out_ch.has_value() && in_ch.has_value() && *out_ch != *in_ch) {
                LOG_WARN("DAGBuilder::build: 通道不匹配 warning: {} (out_channels={}) -> {} (in_channels={})",
                         conn.from, *out_ch, conn.to, *in_ch);
            }
        }
    }

    // ── Step 3: 创建 DAGNode ──
    // router 指针在 lambda 中使用，生命周期由 DAGBuildResult 保证（同构）
    TensorRouter* router_ptr = &result->router;

    for (int i = 0; i < static_cast<int>(sorted_names.size()); ++i) {
        const std::string node_name = sorted_names[i];
        auto node = std::make_shared<DAGNode>();
        auto op = result->operators[i];

        // 获取该算子的所有输入依赖名称
        auto deps = get_dependencies(node_name, cfg.connections);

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
            // 多输入：统一走 forward_multi（基类默认对单输入算子退化为 forward(inputs[0])）
            // 配置驱动：不再用 dynamic_cast 按具体类型特化，算子显式声明多输入能力
            node->set_prepare_fn([router_ptr, op, node_name, deps](int) {
                std::vector<Tensor> inputs = router_ptr->get_multi(deps);
                auto fwd_result = op->forward_multi(inputs);
                if (fwd_result.ok()) {
                    router_ptr->store(node_name, fwd_result.value());
                }
            });
        }

        result->scheduler->add_node(node);
    }

    // ── Step 4: 初始化调度器 ──
    result->scheduler->init(ExecutionMode::CPU_DAG);

    // 供运行时路由使用的生效连接（含融合重连；调用方不得再用原始 config.connections）
    result->connections = cfg.connections;

    return mylib::result<std::unique_ptr<DAGBuildResult>>::success(std::move(result));
}

} // namespace AI::neural_network::runtime
