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

#include "runtime/thread_pool.hpp"  // T4a：intra-op 声明上限取池核心线程数（只读，不 init）

#include <queue>
#include <set>
#include <thread>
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
 * @brief 声明某节点的算子内并行子任务数（T4a）
 *
 * 语义：**声明上限**，不是「一定会并行」。V2 的帧执行器把声明值作为线程局部
 * intra-op 提示传给算子内 GEMM（core::intraop_subtask_scope → gemm() → gemm_mt）；
 * 是否真的切块、切几块由 gemm_mt 自身的规模阈值（M*N*K ≥ 64³）、池上下文
 * （in_pool_task 嵌套防过载）与池是否就绪共同决定。
 *
 * 覆盖范围（本轮 = 算子内并行第一步，只接 GEMM 热路径）：
 * - 含 GEMM 的算子（conv2d / conv_bn_silu / c2f / sppf / detect_head / dense）：
 *   声明 cap ⇒ 其 forward 内的 core::gemm 调用按行块并行；
 * - 其余算子（silu / concat / upsample / pooling / activation 等）：声明 0
 *   （无 GEMM 或本轮尚未写算子内多线程内核，见 T4b）。
 *
 * 为什么不按实际张量形状精确算块数：构建期没有 H/W（输入尺寸运行期才知），
 * 精确块数会漂移；这里只声明「本节点允许并行的上限」，实际块数留运行期由
 * GEMM 按真实 M/N/K 与线程数决定，并被 out_blocks 观测（不静默）。
 */
int intraop_subtasks_for_operator(const std::shared_ptr<OperatorBase>& op, size_t cap) {
    if (!op || cap <= 1) return 0;
    // 含 GEMM 的算子：允许算子内并行（实际块数运行期决定）
    if (dynamic_cast<operators::Conv2dOperator*>(op.get()) ||
        dynamic_cast<operators::ConvBnSiLUOperator*>(op.get()) ||
        dynamic_cast<operators::C2fOperator*>(op.get()) ||
        dynamic_cast<operators::SPPFOperator*>(op.get()) ||
        dynamic_cast<operators::DetectHeadOperator*>(op.get()) ||
        dynamic_cast<operators::DenseOperator*>(op.get())) {
        return static_cast<int>(cap);
    }
    // 无 GEMM / 本轮未写算子内多线程内核：声明 0（保持单线程）
    return 0;
}

/**
 * @brief 自动插入布局适配器：在 image↔sequence 布局不兼容的边上自动插入 LayoutAdaptor 算子
 *
 * 逻辑：
 * - 遍历 connections，检测 from→to 的布局是否不兼容
 * - image→sequence: 插入 _layout_adaptor_image_to_seq
 * - sequence→image: 插入 _layout_adaptor_seq_to_image
 * - 适配器命名: "_adaptor_<from>_<to>_<index>"
 * - seq→image 适配器需要 spatial 参数（从下游算子的 params 推断）
 */
NetworkConfig insert_layout_adaptors(const NetworkConfig& config) {
    // 构建算子名→类型映射
    std::map<std::string, std::string> type_of;
    std::map<std::string, const OperatorConfig*> name_to_op;
    for (const auto& op : config.operators) {
        if (!op.name.empty()) {
            type_of[op.name] = op.type;
            name_to_op[op.name] = &op;
        }
    }

    // 获取算子布局
    auto get_layout = [&](const std::string& name) -> LayoutKind {
        if (name == "input") return LayoutKind::image;
        auto it = type_of.find(name);
        if (it == type_of.end()) return LayoutKind::image;
        auto lr = registry::OperatorRegistry::get_layout(it->second);
        return lr.ok() ? lr.value() : LayoutKind::image;
    };

    // 检查布局是否兼容（同布局或 accepted_input_layouts 包含对方）
    auto layouts_compatible = [](LayoutKind from, LayoutKind to) -> bool {
        if (from == to) return true;
        // image→sequence 或 sequence→image 需要适配器
        return false;
    };

    std::vector<OperatorConfig> new_ops = config.operators;
    std::vector<Connection> new_conn;
    new_conn.reserve(config.connections.size() * 2);
    int adaptor_idx = 0;

    for (const auto& conn : config.connections) {
        LayoutKind from_layout = get_layout(conn.from);
        LayoutKind to_layout = get_layout(conn.to);

        if (layouts_compatible(from_layout, to_layout)) {
            new_conn.push_back(conn);
            continue;
        }

        // 需要插入适配器
        std::string adaptor_name;
        std::string adaptor_type;

        if (from_layout == LayoutKind::image && to_layout == LayoutKind::sequence) {
            // image → seq
            adaptor_type = "_layout_adaptor_image_to_seq";
            adaptor_name = "_layout_adaptor_image_to_seq_" + std::to_string(adaptor_idx++);

            OperatorConfig adaptor_cfg;
            adaptor_cfg.type = adaptor_type;
            adaptor_cfg.name = adaptor_name;
            new_ops.push_back(std::move(adaptor_cfg));

            new_conn.push_back({conn.from, adaptor_name});
            new_conn.push_back({adaptor_name, conn.to});
        } else if (from_layout == LayoutKind::sequence && to_layout == LayoutKind::image) {
            // seq → image：需要 spatial 参数
            adaptor_type = "_layout_adaptor_seq_to_image";
            adaptor_name = "_layout_adaptor_seq_to_image_" + std::to_string(adaptor_idx++);

            OperatorConfig adaptor_cfg;
            adaptor_cfg.type = adaptor_type;
            adaptor_cfg.name = adaptor_name;

            // 从下游算子的 params 推断 spatial（如 conv2d 的 kernel_size/stride/padding）
            auto target_it = name_to_op.find(conn.to);
            if (target_it != name_to_op.end()) {
                const auto& target_params = target_it->second->params;
                auto get_int = [&](const std::string& key) -> int {
                    auto it = target_params.find(key);
                    if (it == target_params.end()) return 0;
                    if (auto* p = std::any_cast<int>(&it->second))     return *p;
                    if (auto* p = std::any_cast<double>(&it->second))  return static_cast<int>(*p);
                    return 0;
                };
                int k = get_int("kernel_size");
                int s = get_int("stride");
                int p = get_int("padding");
                if (k > 0 && s > 0) {
                    // 输出空间尺寸 = (输入 - k + 2*p) / s + 1
                    // 但这里我们不知道输入空间尺寸，所以先设为 {1,1}
                    // 实际空间尺寸会在运行期从 tensor shape 推断
                    adaptor_cfg.params["spatial"] = std::vector<int>{1, 1};
                }
            }

            new_ops.push_back(std::move(adaptor_cfg));
            new_conn.push_back({conn.from, adaptor_name});
            new_conn.push_back({adaptor_name, conn.to});
        } else {
            // 无法处理的布局组合，保持原样（后续校验会报错）
            new_conn.push_back(conn);
        }
    }

    NetworkConfig out = config;
    out.operators = std::move(new_ops);
    out.connections = std::move(new_conn);
    return out;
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
    const NetworkConfig& config, BuildOptions opts)
{
    // ── Step 0: 算子自动融合 pass（conv2d→bn→silu 三连 → conv_bn_silu）──
    // 由 config.operator_fusion 控制：开启则自动折叠（推理态 CBS 快路径）；
    // 关闭则保留原始独立 conv/bn/silu 算子（训练态走各自完整 GPU forward+backward）。
    const NetworkConfig fused_cfg = config.operator_fusion ? fuse_conv_bn_silu(config) : config;

    // ── Step 0.5: 自动插入布局适配器（image↔sequence 边界转换）──
    const NetworkConfig cfg = insert_layout_adaptors(fused_cfg);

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
    // 从算子实例获取布局和 accepted_input_layouts，校验相邻节点布局兼容
    {
        // 构建 算子名 → 算子实例 映射
        std::map<std::string, std::shared_ptr<OperatorBase>> name_to_op;
        for (size_t i = 0; i < sorted_names.size(); ++i) {
            name_to_op[sorted_names[i]] = result->operators[i];
        }

        for (const auto& conn : cfg.connections) {
            // 获取 from 的输出布局
            LayoutKind from_layout = LayoutKind::image;
            if (conn.from == "input") {
                from_layout = LayoutKind::image;
            } else if (auto it = name_to_op.find(conn.from); it != name_to_op.end()) {
                from_layout = it->second->layout();
            }

            // 获取 to 的接受输入布局
            auto to_it = name_to_op.find(conn.to);
            if (to_it == name_to_op.end()) continue;
            auto accepted = to_it->second->accepted_input_layouts();

            // 检查 from_layout 是否在 to 的 accepted_input_layouts 中
            bool compatible = false;
            for (auto lk : accepted) {
                if (lk == from_layout) {
                    compatible = true;
                    break;
                }
            }

            if (!compatible) {
                return mylib::result<std::unique_ptr<DAGBuildResult>>::failure(
                    mylib::error_code::invalid_argument,
                    layout_mismatch_error(conn.from, from_layout,
                                          conn.to, to_it->second->layout()));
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

    // T4a：intra-op 声明上限（仅在显式要求时计算；缺省路径零额外开销）
    size_t intraop_cap = 0;
    if (opts.declare_intraop_subtasks) {
        intraop_cap = opts.intraop_subtask_cap;
        if (intraop_cap == 0) {
            auto& pool = ::runtime::get_pool();
            intraop_cap = pool.is_initialized() ? pool.core_threads()
                                                : std::thread::hardware_concurrency();
        }
        if (intraop_cap < 1) intraop_cap = 1;
    }

    for (int i = 0; i < static_cast<int>(sorted_names.size()); ++i) {
        const std::string node_name = sorted_names[i];
        auto node = std::make_shared<DAGNode>();
        auto op = result->operators[i];

        // T4a：为本节点声明 num_subtasks（缺省路径不写 ⇒ 保持历史恒 0）
        if (opts.declare_intraop_subtasks) {
            node->set_num_subtasks(intraop_subtasks_for_operator(op, intraop_cap));
        }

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
