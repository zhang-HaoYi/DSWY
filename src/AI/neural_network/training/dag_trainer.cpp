// dag_trainer.cpp - DAG 训练流水线实现
//
// 训练流程：
// build(): DAGBuilder::build(config) → 算子实例化 + 拓扑排序 → LossRegistry 创建 loss_fn
//          同时保存 connections 和 name→index 映射，供 run() 做 DAG 拓扑路由
// run():   创建 Optimizer + LRScheduler → 逐 epoch/batch:
//          前向：按拓扑序，用 connections 查依赖，从 router 取多输入，forward 存 router
//          反向：按逆拓扑序，用 connections 查依赖，从 router 取梯度，backward 存 router
//
// 设计说明：
// - 前向/反向完全按 DAG 拓扑执行，支持 skip connection 多输入
// - TensorRouter 管理各算子的输出张量和梯度张量
// - 全程 mylib::result，不抛异常
//
// 注意：include 顺序很重要 — loss_registry.h 已在 dag_trainer.h 中 include，
//       在 AI::neural_network::runtime 命名空间被引入之前，确保类型正确解析。

#include "AI/neural_network/training/dag_trainer.h"

// dag_builder.h 定义了 AI::neural_network::runtime 命名空间 + DAGBuilder + DAGBuildResult
// 必须在 loss_registry.h 之后 include（后者已在 dag_trainer.h 中处理）
#include "AI/neural_network/runtime/dag_builder.h"

#include "AI/neural_network/training/optimizer.h"
#include "AI/neural_network/training/lr_scheduler.h"
#include "AI/neural_network/versioning/checkpoint_io.h"

// ConcatOperator 有多输入接口
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/operators/detect_head_operator.h"

#include <chrono>
#include <cstdio>
#include <random>
#include <algorithm>
#include <map>

namespace AI::neural_network::training {

// ==============================================================================
// DAGState 定义（PIMPL：DAGBuildResult 在此处完整可见，避免头文件命名空间冲突）
// ==============================================================================
struct DAGTrainer::DAGState {
    std::unique_ptr<runtime::DAGBuildResult> dag;
    std::vector<Connection> connections;           ///< DAG 连接关系
    std::map<std::string, int> name_to_index;     ///< 算子名 → 索引映射
    runtime::TensorRouter grad_router;             ///< 反向传播梯度路由表
};

// ==============================================================================
// 辅助：字符串 → OptimizerKind
// ==============================================================================
namespace {
OptimizerKind resolve_optimizer_kind(const std::string& name) {
    if (name == "adam")  return OptimizerKind::Adam;
    if (name == "adamw") return OptimizerKind::AdamW;
    return OptimizerKind::SGD;  // 默认 SGD
}

LRSchedulerKind resolve_lr_kind(const std::string& name) {
    if (name == "cosine")      return LRSchedulerKind::Cosine;
    if (name == "step")        return LRSchedulerKind::Step;
    if (name == "exponential") return LRSchedulerKind::Exponential;
    return LRSchedulerKind::None;  // 默认固定学习率
}
} // anonymous namespace

// ==============================================================================
// DAGTrainer 构造 / 析构（需要完整 DAGState 类型）
// ==============================================================================
DAGTrainer::DAGTrainer() = default;
DAGTrainer::~DAGTrainer() = default;

// ==============================================================================
// DAGTrainer::build
// ==============================================================================
mylib::result<void> DAGTrainer::build(const NetworkConfig& config) {
    // 1. 调用 DAGBuilder::build 创建 DAG
    auto dag_result = runtime::DAGBuilder::build(config);
    if (!dag_result.ok()) {
        return mylib::result<void>::failure(dag_result.error(),
            "DAGTrainer::build: DAG 构建失败（" + dag_result.message() + "）");
    }
    dag_state_ = std::make_unique<DAGState>();
    dag_state_->dag = std::move(dag_result.value());

    // 2. 保存 connections 和 name→index 映射
    dag_state_->connections = config.connections;
    for (int i = 0; i < static_cast<int>(dag_state_->dag->operator_names.size()); ++i) {
        dag_state_->name_to_index[dag_state_->dag->operator_names[i]] = i;
    }

    // 3. 从 config.loss 通过 LossRegistry 创建 loss_fn
    if (config.loss.type.empty()) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "DAGTrainer::build: 损失函数类型为空");
    }
    auto loss_result = registry::LossRegistry::create(config.loss.type);
    if (!loss_result.ok()) {
        return mylib::result<void>::failure(loss_result.error(),
            "DAGTrainer::build: 损失函数创建失败 '" + config.loss.type +
            "'（" + loss_result.message() + "）");
    }
    loss_fn_ = loss_result.value();

    return mylib::result<void>::success();
}

// ==============================================================================
// DAGTrainer::run
// ==============================================================================
mylib::result<TrainResult> DAGTrainer::run(const data::Dataset& dataset,
                                            const TrainConfig& cfg) {
    TrainResult result;

    // 前置检查
    if (!dag_state_ || !dag_state_->dag) {
        result.message = "DAGTrainer::run: DAG 未构建，请先调用 build()";
        return mylib::result<TrainResult>::success(std::move(result));
    }
    if (!loss_fn_) {
        result.message = "DAGTrainer::run: 损失函数未初始化";
        return mylib::result<TrainResult>::success(std::move(result));
    }
    if (dag_state_->dag->operators.empty()) {
        result.message = "DAGTrainer::run: DAG 无算子";
        return mylib::result<TrainResult>::success(std::move(result));
    }

    auto& operators = dag_state_->dag->operators;

    // ── 创建 Optimizer ──
    OptimizerConfig ocfg;
    ocfg.kind = resolve_optimizer_kind(cfg.optimizer);
    ocfg.learning_rate = cfg.learning_rate;
    ocfg.momentum = cfg.momentum;
    ocfg.weight_decay = cfg.weight_decay;
    ocfg.max_grad_norm = cfg.max_grad_norm;
    Optimizer optimizer(ocfg);

    // 注册所有算子的可训练参数到 Optimizer
    for (auto& op : operators) {
        auto added = optimizer.add_parameters(op->parameters());
        if (!added.ok()) {
            result.message = "DAGTrainer::run: 参数注册失败（" + added.message() + "）";
            return mylib::result<TrainResult>::success(std::move(result));
        }
    }

    // ── 创建 LRScheduler ──
    LRSchedulerConfig lrcfg;
    lrcfg.kind = resolve_lr_kind(cfg.lr_scheduler_type);
    lrcfg.initial_lr = cfg.learning_rate;
    lrcfg.final_lr = cfg.final_lr;
    lrcfg.total_epochs = cfg.epochs;
    lrcfg.warmup_epochs = cfg.warmup_epochs;
    lrcfg.warmup_initial_lr = cfg.warmup_lr;
    LRScheduler lr_scheduler(lrcfg);

    // ── 加载批次 ──
    data::DataLoader loader(cfg.batch_size, /*shuffle=*/true, cfg.seed);
    auto batches_result = loader.load_batches(dataset);
    if (!batches_result.ok()) {
        result.message = "DAGTrainer::run: 批次加载失败（" + batches_result.message() + "）";
        return mylib::result<TrainResult>::success(std::move(result));
    }
    auto batches = std::move(batches_result.value());
    const size_t batch_count = batches.size();
    if (batch_count == 0) {
        result.message = "DAGTrainer::run: 数据集为空";
        return mylib::result<TrainResult>::success(std::move(result));
    }

    // ── 训练循环 ──
    for (int epoch = 0; epoch < cfg.epochs; ++epoch) {
        auto epoch_start = std::chrono::steady_clock::now();

        // 更新学习率
        lr_scheduler.step(optimizer, epoch);

        float epoch_loss = 0.0f;
        size_t total_samples = 0;

        for (size_t bi = 0; bi < batch_count; ++bi) {
            auto batch_start = std::chrono::steady_clock::now();
            const auto& batch = batches[bi];

            // 逐样本前向 + 反向（按 DAG 拓扑执行）
            for (size_t si = 0; si < batch.inputs.size(); ++si) {
                const Tensor& input = batch.inputs[si];
                const Tensor& target = batch.targets[si];

                // ── 输入 unsqueeze：3D [C,H,W] → 4D [1,C,H,W] ──
                Tensor fwd_input_4d;
                if (input.ndim() == 3) {
                    fwd_input_4d = input.unsqueeze(0);
                } else {
                    fwd_input_4d = input;
                }

                // ── 清空路由表 ──
                dag_state_->dag->router.clear();
                dag_state_->grad_router.clear();

                // ── 前向：按拓扑序，用 connections 查依赖，从 router 取多输入 ──
                for (size_t oi = 0; oi < operators.size(); ++oi) {
                    const std::string& op_name = dag_state_->dag->operator_names[oi];
                    auto& op = operators[oi];

                    // 获取该算子的所有输入依赖
                    auto deps = runtime::DAGBuilder::get_dependencies(
                        op_name, dag_state_->connections);

                    Tensor fwd_input;
                    if (deps.empty()) {
                        // 无依赖：使用 unsqueeze 后的输入张量
                        fwd_input = fwd_input_4d;
                    } else if (deps.size() == 1) {
                        // 单输入：从 router 取
                        if (!dag_state_->dag->router.has(deps[0])) {
                            result.message = "DAGTrainer::run: 前向路由缺失 '" + deps[0] + "'";
                            return mylib::result<TrainResult>::success(std::move(result));
                        }
                        fwd_input = dag_state_->dag->router.get(deps[0]);
                    } else {
                        // 多输入：从 router 取多个，尝试 forward_multi
                        std::vector<Tensor> multi_inputs;
                        for (auto& d : deps) {
                            if (!dag_state_->dag->router.has(d)) {
                                result.message = "DAGTrainer::run: 前向路由缺失 '" + d + "'";
                                return mylib::result<TrainResult>::success(std::move(result));
                            }
                            multi_inputs.push_back(dag_state_->dag->router.get(d));
                        }
                        // Concat / DetectHead 等多输入算子
                        if (auto* concat = dynamic_cast<operators::ConcatOperator*>(op.get())) {
                            // 临时诊断：打印 concat 输入形状
                            for (size_t di = 0; di < deps.size(); ++di) {
                                const auto& t = multi_inputs[di];
                                fprintf(stderr, "concat '%s' input[%zu]='%s' shape=", op_name.c_str(), di, deps[di].c_str());
                                for (size_t d = 0; d < t.ndim(); ++d) {
                                    if (d > 0) fprintf(stderr, "x");
                                    fprintf(stderr, "%zu", t.dim(d));
                                }
                                fprintf(stderr, "\n");
                            }
                            auto r = concat->forward_multi(multi_inputs);
                            if (!r.ok()) {
                                result.message = "DAGTrainer::run: " + op_name + " forward 失败: " + r.message();
                                return mylib::result<TrainResult>::success(std::move(result));
                            }
                            dag_state_->dag->router.store(op_name, r.value());
                            continue;
                        }
                        if (auto* detect = dynamic_cast<operators::DetectHeadOperator*>(op.get())) {
                            auto r = detect->forward_multi(multi_inputs);
                            if (!r.ok()) {
                                result.message = "DAGTrainer::run: " + op_name + " forward 失败: " + r.message();
                                return mylib::result<TrainResult>::success(std::move(result));
                            }
                            dag_state_->dag->router.store(op_name, r.value());
                            continue;
                        }
                        // 其他多输入：取第一个（降级为单输入）
                        fwd_input = std::move(multi_inputs[0]);
                    }

                    auto fwd = op->forward(fwd_input);
                    if (!fwd.ok()) {
                        result.message = "DAGTrainer::run: " + op_name + " 前向传播失败（" + fwd.message() + "）";
                        return mylib::result<TrainResult>::success(std::move(result));
                    }
                    dag_state_->dag->router.store(op_name, fwd.value());
                }

                // 获取最后一个算子的输出作为预测
                const std::string& last_name = dag_state_->dag->operator_names.back();
                if (!dag_state_->dag->router.has(last_name)) {
                    result.message = "DAGTrainer::run: 路由表中无输出";
                    return mylib::result<TrainResult>::success(std::move(result));
                }
                const Tensor& predictions_raw = dag_state_->dag->router.get(last_name);

                // ── 适配预测形状以匹配目标 ──
                // 如果 predictions 是 4D [1,C,H,W] 且 target 是 3D [C,H,W]，squeeze
                Tensor loss_pred = predictions_raw;
                if (predictions_raw.ndim() == 4 && predictions_raw.dim(0) == 1
                    && target.ndim() == 3) {
                    loss_pred = predictions_raw.squeeze(0);
                }

                // ── 损失计算 ──
                auto loss_val = loss_fn_->compute(loss_pred, target);
                if (!loss_val.ok()) {
                    result.message = "DAGTrainer::run: 损失计算失败（" + loss_val.message() + "）";
                    return mylib::result<TrainResult>::success(std::move(result));
                }
                epoch_loss += loss_val.value();
                ++total_samples;

                // ── 梯度计算 ──
                auto grad_result = loss_fn_->gradient(loss_pred, target);
                if (!grad_result.ok()) {
                    result.message = "DAGTrainer::run: 梯度计算失败（" + grad_result.message() + "）";
                    return mylib::result<TrainResult>::success(std::move(result));
                }

                // 如果做了 squeeze，梯度需要 unsqueeze 回 4D
                Tensor grad_4d = grad_result.value();
                if (predictions_raw.ndim() == 4 && predictions_raw.dim(0) == 1
                    && target.ndim() == 3 && grad_4d.ndim() == 3) {
                    grad_4d = grad_result.value().unsqueeze(0);
                }

                dag_state_->grad_router.store(last_name, grad_4d);

                // ── 反向：按逆拓扑序，用 connections 查依赖，路由梯度 ──
                for (int oi = static_cast<int>(operators.size()) - 1; oi >= 0; --oi) {
                    const std::string& op_name = dag_state_->dag->operator_names[oi];
                    auto& op = operators[oi];

                    if (!dag_state_->grad_router.has(op_name)) {
                        continue;  // 无梯度输入（非终端节点，跳过）
                    }
                    const Tensor& grad_in = dag_state_->grad_router.get(op_name);

                    auto bwd = op->backward(grad_in);
                    if (!bwd.ok()) {
                        result.message = "DAGTrainer::run: " + op_name + " 反向传播失败（" + bwd.message() + "）";
                        return mylib::result<TrainResult>::success(std::move(result));
                    }

                    // Concat 多输入：用 backward_multi 正确分割梯度
                    if (auto* concat = dynamic_cast<operators::ConcatOperator*>(op.get())) {
                        auto multi_bwd = concat->backward_multi(grad_in);
                        if (multi_bwd.ok()) {
                            // 获取该节点的所有输入依赖（上游节点）
                            auto upstream_deps = runtime::DAGBuilder::get_dependencies(
                                op_name, dag_state_->connections);
                            // 将分割后的梯度分别存给对应上游
                            size_t n_parts = std::min(multi_bwd.value().size(), upstream_deps.size());
                            for (size_t pi = 0; pi < n_parts; ++pi) {
                                const std::string& upstream_name = upstream_deps[pi];
                                if (dag_state_->grad_router.has(upstream_name)) {
                                    auto add_r = dag_state_->grad_router.get(upstream_name).add(multi_bwd.value()[pi]);
                                    if (add_r.ok()) {
                                        dag_state_->grad_router.store(upstream_name, add_r.value());
                                    }
                                } else {
                                    dag_state_->grad_router.store(upstream_name, multi_bwd.value()[pi]);
                                }
                            }
                            continue;  // 已处理完梯度分发，跳过下面的通用逻辑
                        }
                    }

                    // DetectHead 多输入：用 backward_multi 将 1D 梯度拆分回各尺度特征图
                    if (auto* detect = dynamic_cast<operators::DetectHeadOperator*>(op.get())) {
                        auto multi_bwd = detect->backward_multi(grad_in);
                        if (multi_bwd.ok()) {
                            auto upstream_deps = runtime::DAGBuilder::get_dependencies(
                                op_name, dag_state_->connections);
                            size_t n_parts = std::min(multi_bwd.value().size(), upstream_deps.size());
                            for (size_t pi = 0; pi < n_parts; ++pi) {
                                const std::string& upstream_name = upstream_deps[pi];
                                if (dag_state_->grad_router.has(upstream_name)) {
                                    auto add_r = dag_state_->grad_router.get(upstream_name).add(multi_bwd.value()[pi]);
                                    if (add_r.ok()) {
                                        dag_state_->grad_router.store(upstream_name, add_r.value());
                                    }
                                } else {
                                    dag_state_->grad_router.store(upstream_name, multi_bwd.value()[pi]);
                                }
                            }
                            continue;
                        }
                    }

                    // 将梯度存入路由表，供上游节点使用
                    // 查找该节点的所有输入连接（我依赖谁 → 谁是我的上游）
                    // conn.to == op_name 表示 op_name 依赖 conn.from（上游）
                    // bwd 是 op_name 输入端的梯度，应存给 conn.from（上游）
                    for (auto& conn : dag_state_->connections) {
                        if (conn.to == op_name) {
                            const std::string& upstream_name = conn.from;
                            if (dag_state_->grad_router.has(upstream_name)) {
                                auto add_r = dag_state_->grad_router.get(upstream_name).add(bwd.value());
                                if (add_r.ok()) {
                                    dag_state_->grad_router.store(upstream_name, add_r.value());
                                }
                            } else {
                                dag_state_->grad_router.store(upstream_name, bwd.value());
                            }
                        }
                    }

                    // 如果是输入节点（无 from 连接），梯度不回传（输入层不训练）
                }
            }

            // ── 优化器更新 ──
            auto step_result = optimizer.step();
            if (!step_result.ok()) {
                result.message = "DAGTrainer::run: 优化器 step 失败（" + step_result.message() + "）";
                return mylib::result<TrainResult>::success(std::move(result));
            }
            optimizer.zero_grad();

            // ── 日志（每 N batch） ──
            if (cfg.log_every > 0 && (bi + 1) % cfg.log_every == 0) {
                auto batch_end = std::chrono::steady_clock::now();
                float batch_sec = std::chrono::duration<float>(batch_end - batch_start).count();
                float batch_loss = epoch_loss / static_cast<float>(total_samples);
                std::printf("Epoch %d/%d | batch %zu/%zu | %s | lr= %.6f | %.1fs\n",
                    epoch, cfg.epochs,
                    bi + 1, batch_count,
                    loss_fn_->format_loss().c_str(),
                    optimizer.learning_rate(),
                    batch_sec);
            }
        }

        // ── epoch 汇总 ──
        float avg_loss = (total_samples > 0)
            ? epoch_loss / static_cast<float>(total_samples) : 0.0f;
        result.losses.push_back(avg_loss);

        auto epoch_end = std::chrono::steady_clock::now();
        float epoch_sec = std::chrono::duration<float>(epoch_end - epoch_start).count();
        std::printf("Epoch %d/%d avg_loss= %.3f %s | lr= %.6f | %.1fs\n",
            epoch, cfg.epochs, avg_loss,
            loss_fn_->format_loss().c_str(),
            optimizer.learning_rate(),
            epoch_sec);

        // ── 保存检查点 ──
        if (cfg.save_every > 0 && (epoch + 1) % cfg.save_every == 0
            && !cfg.checkpoint_dir.empty()) {
            std::string path = cfg.checkpoint_dir + "/epoch_" +
                               std::to_string(epoch + 1) + ".json";
            auto saved = CheckpointIO::save(operators, path);
            if (!saved.ok()) {
                result.message = "DAGTrainer::run: 检查点保存失败（" + saved.message() + "）";
                return mylib::result<TrainResult>::success(std::move(result));
            }
        }
    }

    result.ok = true;
    result.final_loss = result.losses.empty() ? 0.0f : result.losses.back();
    return mylib::result<TrainResult>::success(std::move(result));
}

} // namespace AI::neural_network::training
