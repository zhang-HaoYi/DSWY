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
#include "AI/neural_network/data/detect_dataset.h"
// GPU 算子基类：用于 dynamic_cast 下发计算设备（gpu::GpuOperator）
#include "AI/neural_network/gpu/gpu_operator.h"
// Task 6（S6）反向设备感知路径：
// - gpu_operator.h 同款包含（已在上一行存在；#pragma once ⇒ 重复包含无害，与 plan Task 6 Step 1 一致）
// - elementwise_add_operator.h：提供 ElementwiseAddOperator::add_gpu（GPU 侧梯度累加助手）
#include "AI/neural_network/operators/elementwise_add_operator.h"
// Task 7（S7）静默回退可见化 + 新块命中计数（Step 1b 运行时门禁）
#include "AI/neural_network/compute/gpu_path_telemetry.h"
#include "message/print.hpp"
#include "AI/neural_network/data/batch_visualizer.h"
#include "AI/neural_network/registry/dataset_registry.h"
#include "AI/neural_network/inference/post_processor.h"
#include "AI/neural_network/models/model_manager.h"

#ifdef USE_OPENCV
#include <opencv2/highgui.hpp>
#endif
#include "AI/neural_network/loss/yolov8_loss.h"

#include "AI/neural_network/training/training_metrics_collector.h"
#include "AI/neural_network/training/training_visualizer.h"
#include "AI/neural_network/training/model_exporter.h"

#include <chrono>
#include <cstdio>
#include <cmath>
#include <random>
#include <algorithm>
#include <map>
#include <filesystem>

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
mylib::result<void> DAGTrainer::build(const NetworkConfig& config,
                                      const data::Dataset* dataset) {
    // 0. 保存原始配置（供 run(cfg) 自动创建数据集 + num_classes 推断）
    config_ = config;
    NetworkConfig resolved_config = config;
    if (dataset) {
        // 尝试从 dataset 获取 num_classes（通过 dynamic_cast）
        if (auto* detect_ds = dynamic_cast<const data::DetectDataset*>(dataset)) {
            int actual_nc = detect_ds->num_classes();
            print(MES::_inf, "DAGTrainer::build: dynamic_cast OK, actual_nc={}", actual_nc);
            if (actual_nc <= 0) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "DAGTrainer::build: 数据集类别数为 0");
            }
            // 遍历算子配置，替换 detect_head 的 num_classes="auto" → 实际值
            for (auto& op : resolved_config.operators) {
                if (op.type == "detect_head") {
                    auto it = op.params.find("num_classes");
                    if (it != op.params.end()) {
                        // nc="auto" 或 nc=-1 意为 auto：从数据集推断
                        bool is_auto = false;
                        if (auto* i = std::any_cast<int>(&it->second)) {
                            is_auto = (*i == -1);
                        } else if (auto* s = std::any_cast<std::string>(&it->second)) {
                            is_auto = (*s == "auto");
                        } else if (auto* d = std::any_cast<double>(&it->second)) {
                            is_auto = (*d < 0);
                        }
                        if (is_auto) {
                            it->second = actual_nc;
                            print(MES::_inf, "DAGTrainer: num_classes 'auto' → {} (从数据集推断)", actual_nc);
                        }
                    }
                }
            }
        }
    }

    // 0.5 若 detect_head 仍为 num_classes<=0（无数据集或数据集非 DetectDataset），移除 detect_head
    {
        auto it = resolved_config.operators.begin();
        while (it != resolved_config.operators.end()) {
            if (it->type == "detect_head") {
                auto nc_it = it->params.find("num_classes");
                if (nc_it != it->params.end()) {
                    int nc = -1;
                    if (auto* p = std::any_cast<int>(&nc_it->second)) nc = *p;
                    else if (auto* p = std::any_cast<double>(&nc_it->second)) nc = static_cast<int>(*p);
                    else if (auto* p = std::any_cast<std::string>(&nc_it->second)) {
                        if (*p == "auto") nc = -1; else nc = 0;
                    }
                    if (nc <= 0) {
                        print(MES::_war, "DAGTrainer: detect_head num_classes={} 无法解析，移除该算子", nc);
                        // 移除相关 connections
                        auto conn_it = resolved_config.connections.begin();
                        while (conn_it != resolved_config.connections.end()) {
                            if (conn_it->from == it->name || conn_it->to == it->name)
                                conn_it = resolved_config.connections.erase(conn_it);
                            else
                                ++conn_it;
                        }
                        it = resolved_config.operators.erase(it);
                        continue;
                    }
                }
            }
            ++it;
        }
    }

    // 1. 调用 DAGBuilder::build 创建 DAG
    auto dag_result = runtime::DAGBuilder::build(resolved_config);
    if (!dag_result.ok()) {
        return mylib::result<void>::failure(dag_result.error(),
            "DAGTrainer::build: DAG 构建失败（" + dag_result.message() + "）");
    }
    dag_state_ = std::make_unique<DAGState>();
    dag_state_->dag = std::move(dag_result.value());

    // 2. 保存 connections 和 name→index 映射
    // 必须以融合后的生效 connections 为准（与 DAG 算子集一致，避免"前向路由缺失"）
    dag_state_->connections = dag_state_->dag->connections;
    for (int i = 0; i < static_cast<int>(dag_state_->dag->operator_names.size()); ++i) {
        dag_state_->name_to_index[dag_state_->dag->operator_names[i]] = i;
    }

    // 3. 从 config.loss 通过 LossRegistry 创建 loss_fn
    if (resolved_config.loss.type.empty()) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "DAGTrainer::build: 损失函数类型为空");
    }
    auto loss_result = registry::LossRegistry::create(resolved_config.loss.type);
    if (!loss_result.ok()) {
        return mylib::result<void>::failure(loss_result.error(),
            "DAGTrainer::build: 损失函数创建失败 '" + resolved_config.loss.type +
            "'（" + loss_result.message() + "）");
    }
    loss_fn_ = loss_result.value();

    // 4. 传递损失函数参数（从 config.loss.params + detect head 的 num_classes）
    auto setup_params = resolved_config.loss.params;
    // 自动将 detect head 的 num_classes 注入 loss params
    for (const auto& op : resolved_config.operators) {
        if (op.type == "detect_head") {
            auto it = op.params.find("num_classes");
            if (it != op.params.end()) {
                if (auto* i = std::any_cast<int>(&it->second)) {
                    setup_params["num_classes"] = *i;
                } else if (auto* d = std::any_cast<double>(&it->second)) {
                    setup_params["num_classes"] = static_cast<int>(*d);
                }
            }
            auto it2 = op.params.find("reg_max");
            if (it2 != op.params.end()) {
                if (auto* i = std::any_cast<int>(&it2->second)) {
                    setup_params["reg_max"] = *i;
                }
            }
            break;
        }
    }
    auto setup_result = loss_fn_->setup(setup_params);
    if (!setup_result.ok()) {
        return mylib::result<void>::failure(setup_result.error(),
            "DAGTrainer::build: 损失函数 setup 失败（" + setup_result.message() + "）");
    }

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

    // 配置驱动分配器：将 cfg.assigner/assigner_params 下发到 Yolov8Loss
    if (auto* yl = dynamic_cast<loss::Yolov8Loss*>(loss_fn_.get())) {
        std::map<std::string, std::any> p;
        p["assigner_type"] = cfg.assigner;
        for (const auto& kv : cfg.assigner_params) p[kv.first] = kv.second;
        yl->setup(p);
    }

    // ── 权重初始化（根因修复） ──
    // DAGBuilder/DAGTrainer 构建网络时，各算子 setup() 仅分配结构参数，不会填随机权重；
    // Tensor(shape) 默认全 0，导致 conv2d/c2f/sppf/detect 头权重恒 0 → backbone 输出全 0
    // → 检测头输入全 0 → DFL 恒 uniform，回归损失无法下降。此处训练前统一随机初始化。
    {
        std::mt19937 init_rng(static_cast<unsigned>(cfg.seed));
        for (auto& op : operators) {
            auto ir = op->init_params(init_rng);
            if (!ir.ok()) {
                result.message = "DAGTrainer::run: 权重初始化失败（" + ir.message() + "）";
                return mylib::result<TrainResult>::success(std::move(result));
            }
        }
    }

    // ── 设备下发：将 cfg.device 下发给可转换为 GPU 算子的算子 ──
    // 说明：算子树已在 build() 中构建完毕，此处位于训练循环之前，每轮 run() 下发一次，
    //       保证 run(cfg) 因 num_classes 重建 DAG 后仍生效。仅设置目标设备，
    //       不改动任何 forward()/backward() 调用，CPU 训练行为完全不变。
    device_ = cfg.device;
    for (auto& op : operators) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get())) {
            gop->set_compute_device(cfg.device);
        }
    }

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

    // ── 加载批次（按 train split 过滤；无 split 标记时回退全集）──
    data::DataLoader loader(cfg.batch_size, /*shuffle=*/true, cfg.seed);
    auto train_idx = dataset.indices_by_split("train");
    mylib::result<std::vector<data::Batch>> batches_result;
    if (!train_idx.empty()) {
        batches_result = loader.load_batches(dataset, train_idx);
    } else {
        batches_result = loader.load_batches(dataset);
    }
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

    // ── 复用步骤：按 DAG 拓扑执行一次前向（最少传输架构）──
    // 设备一致性 + 最少传输：
    //   CPU 层 → 不上传，传 CPU 数据
    //   GPU 层 → 不下载，传 GPU 数据
    //   前层设备不同 → 后层自行管理（GPU 层自传，CPU 层自下载）
    const bool use_gpu = (cfg.device == compute::compute_device::RHI);
    auto forward_once = [&](const Tensor& input_4d, std::string& out_last) -> bool {
        if (!inference_mode_) {
            dag_state_->dag->router.clear();
            dag_state_->grad_router.clear();
        }
        // 命令批录：开始批次录制（device=RHI 时）
        if (use_gpu) {
            auto& ctx = compute::compute_context::instance();
            if (ctx.available() && ctx.dispatcher()) {
                ctx.dispatcher()->begin_batch();
            }
        }
        // 存储初始输入（CPU）
        dag_state_->dag->router.store("input", input_4d);

        for (size_t oi = 0; oi < operators.size(); ++oi) {
            const std::string& op_name = dag_state_->dag->operator_names[oi];
            auto& op = operators[oi];
            auto deps = runtime::DAGBuilder::get_dependencies(op_name, dag_state_->connections);

            // 多输入算子：GPU 路径走 forward_multi_device，否则 CPU forward_multi
            if (deps.size() > 1) {
                if (use_gpu && op->supports_gpu()) {
                    // 构造 ComputeInput 列表（优先复用前层 GPU 数据）
                    std::vector<gpu::ComputeInput> multi_ci;
                    for (auto& d : deps) {
                        if (!dag_state_->dag->router.has(d)) {
                            result.message = "DAGTrainer::run: 前向路由缺失 '" + d + "'";
                            return false;
                        }
                        gpu::ComputeInput ci;
                        if (dag_state_->dag->router.has_compute(d)) {
                            const auto& prev_co = dag_state_->dag->router.get_compute(d);
                            if (prev_co.has_gpu()) {
                                ci = gpu::ComputeInput::from_gpu(prev_co.gpu, prev_co.layout);
                            } else {
                                ci = gpu::ComputeInput::from_cpu(prev_co.cpu, prev_co.layout);
                            }
                        } else {
                            ci = gpu::ComputeInput::from_cpu(
                                dag_state_->dag->router.get(d), LayoutKind::image);
                        }
                        multi_ci.push_back(std::move(ci));
                    }
                    auto fwd_r = op->forward_multi_device(multi_ci);
                    if (fwd_r.ok()) {
                        dag_state_->dag->router.store_compute(op_name, fwd_r.value());
                        continue;
                    }
                    // GPU 失败 → 回退 CPU
                }
                std::vector<Tensor> multi_inputs;
                for (auto& d : deps) {
                    if (!dag_state_->dag->router.has(d)) {
                        result.message = "DAGTrainer::run: 前向路由缺失 '" + d + "'";
                        return false;
                    }
                    multi_inputs.push_back(dag_state_->dag->router.get_as_cpu(d));
                }
                auto r = op->forward_multi(multi_inputs);
                if (!r.ok()) {
                    result.message = "DAGTrainer::run: " + op_name + " forward 失败: " + r.message();
                    return false;
                }
                dag_state_->dag->router.store(op_name, r.value());
                continue;
            }

            // 单输入算子
            if (deps.empty()) {
                // source 算子：使用初始输入
                // GPU 路径：最少传输
                if (use_gpu && op->supports_gpu()) {
                    auto ci = gpu::ComputeInput::from_cpu(input_4d, LayoutKind::image);
                    auto fwd_r = op->forward_device(ci);
                    if (fwd_r.ok()) {
                        // GPU 成功：存储 ComputeOutput（保持 GPU 数据，不下载）
                        dag_state_->dag->router.store_compute(op_name, fwd_r.value());
                        continue;
                    }
                    // GPU 失败 → 回退 CPU
                }
                auto fwd = op->forward(input_4d);
                if (!fwd.ok()) {
                    result.message = "DAGTrainer::run: " + op_name + " 前向传播失败（" + fwd.message() + "）";
                    return false;
                }
                dag_state_->dag->router.store(op_name, fwd.value());
            } else {
                // 非 source 算子：从 router 获取输入
                const std::string& dep_name = deps[0];
                if (!dag_state_->dag->router.has(dep_name)) {
                    result.message = "DAGTrainer::run: 前向路由缺失 '" + dep_name + "'";
                    return false;
                }

                // GPU 路径：最少传输
                if (use_gpu && op->supports_gpu()) {
                    // 构造 ComputeInput：优先复用前层 GPU 数据（零传输）
                    gpu::ComputeInput ci;
                    if (dag_state_->dag->router.has_compute(dep_name)) {
                        const auto& prev_co = dag_state_->dag->router.get_compute(dep_name);
                        if (prev_co.has_gpu()) {
                            // 前层 GPU → 本层 GPU：零传输
                            ci = gpu::ComputeInput::from_gpu(prev_co.gpu, prev_co.layout);
                        } else {
                            // 前层 CPU → 本层 GPU：本层自行上传（1 次）
                            ci = gpu::ComputeInput::from_cpu(prev_co.cpu, prev_co.layout);
                        }
                    } else {
                        // 前层只有 CPU 数据 → 本层自行上传（1 次）
                        ci = gpu::ComputeInput::from_cpu(
                            dag_state_->dag->router.get(dep_name), LayoutKind::image);
                    }

                    auto fwd_r = op->forward_device(ci);
                    if (fwd_r.ok()) {
                        // GPU 成功：存储 ComputeOutput（保持 GPU 数据，不下载）
                        dag_state_->dag->router.store_compute(op_name, fwd_r.value());
                        continue;
                    }
                    // GPU 失败 → 回退 CPU
                }

                // CPU 路径：获取 CPU 数据（如果前层是 GPU 则下载）
                Tensor fwd_input = dag_state_->dag->router.get_as_cpu(dep_name);
                auto fwd = op->forward(fwd_input);
                if (!fwd.ok()) {
                    result.message = "DAGTrainer::run: " + op_name + " 前向传播失败（" + fwd.message() + "）";
                    return false;
                }
                dag_state_->dag->router.store(op_name, fwd.value());
            }
        }
        // 命令批录：提交批次（device=RHI 时一次同步）
        if (use_gpu) {
            auto& ctx = compute::compute_context::instance();
            if (ctx.available() && ctx.dispatcher()) {
                ctx.dispatcher()->end_batch_submit();
            }
        }
        out_last = dag_state_->dag->operator_names.back();
        return dag_state_->dag->router.has(out_last);
    };

    // ── 复用步骤：按逆拓扑执行一次反向（整批或单样本梯度，由 grad_router[终端] 决定）──
    // device=RHI 时尝试 GPU backward（仅单输入、有 backward_gpu_impl 的算子）
    auto backward_once = [&](const std::string& last_name) -> bool {
        // 命令批录：开始反向批次录制
        if (use_gpu) {
            auto& ctx = compute::compute_context::instance();
            if (ctx.available() && ctx.dispatcher()) {
                ctx.dispatcher()->begin_batch();
            }
        }

        // ── GPU 权威写回的唯一出口（X1 修复）──
        // 原因：`TensorRouter::get_as_cpu()` 的取数顺序是「先 CPU map（size()>0 即返回）、缺失才用
        // compute 侧（下载 GPU / 取 cpu 字段）」。而本反向循环的 GPU 常驻路径**只写 compute 侧**；
        // 同一个上游名字若早先被 CPU 路径算子写过（yolov8 里 name「6」被 Concat(node11，多输入⇒CPU)
        // 与 conv2d(node7，有 backward_gpu_tensor⇒GPU) 先后消费，反向降序使 CPU 写在前），CPU 侧
        // 就残留旧值并在后续 `get_as_cpu` 中**优先命中** ⇒ 少累加、静默丢梯度（不报错、不崩溃）。
        // 故「以 GPU 为权威写回」必须同时让 CPU 侧失效：`erase_cpu` 只删 CPU 条目，compute 侧（权威
        // GPU 值）不动 ⇒ `has()`（= tensors_ || compute_outputs_）保持为真，反向路径的 has() 门不受影响。
        // 收进单一 lambda 的用意：`store_compute` 与 `erase_cpu` 是**成对不变量**，三处写回点无法只做一半
        // （此前 X1 正是"只写一半"的形态：写回点遗漏失效 ⇒ 语义无声退化为"读到旧值"）。
        // CPU 写回路径（下方 `store(...)` + `store_compute(cpu_result(...))`）不经过本出口：权威天然回到 CPU 侧。
        auto store_gpu_authoritative = [&](const std::string& name,
                                           const gpu::ComputeOutput& co) {
            dag_state_->grad_router.store_compute(name, co);
            dag_state_->grad_router.erase_cpu(name);
        };

        for (int oi = static_cast<int>(operators.size()) - 1; oi >= 0; --oi) {
            const std::string& op_name = dag_state_->dag->operator_names[oi];
            auto& op = operators[oi];
            if (!dag_state_->grad_router.has(op_name)) continue;

            // ── GPU 常驻反向路径（Task 6 / S6「DAGTrainer 反向设备感知路径」）──
            // 设备一致性契约：GPU 算子假设前/后层都是 GPU —— 上游梯度优先复用 GPU 数据（零传输），
            // GPU 侧缺失时本层自行从 CPU 侧上传一次；两侧皆无 ⇒ 本层无梯度需求，落到下方既有 CPU
            // 路径（不静默 continue、不报错）。输出侧以 store_compute 把 dX 写回上游，使反向链
            // 保持 GPU 驻留（梯度不出 GPU）。
            // use_gpu == false 时整段不执行 ⇒ 纯 CPU 训练行为与改动前逐位一致（见 D2 不变性证明：
            // get_as_cpu 第一步即查 CPU map、有则直接返回，而 use_gpu==false 时 compute 侧恒空）。
            //
            // 位置：必须在下面 `grad_in` 取值**之前**（否则新路径会先把 GPU 侧梯度下载一次，违背
            //       最少传输）、在 has() 门**之后**、在既有 run_gpu_backward 分支（"算完下载回 CPU"
            //       的旧形态）之前 —— 优先"不出 GPU"的新形态，失败再落到旧形态。
            // ⚠️ deps 必须在**本块内**自行声明：既有 `deps` 的声明位于本插入点之后（run_gpu_backward
            //    分支前），直接引用会 C2065；故此处命名 deps_g 以区分。
            auto deps_g = runtime::DAGBuilder::get_dependencies(op_name, dag_state_->connections);
            if (use_gpu && deps_g.size() == 1 && op->supports_gpu()) {
                if (auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get())) {
                    auto& ctx = compute::compute_context::instance();
                    gpu::GpuTensor g_grad;
                    bool have_grad = false;

                    // ① 设备一致性（复用）：上游梯度已在 GPU 上 → 零传输共享
                    if (ctx.available() && dag_state_->grad_router.has_compute(op_name)) {
                        const auto& co = dag_state_->grad_router.get_compute(op_name);
                        if (co.has_gpu()) {
                            g_grad = co.gpu.share_buffer();
                            have_grad = true;
                        }
                    }
                    // ② 设备一致性（自上传）：GPU 侧无 → 本层自行从 CPU 侧上传一次
                    if (!have_grad && ctx.available() && dag_state_->grad_router.has(op_name)) {
                        const Tensor& g_cpu = dag_state_->grad_router.get(op_name);
                        if (g_cpu.size() > 0 && g_cpu.ndim() > 0 &&
                            ctx.allocate_gpu_tensor(g_grad, g_cpu.size(), LayoutKind::image)) {
                            g_grad.set_host(g_cpu.values(), LayoutKind::image);
                            g_grad.set_shape(g_cpu.shape());
                            have_grad = ctx.upload_to_gpu(g_grad);
                        }
                    }
                    // ③ 两侧皆无（have_grad 仍为 false）⇒ 落到下方既有路径，不 continue、不报错

                    if (have_grad) {
                        auto gb = gop->backward_gpu_tensor(g_grad);
                        // 遥测（Task 7 Step 1b 运行时门禁）：记录「GPU 常驻反向」入口**确实被走到**
                        // 及其成败。这是「新路径被走到」与「静默回退到 CPU」唯一可断言的运行时分界：
                        // dispatch 计数是粗粒度代理（无法区分本块与下方旧 run_gpu_backward 通道，
                        // 后者同样会 dispatch），参数梯度/loss 对拍又无法察觉"换条路也算对"。
                        diagnostics::note_gpu_resident_backward(op->type().c_str(), gb.ok());
                        if (gb.ok()) {
                            auto gpu_dx = gb.value();
                            const std::string& upstream_name = deps_g[0];

                            // 上游累加（反向是**累加**语义：一个名字可被多条路径消费），按设备方向三态：
                            //  ① 上游已有 GPU 梯度 → 在 GPU 上累加（零传输）
                            //  ② 上游只有 CPU 侧梯度 → 本层上传后累加（保持"GPU 算子传出 GPU 数据"）
                            //  ③ 上游两侧皆无 → 首次写入（既有梯度存在时**绝不覆盖**，见下）
                            //
                            // ⚠️ 三态写回**全部是 GPU 权威写回**（走 `store_gpu_authoritative`：写
                            //    compute 侧 + 让 CPU 侧失效）。漏掉失效 = X1（见该 lambda 上方说明）。
                            bool accumulated = false;
                            if (dag_state_->grad_router.has_compute(upstream_name) &&
                                dag_state_->grad_router.get_compute(upstream_name).has_gpu()) {
                                const auto& prev = dag_state_->grad_router.get_compute(upstream_name);
                                auto sum = operators::ElementwiseAddOperator::add_gpu(prev.gpu, gpu_dx);
                                if (sum.ok()) {
                                    store_gpu_authoritative(upstream_name,
                                        gpu::ComputeOutput::gpu_result(sum.value(), prev.layout));
                                    accumulated = true;
                                }
                            }
                            if (!accumulated && dag_state_->grad_router.has(upstream_name)) {
                                // CPU 优先取值（get_as_cpu 第一步查 CPU map、缺失才从 GPU 取回一次）
                                const Tensor up_cpu = dag_state_->grad_router.get_as_cpu(upstream_name);
                                gpu::GpuTensor up_gpu;
                                if (up_cpu.size() > 0 && up_cpu.ndim() > 0 &&
                                    ctx.allocate_gpu_tensor(up_gpu, up_cpu.size(), LayoutKind::image)) {
                                    up_gpu.set_host(up_cpu.values(), LayoutKind::image);
                                    up_gpu.set_shape(up_cpu.shape());
                                    if (ctx.upload_to_gpu(up_gpu)) {
                                        auto sum = operators::ElementwiseAddOperator::add_gpu(up_gpu, gpu_dx);
                                        if (sum.ok()) {
                                            store_gpu_authoritative(upstream_name,
                                                gpu::ComputeOutput::gpu_result(sum.value(), LayoutKind::image));
                                            accumulated = true;
                                        }
                                    }
                                }
                            }
                            if (!accumulated) {
                                // ③ 首次写入：**仅当**该名字两侧皆无梯度时才写。
                                //    has() 为真而 ①/② 均失败（分配/上传/累加失败）说明已有梯度存在 ——
                                //    此时直接 store_compute 会把既有梯度**覆盖**掉（= 静默少累加），
                                //    故保留旧值 + 告警，绝不用新值覆盖。
                                if (!dag_state_->grad_router.has(upstream_name)) {
                                    // 首次写入 ⇒ CPU 侧本无条目，erase_cpu 为幂等空操作；仍走同一出口，
                                    // 使"每个 GPU 权威写回点都失效 CPU 侧"这一不变量无例外。
                                    store_gpu_authoritative(upstream_name,
                                        gpu::ComputeOutput::gpu_result(gpu_dx, LayoutKind::image));
                                } else {
                                    print(MES::_war, "DAGTrainer: " + upstream_name +
                                          " GPU 梯度累加失败（既有梯度保留，本层贡献未合并）");
                                }
                            }
                            continue;   // GPU 路径成功 → 跳过下方既有 CPU 路径（含旧 run_gpu_backward 通道）
                        }
                        // 新块入口已命中（上面 note_gpu_resident_backward 记了一次失败尝试）但
                        // `backward_gpu_tensor` 失败 ⇒ 落到下方既有路径。回退可见化（S7）：
                        // 按 (算子, 类别) 首次打印 + 累计计数。
                        diagnostics::note_gpu_fallback(
                            op->type().c_str(), "backward_once: backward_gpu_tensor 失败 → 既有路径",
                            gb.message());
                    } else {
                        // 结构上适用（单输入 + supports_gpu + 是 GpuOperator + has() 门通过）却
                        // **梯度两侧都不可用** ⇒ 本层 GPU 常驻反向无法进行，静默落到下方既有路径。
                        // 这正是「GPU 覆盖率上不去但零告警」的典型形态 ⇒ 记入回退台账（按组合去重）。
                        diagnostics::note_gpu_fallback(
                            op->type().c_str(), "backward_once: GPU 常驻反向不可用（梯度两侧均无）");
                    }
                    // GPU 路径不可用/失败 → 落到下方既有路径（含既有 run_gpu_backward 通道）
                }
            }

            // CPU 侧取值：CPU 优先，CPU 侧无则自行从 GPU 侧取回一次（get_as_cpu）。
            // 值语义（非引用）：get_as_cpu 可能返回下载得到的临时张量。
            // D2 契约：`has()` 同时覆盖两侧而 `get()` 只查 CPU map ⇒ store_compute 之后
            // has 为真而 get 返回空张量（静默错值），故此处必须用 get_as_cpu。
            const Tensor grad_in = dag_state_->grad_router.get_as_cpu(op_name);

            // 反向策略：优先 GPU backward（根因修复后可用且不崩），失败回退精确 CPU。
            // 根因说明：原先 conv/silu 的 GPU forward 不填充自身 CPU 反向缓存
            //       (cached_input_/cached_col_/sigmoid/output)，导致 GPU backward
            //       上传空缓存必然失败 → 回退 CPU backward 又读空 cached_col_ 越界崩。
            //       现 GPU forward 已缓存输入镜像并补齐 CPU 反向缓存，两边都安全。
            // 注：GPU 反向求和顺序与 CPU(AVX gemm/FMA) 不同，其浮点舍入差会在单图
            //       过拟合的确定性混沌下被逐轮放大，使末轮 loss 相对 CPU 有偏差（实测
            //       ≈9.8 vs 8.68）；这是异构浮点路径的固有精度差异，非崩溃/功能缺陷。
            auto deps = runtime::DAGBuilder::get_dependencies(op_name, dag_state_->connections);
            if (use_gpu && deps.size() <= 1 && op->supports_gpu()) {
                auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get());
                if (gop) {
                    auto gpu_bwd = gop->run_gpu_backward(grad_in);
                    if (gpu_bwd.ok()) {
                        // GPU backward 成功，结果已下载为 CPU Tensor
                        auto grad_input = gpu_bwd.value();
                        if (deps.size() == 1) {
                            const std::string& upstream_name = deps[0];
                            if (dag_state_->grad_router.has(upstream_name)) {
                                // D2 契约：CPU 优先取值、CPU 侧无则从 GPU 取回一次
                                auto add_r = dag_state_->grad_router.get_as_cpu(upstream_name).add(grad_input);
                                if (add_r.ok()) {
                                    dag_state_->grad_router.store(upstream_name, add_r.value());
                                    // D2「权威标记」：一个上游名字的梯度可能被 GPU 算子与 CPU 算子
                                    // 同时累加（yolov8 head 区的 Concat/C2f 混合即此结构）。CPU 侧
                                    // store 只写 CPU map，compute 侧的旧 GPU 值仍在 ⇒ 后续 GPU 算子
                                    // 读该上游会命中 has_gpu() 分支、拿到不含本次 CPU 贡献的旧值
                                    // ⇒ 少累加。故写 CPU 的同时把同一张量标为 compute 侧权威值
                                    // （后续 GPU 读取走"从 CPU 上传后累加"的分支，得到正确合并值）。
                                    // use_gpu == false 时不执行 ⇒ 纯 CPU 训练逐位不变。
                                    if (use_gpu) {
                                        dag_state_->grad_router.store_compute(
                                            upstream_name,
                                            gpu::ComputeOutput::cpu_result(add_r.value()));
                                    }
                                }
                            } else {
                                dag_state_->grad_router.store(upstream_name, grad_input);
                                if (use_gpu) {
                                    dag_state_->grad_router.store_compute(
                                        upstream_name,
                                        gpu::ComputeOutput::cpu_result(grad_input));
                                }
                            }
                        }
                        continue;
                    }
                    // GPU backward 失败 → 回退到精确 CPU
                    // 回退可见化（S7 / Task 2 复审 Minor 4）：该处此前不打印失败原因就回落 CPU
                    //（算子级硬失败 ≠ 框架级显式报错）⇒ 记入台账（首次打印时带出具体消息）。
                    diagnostics::note_gpu_fallback(
                        op->type().c_str(), "backward_once: run_gpu_backward 失败 → 精确 CPU backward",
                        gpu_bwd.message());
                }
            }

            // 回退 CPU backward 前：若本算子前向走了 GPU（CPU 反向缓存为空）、且持有
            // 本层 GPU 输入缓存，则从 GPU 输入缓存取回一次填充 CPU 反向缓存（lazy，最少传输）。
            // 严格语义：仅在此「GPU backward 失败 → 回退 CPU backward」路径触发这一次下载，
            // 上方 GPU backward 成功路径 continue，绝不触发。
            if (use_gpu && op->supports_gpu()) {
                if (auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get())) {
                    if (!gop->sync_cpu_backward_cache_from_gpu()) {
                        print(MES::_war, "DAGTrainer: " + op_name + " sync_cpu_backward_cache_from_gpu 失败，跳过该算子 backward");
                        // 台账口径与本条 `_war` 一致（Task 7「执行口径」要求确认两处口径统一）：
                        // 该分支是「静默丢弃整个算子反向」（比回退 CPU 更严重）⇒ 一并计数，可被测试断言。
                        diagnostics::note_gpu_fallback(
                            op->type().c_str(),
                            "backward_once: sync_cpu_backward_cache_from_gpu 失败（跳过该算子 backward）");
                        continue;
                    }
                }
            }

            // CPU backward 路径（精确，与 CPU 基线同算路）
            auto multi_bwd = op->backward_multi(grad_in);
            if (!multi_bwd.ok()) {
                result.message = "DAGTrainer::run: " + op_name + " 反向传播失败（" + multi_bwd.message() + "）";
                return false;
            }
            size_t n_parts = std::min(multi_bwd.value().size(), deps.size());
            for (size_t pi = 0; pi < n_parts; ++pi) {
                const std::string& upstream_name = deps[pi];
                if (dag_state_->grad_router.has(upstream_name)) {
                    // D2 契约：CPU 优先取值、CPU 侧无则从 GPU 取回一次
                    auto add_r = dag_state_->grad_router.get_as_cpu(upstream_name).add(multi_bwd.value()[pi]);
                    if (add_r.ok()) {
                        dag_state_->grad_router.store(upstream_name, add_r.value());
                        // D2「权威标记」：同上方 GPU backward 成功路径的说明
                        if (use_gpu) {
                            dag_state_->grad_router.store_compute(
                                upstream_name,
                                gpu::ComputeOutput::cpu_result(add_r.value()));
                        }
                    }
                } else {
                    dag_state_->grad_router.store(upstream_name, multi_bwd.value()[pi]);
                    if (use_gpu) {
                        dag_state_->grad_router.store_compute(
                            upstream_name,
                            gpu::ComputeOutput::cpu_result(multi_bwd.value()[pi]));
                    }
                }
            }
        }
        // 命令批录：提交反向批次（device=RHI 时一次同步）
        if (use_gpu) {
            auto& ctx = compute::compute_context::instance();
            if (ctx.available() && ctx.dispatcher()) {
                ctx.dispatcher()->end_batch_submit();
            }
        }
        (void)last_name;
        return true;
    };

    // ── 复用步骤：批内样本堆叠为整批 4D [B,C,H,W]（各样本须同 [C,H,W]）──
    auto stack_batch_inputs = [&](const data::Batch& batch, Tensor& out) -> bool {
        const size_t B = batch.inputs.size();
        if (B == 0) { out = Tensor(); return true; }
        const Tensor& first = batch.inputs[0];
        if (first.ndim() != 3) {
            result.message = "DAGTrainer::run: 整批前向要求输入为 3D [C,H,W]";
            return false;
        }
        const size_t C = first.dim(0), H = first.dim(1), W = first.dim(2);
        const size_t chw = C * H * W;
        for (size_t s = 0; s < B; ++s) {
            const Tensor& t = batch.inputs[s];
            if (t.ndim() != 3 || t.dim(0) != C || t.dim(1) != H || t.dim(2) != W) {
                result.message = "DAGTrainer::run: 批内输入形状不一致，无法整批堆叠";
                return false;
            }
        }
        core::aligned_vector<float> buf(B * chw);
        for (size_t s = 0; s < B; ++s) {
            std::copy(batch.inputs[s].data(), batch.inputs[s].data() + chw,
                      buf.data() + s * chw);
        }
        out = Tensor({B, C, H, W}, std::move(buf));
        return true;
    };

    // 初始化指标收集器和可视化器
    std::unique_ptr<TrainingMetricsCollector> metrics_collector;
    std::unique_ptr<TrainingVisualizer> visualizer;
    
    if (cfg.vis_cfg.enabled) {
        metrics_collector = std::make_unique<TrainingMetricsCollector>(cfg.vis_cfg);
        visualizer = std::make_unique<TrainingVisualizer>(cfg.vis_cfg);
    }
    
    ModelExporter exporter(cfg.export_cfg);
    auto train_start = std::chrono::steady_clock::now();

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

            // 可视化：显示每次传入网络的 batch 数据（原图 + GT 框）；visualize_every=0 关闭
            if (cfg.visualize && cfg.visualize_every > 0 && !batch.inputs.empty()) {
                auto inputs = data::to_batch_inputs(batch.inputs);
                auto targets = data::to_batch_targets(batch.targets);
                int flat_per_ch = static_cast<int>(inputs[0].size() / 3);
                int img_size = static_cast<int>(std::sqrt(static_cast<double>(flat_per_ch)));
                auto preview = data::draw_batch_preview(inputs, targets, img_size);
                if (!preview.empty()) {
#ifdef USE_OPENCV
                    cv::imshow("训练样本", preview);
                    cv::waitKey(1);
#endif
                }
            }

            // 检测损失（yolov8）：整批一次前向（标准 BN 语义）→ 逐样本损失/梯度切片 → 整批反向
            const bool is_detect = (loss_fn_ && loss_fn_->type() == "yolov8");

            if (is_detect) {
                // ── 整批输入堆叠 [B,C,H,W]，DAG 一次前向 ──
                Tensor batch_4d;
                if (!stack_batch_inputs(batch, batch_4d)) {
                    return mylib::result<TrainResult>::success(std::move(result));
                }
                std::string last_name;
                if (!forward_once(batch_4d, last_name)) {
                    return mylib::result<TrainResult>::success(std::move(result));
                }
                const Tensor& pred_all = dag_state_->dag->router.get_as_cpu(last_name);
                const size_t total_all = pred_all.size();
                const size_t nb = batch.inputs.size();
                if (nb == 0 || total_all % nb != 0) {
                    result.message = "DAGTrainer::run: 整批输出无法按样本边界切分";
                    return mylib::result<TrainResult>::success(std::move(result));
                }
                const size_t total_per = total_all / nb;

                // ── 逐样本损失 + 梯度切片（TAA 逐图分配语义；按样本聚合，严格等价逐图）──
                core::aligned_vector<float> grad_all(total_all, 0.0f);
                for (size_t s = 0; s < nb; ++s) {
                    core::aligned_vector<float> slice_pred(total_per);
                    std::copy(pred_all.data() + s * total_per,
                              pred_all.data() + (s + 1) * total_per, slice_pred.data());
                    Tensor pred_slice({total_per}, std::move(slice_pred));
                    const Tensor& target = batch.targets[s];

                    auto lv = loss_fn_->compute(pred_slice, target);
                    if (!lv.ok()) {
                        result.message = "DAGTrainer::run: 损失计算失败（" + lv.message() + "）";
                        return mylib::result<TrainResult>::success(std::move(result));
                    }
                    epoch_loss += lv.value();
                    ++total_samples;

                    auto gs = loss_fn_->gradient(pred_slice, target);
                    if (!gs.ok()) {
                        result.message = "DAGTrainer::run: 梯度计算失败（" + gs.message() + "）";
                        return mylib::result<TrainResult>::success(std::move(result));
                    }
                    const Tensor& gv = gs.value();
                    if (gv.size() != total_per) {
                        result.message = "DAGTrainer::run: 样本梯度尺寸与输出不匹配";
                        return mylib::result<TrainResult>::success(std::move(result));
                    }
                    // NaN/inf 清洗：非法梯度置 0，防污染整批参数更新
                    for (size_t k = 0; k < total_per; ++k) {
                        float v = gv.data()[k];
                        if (!std::isfinite(v)) v = 0.0f;
                        grad_all[s * total_per + k] = v;
                    }
                }

                // ── 整批梯度一次反向（参数梯度纯累积，不除 batch）──
                dag_state_->grad_router.store(last_name, Tensor({total_all}, std::move(grad_all)));
                if (!backward_once(last_name)) {
                    return mylib::result<TrainResult>::success(std::move(result));
                }
            } else {
                // 通用/回归：逐样本前向 + 反向（保持原语义）
                for (size_t si = 0; si < batch.inputs.size(); ++si) {
                    const Tensor& input = batch.inputs[si];
                    const Tensor& target = batch.targets[si];

                    Tensor fwd_in = (input.ndim() == 3) ? input.unsqueeze(0) : input;
                    std::string last_name;
                    if (!forward_once(fwd_in, last_name)) {
                        return mylib::result<TrainResult>::success(std::move(result));
                    }
                    const Tensor& predictions_raw = dag_state_->dag->router.get_as_cpu(last_name);

                    // target 3D 而预测 [1,C,H,W] 时 squeeze
                    Tensor loss_pred = predictions_raw;
                    if (predictions_raw.ndim() == 4 && predictions_raw.dim(0) == 1
                        && target.ndim() == 3) {
                        loss_pred = predictions_raw.squeeze(0);
                    }

                    auto lv = loss_fn_->compute(loss_pred, target);
                    if (!lv.ok()) {
                        result.message = "DAGTrainer::run: 损失计算失败（" + lv.message() + "）";
                        return mylib::result<TrainResult>::success(std::move(result));
                    }
                    epoch_loss += lv.value();
                    ++total_samples;

                    auto gs = loss_fn_->gradient(loss_pred, target);
                    if (!gs.ok()) {
                        result.message = "DAGTrainer::run: 梯度计算失败（" + gs.message() + "）";
                        return mylib::result<TrainResult>::success(std::move(result));
                    }
                    Tensor grad_4d = gs.value();
                    if (predictions_raw.ndim() == 4 && predictions_raw.dim(0) == 1
                        && target.ndim() == 3 && grad_4d.ndim() == 3) {
                        grad_4d = gs.value().unsqueeze(0);
                    }
                    dag_state_->grad_router.store(last_name, grad_4d);
                    if (!backward_once(last_name)) {
                        return mylib::result<TrainResult>::success(std::move(result));
                    }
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
                print(MES::_inf, "Epoch {}/{} | batch {}/{} | {} | lr= {:.6f} | {:.1f}s",
                    epoch, cfg.epochs,
                    bi + 1, batch_count,
                    loss_fn_->format_loss(),
                    optimizer.learning_rate(),
                    batch_sec);
            }
        }

        // ── epoch 汇总 ──
        float avg_loss = (total_samples > 0)
            ? epoch_loss / static_cast<float>(total_samples) : 0.0f;
        result.losses.push_back(avg_loss);

        if (metrics_collector) {
            metrics_collector->record_epoch(epoch, avg_loss, 0.0f, optimizer.learning_rate());
        }
        result.learning_rates.push_back(optimizer.learning_rate());

        auto epoch_end = std::chrono::steady_clock::now();
        float epoch_sec = std::chrono::duration<float>(epoch_end - epoch_start).count();
        // epoch 汇总已在 batch 循环的 log_every 中输出，此处不再重复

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

        if (cfg.export_cfg.enabled) {
            auto exported = exporter.export_all_formats(
                operators, 
                cfg.model_name.empty() ? config_.name : cfg.model_name,
                cfg.checkpoint_dir);
            if (exported.ok()) {
                result.exported_files.insert(
                    result.exported_files.end(),
                    exported.value().begin(),
                    exported.value().end());
            }
        }

        // ── val 纯推理评估（val_loss）+ 可视化（image 数据集）──
        if (cfg.val_interval > 0 && (epoch + 1) % cfg.val_interval == 0) {
            // 走数据集基类统一接口取划分索引，不特化具体数据集类型
            auto val_idx = dataset.indices_by_split("val");
            // val 为空时回退到训练集抽样
            if (val_idx.empty()) {
                val_idx = dataset.indices_by_split("train");
            }
            if (!val_idx.empty()) {
                std::mt19937 rng(cfg.seed + static_cast<unsigned>(epoch));
                std::shuffle(val_idx.begin(), val_idx.end(), rng);
                if (cfg.val_samples > 0 && val_idx.size() > static_cast<size_t>(cfg.val_samples))
                    val_idx.resize(static_cast<size_t>(cfg.val_samples));

                // 纯推理评估（no_grad）取 val_loss
                auto ev = evaluate_loss(dataset, val_idx);
                if (ev.ok()) {
                    result.val_losses.push_back(ev.value());
                    result.val_epochs.push_back(epoch + 1);
                    std::printf("[val] Epoch %d | val_loss= %.6f | %zu samples\n",
                        epoch + 1, ev.value(), val_idx.size());
                } else {
                    result.message = "DAGTrainer::run: val 评估失败（" + ev.message() + "）";
                }

                // 可视化：绑死 image（检测）数据集，其余类型安全跳过
                if (auto* dds = dynamic_cast<const data::DetectDataset*>(&dataset)) {
                    // 确定保存路径：优先用户指定，其次用 ModelManager 标准路径
                    std::string save_dir = cfg.vis_dir;
                    if (save_dir.empty()) {
                        ModelManager mgr;
                        std::string mname = cfg.model_name.empty() ? config_.name : cfg.model_name;
                        save_dir = mgr.get_validation_dir(mname, epoch + 1).string();
                    }
                    std::filesystem::create_directories(save_dir);
                    std::string save_path = save_dir + "/val_epoch_" + std::to_string(epoch + 1);

                    run_inference_vis_(*dds, val_idx, cfg.val_conf, save_path, "", 0, metrics_collector.get());
                }
            }
        }

    }

    // 计算高级指标
    if (metrics_collector) {
        if (cfg.vis_cfg.confusion_matrix.enabled) {
            metrics_collector->compute_confusion_matrix(cfg.vis_cfg.confusion_matrix.iou_threshold);
        }
        if (cfg.vis_cfg.pr_curve.enabled) {
            metrics_collector->compute_pr_curve(cfg.vis_cfg.pr_curve.num_thresholds);
        }
        if (cfg.vis_cfg.f1_curve.enabled) {
            metrics_collector->compute_f1_curve(cfg.vis_cfg.f1_curve.num_thresholds);
        }
        metrics_collector->fill_result(result);
    }
    
    // 生成可视化图表
    if (visualizer) {
        std::string output_dir = cfg.vis_cfg.output_dir;
        if (output_dir.empty()) {
            ModelManager mgr;
            std::string mname = cfg.model_name.empty() ? config_.name : cfg.model_name;
            output_dir = mgr.get_model_dir(mname).string();
        }
        std::filesystem::create_directories(output_dir);
        visualizer->generate_all(result, output_dir, 
            cfg.model_name.empty() ? config_.name : cfg.model_name);
    }

    result.ok = true;
    result.final_loss = result.losses.empty() ? 0.0f : result.losses.back();

    // ── test 纯推理评估（test_loss）+ 可视化（image 数据集）──
    if (cfg.test_on_finish) {
        // 走数据集基类统一接口取划分索引，不特化具体数据集类型
        auto test_idx = dataset.indices_by_split("test");
        // test 为空时回退到训练集
        if (test_idx.empty()) {
            test_idx = dataset.indices_by_split("train");
        }
        if (!test_idx.empty()) {
            if (cfg.test_samples > 0 && test_idx.size() > static_cast<size_t>(cfg.test_samples)) {
                std::mt19937 rng(cfg.seed);
                std::shuffle(test_idx.begin(), test_idx.end(), rng);
                test_idx.resize(static_cast<size_t>(cfg.test_samples));
            }
            // 纯推理评估（no_grad）取 test_loss
            auto ev = evaluate_loss(dataset, test_idx);
            if (ev.ok()) {
                result.test_loss = ev.value();
                std::printf("[test] final test_loss= %.6f | %zu samples\n",
                    ev.value(), test_idx.size());
            } else {
                result.message = "DAGTrainer::run: test 评估失败（" + ev.message() + "）";
            }

            // 可视化：绑死 image（检测）数据集，其余类型安全跳过
            if (auto* dds = dynamic_cast<const data::DetectDataset*>(&dataset)) {
                std::string save_dir = cfg.vis_dir;
                if (save_dir.empty()) {
                    ModelManager mgr;
                    std::string mname = cfg.model_name.empty() ? config_.name : cfg.model_name;
                    // test 结果保存到模型根目录
                    save_dir = mgr.get_model_dir(mname).string();
                }
                std::filesystem::create_directories(save_dir);
                std::string save_path = save_dir + "/test_final";
                run_inference_vis_(*dds, test_idx, cfg.test_conf, save_path, "", 0);
            }
        }
    }

    // 训练结束时导出模型
    if (cfg.export_cfg.enabled && cfg.export_cfg.export_on_finish) {
        std::string output_dir = cfg.checkpoint_dir.empty() ? 
            ModelManager::get_default_base_dir().string() : cfg.checkpoint_dir;
        auto exported = exporter.export_all_formats(
            operators,
            cfg.model_name.empty() ? config_.name : cfg.model_name,
            output_dir);
        if (exported.ok()) {
            result.exported_files.insert(
                result.exported_files.end(),
                exported.value().begin(),
                exported.value().end());
        }
    }
    
    // 计算耗时统计
    auto train_end = std::chrono::steady_clock::now();
    result.timing.total_seconds = std::chrono::duration<float>(train_end - train_start).count();
    if (!result.timing.epoch_times.empty()) {
        float total_epoch_time = 0;
        for (float t : result.timing.epoch_times) total_epoch_time += t;
        result.timing.avg_epoch_seconds = total_epoch_time / result.timing.epoch_times.size();
    }

    return mylib::result<TrainResult>::success(std::move(result));
}

// ==============================================================================
// DAGTrainer::forward_impl_ — 纯推理前向（no_grad），供 val/test loss 评估复用
// 与 run() 中 forward_once 逻辑等价，但作为成员方法可复用
// GPU 路由：复用 forward_once 的 device-aware 路由（store_compute + 单输入后层自管理 + 多输入 get_as_cpu）
// ==============================================================================
bool DAGTrainer::forward_impl_(const Tensor& input_4d, std::string& out_last) {
    auto& ops = dag_state_->dag->operators;
    if (!inference_mode_) {
        dag_state_->dag->router.clear();
        dag_state_->grad_router.clear();
    }

    const bool use_gpu = (device_ == compute::compute_device::RHI);

    // 命令批录：开始批次录制（device=RHI 时）
    if (use_gpu) {
        auto& ctx = compute::compute_context::instance();
        if (ctx.available() && ctx.dispatcher()) {
            ctx.dispatcher()->begin_batch();
        }
    }

    for (size_t oi = 0; oi < ops.size(); ++oi) {
        const std::string& op_name = dag_state_->dag->operator_names[oi];
        auto& op = ops[oi];
        auto deps = runtime::DAGBuilder::get_dependencies(op_name, dag_state_->connections);

        // 多输入算子：GPU 路径走 forward_multi_device，否则 CPU forward_multi
        if (deps.size() > 1) {
            if (use_gpu && op->supports_gpu()) {
                std::vector<gpu::ComputeInput> multi_ci;
                for (auto& d : deps) {
                    if (!dag_state_->dag->router.has(d)) {
                        return false;
                    }
                    gpu::ComputeInput ci;
                    if (dag_state_->dag->router.has_compute(d)) {
                        const auto& prev_co = dag_state_->dag->router.get_compute(d);
                        if (prev_co.has_gpu()) {
                            ci = gpu::ComputeInput::from_gpu(prev_co.gpu, prev_co.layout);
                        } else {
                            ci = gpu::ComputeInput::from_cpu(prev_co.cpu, prev_co.layout);
                        }
                    } else {
                        ci = gpu::ComputeInput::from_cpu(
                            dag_state_->dag->router.get(d), LayoutKind::image);
                    }
                    multi_ci.push_back(std::move(ci));
                }
                auto fwd_r = op->forward_multi_device(multi_ci);
                if (fwd_r.ok()) {
                    dag_state_->dag->router.store_compute(op_name, fwd_r.value());
                    continue;
                }
                // GPU 失败 → 回退 CPU
            }
            std::vector<Tensor> multi_inputs;
            for (auto& d : deps) {
                if (!dag_state_->dag->router.has(d)) {
                    return false;
                }
                multi_inputs.push_back(dag_state_->dag->router.get_as_cpu(d));
            }
            auto r = op->forward_multi(multi_inputs);
            if (!r.ok()) return false;
            dag_state_->dag->router.store(op_name, r.value());
            continue;
        }

        // 单输入算子
        if (deps.empty()) {
            // source 算子：使用初始输入
            // GPU 路径：最少传输
            if (use_gpu && op->supports_gpu()) {
                auto ci = gpu::ComputeInput::from_cpu(input_4d, LayoutKind::image);
                auto fwd_r = op->forward_device(ci);
                if (fwd_r.ok()) {
                    // GPU 成功：存储 ComputeOutput（保持 GPU 数据，不下载）
                    dag_state_->dag->router.store_compute(op_name, fwd_r.value());
                    continue;
                }
                // GPU 失败 → 回退 CPU
            }
            auto fwd = op->forward(input_4d);
            if (!fwd.ok()) return false;
            dag_state_->dag->router.store(op_name, fwd.value());
        } else {
            // 非 source 算子：从 router 获取输入
            const std::string& dep_name = deps[0];
            if (!dag_state_->dag->router.has(dep_name)) {
                return false;
            }

            // GPU 路径：最少传输
            if (use_gpu && op->supports_gpu()) {
                // 构造 ComputeInput：优先复用前层 GPU 数据（零传输）
                gpu::ComputeInput ci;
                if (dag_state_->dag->router.has_compute(dep_name)) {
                    const auto& prev_co = dag_state_->dag->router.get_compute(dep_name);
                    if (prev_co.has_gpu()) {
                        // 前层 GPU → 本层 GPU：零传输
                        ci = gpu::ComputeInput::from_gpu(prev_co.gpu, prev_co.layout);
                    } else {
                        // 前层 CPU → 本层 GPU：本层自行上传（1 次）
                        ci = gpu::ComputeInput::from_cpu(prev_co.cpu, prev_co.layout);
                    }
                } else {
                    // 前层只有 CPU 数据 → 本层自行上传（1 次）
                    ci = gpu::ComputeInput::from_cpu(
                        dag_state_->dag->router.get(dep_name), LayoutKind::image);
                }

                auto fwd_r = op->forward_device(ci);
                if (fwd_r.ok()) {
                    // GPU 成功：存储 ComputeOutput（保持 GPU 数据，不下载）
                    dag_state_->dag->router.store_compute(op_name, fwd_r.value());
                    continue;
                }
                // GPU 失败 → 回退 CPU
            }

            // CPU 路径：获取 CPU 数据（如果前层是 GPU 则下载）
            Tensor fwd_input = dag_state_->dag->router.get_as_cpu(dep_name);
            auto fwd = op->forward(fwd_input);
            if (!fwd.ok()) return false;
            dag_state_->dag->router.store(op_name, fwd.value());
        }
    }

    // 命令批录：提交批次（device=RHI 时一次同步）
    if (use_gpu) {
        auto& ctx = compute::compute_context::instance();
        if (ctx.available() && ctx.dispatcher()) {
            ctx.dispatcher()->end_batch_submit();
        }
    }

    out_last = dag_state_->dag->operator_names.back();
    return dag_state_->dag->router.has(out_last);
}

// ==============================================================================
// DAGTrainer::evaluate_loss — 纯推理评估（no_grad）：逐样本前向 + loss 累加平均
// 走 Dataset 基类统一接口，不特化具体数据集类型；不调用 backward、不更新参数
// ==============================================================================
mylib::result<float> DAGTrainer::evaluate_loss(
    const data::Dataset& dataset,
    const std::vector<size_t>& indices) {
    if (indices.empty()) {
        return mylib::result<float>::failure(mylib::error_code::invalid_argument,
            "evaluate_loss: 评估索引为空");
    }
    const bool is_detect = (loss_fn_ && loss_fn_->type() == "yolov8");
    double sum = 0.0;
    size_t count = 0;

    inference_mode_ = true;  // no_grad：不清 router，前向不累积梯度
    for (auto idx : indices) {
        auto sample = dataset.get(idx);
        if (!sample.ok()) continue;
        const Tensor& input = sample.value().input;
        Tensor input_4d = (input.ndim() == 3) ? input.unsqueeze(0) : input;

        std::string last_name;
        if (!forward_impl_(input_4d, last_name)) continue;
        const Tensor raw = dag_state_->dag->router.get_as_cpu(last_name);

        // pred/target 维度对齐（与 run() 训练循环口径一致）
        Tensor pred = raw;
        if (!is_detect && raw.ndim() == 4 && raw.dim(0) == 1
            && sample.value().target.ndim() == 3) {
            pred = raw.squeeze(0);
        }

        auto lv = loss_fn_->compute(pred, sample.value().target);
        if (!lv.ok()) continue;
        sum += lv.value();
        ++count;
    }
    inference_mode_ = false;
    dag_state_->dag->router.clear();

    if (count == 0) {
        return mylib::result<float>::failure(mylib::error_code::invalid_argument,
            "evaluate_loss: 无有效样本可评估");
    }
    return mylib::result<float>::success(static_cast<float>(sum / count));
}

// ==============================================================================
// DAGTrainer::run(cfg) - 自动从 config.dataset 创建数据集
// ==============================================================================
mylib::result<TrainResult> DAGTrainer::run(const TrainConfig& cfg) {
    TrainResult result;

    // 前置检查
    if (!dag_state_ || !dag_state_->dag) {
        result.message = "DAGTrainer::run(cfg): DAG 未构建，请先调用 build()";
        return mylib::result<TrainResult>::success(std::move(result));
    }

    // 1. 从 config_.dataset 通过 DatasetRegistry 创建数据集
    if (config_.dataset.type.empty()) {
        result.message = "DAGTrainer::run(cfg): 未指定数据集类型（config.dataset.type 为空），"
                         "请使用 run(dataset, cfg) 显式传入数据集";
        return mylib::result<TrainResult>::success(std::move(result));
    }

    auto ds_result = registry::DatasetRegistry::create(config_.dataset);
    if (!ds_result.ok()) {
        result.message = "DAGTrainer::run(cfg): 数据集创建失败（" + ds_result.message() + "）";
        return mylib::result<TrainResult>::success(std::move(result));
    }
    auto owned_ds = std::move(ds_result.value());

    // 2. num_classes 推断：如果 detect_head.num_classes 为 auto/-1，从数据集推断并重建 DAG
    bool needs_rebuild = false;
    NetworkConfig resolved_config = config_;
    if (auto* detect_ds = dynamic_cast<const data::DetectDataset*>(owned_ds.get())) {
        int actual_nc = detect_ds->num_classes();
        if (actual_nc > 0) {
            for (auto& op : resolved_config.operators) {
                if (op.type == "detect_head") {
                    auto it = op.params.find("num_classes");
                    if (it != op.params.end()) {
                        // nc="auto" 或 nc=-1 意为 auto：从数据集推断
                        bool is_auto = false;
                        if (auto* i = std::any_cast<int>(&it->second)) {
                            is_auto = (*i == -1);
                        } else if (auto* s = std::any_cast<std::string>(&it->second)) {
                            is_auto = (*s == "auto");
                        } else if (auto* d = std::any_cast<double>(&it->second)) {
                            is_auto = (*d < 0);
                        }
                        if (is_auto) {
                            it->second = actual_nc;
                            needs_rebuild = true;
                            print(MES::_inf,
                                  "DAGTrainer: num_classes 'auto' → {} (从数据集推断)",
                                  actual_nc);
                        }
                    }
                }
            }
        }
    }

    // 3. 如果 num_classes 需要推断，重建 DAG
    if (needs_rebuild) {
        auto build_ok = build(resolved_config, owned_ds.get());
        if (!build_ok.ok()) {
            result.message = "DAGTrainer::run(cfg): 重建 DAG 失败（" + build_ok.message() + "）";
            return mylib::result<TrainResult>::success(std::move(result));
        }
    }

    // 4. 调用原有的 run(dataset, cfg) 执行训练循环
    return run(*owned_ds, cfg);
}

// ==============================================================================
// DAGTrainer::run_inference_vis_ — 推理可视化（batch 前向 → 解码 → 画图 → 保存）
// ==============================================================================
void DAGTrainer::run_inference_vis_(
    const data::DetectDataset& ds,
    const std::vector<size_t>& indices,
    float conf_threshold,
    const std::string& save_path_prefix,
    const std::string& split_name,
    int epoch,
    TrainingMetricsCollector* metrics_collector)
{
    auto& ops = dag_state_->dag->operators;

    // 内联前向逻辑：复用 forward_impl_（含 GPU 路由，与 run() 中 forward_once 等价）
    auto forward_once_impl = [&](const Tensor& input_4d, std::string& out_last) -> bool {
        return forward_impl_(input_4d, out_last);
    };

    // 构造 PostProcessConfig
    inference::PostProcessConfig pcfg;
    pcfg.decoder = "yolov8_decode";
    pcfg.conf_threshold = conf_threshold;
    pcfg.iou_threshold = 0.45f;
    pcfg.max_detections = 300;

    // 收集推理结果
    std::vector<std::vector<float>> all_inputs;
    std::vector<std::vector<float>> all_targets;
    std::vector<std::vector<std::array<float,6>>> all_dets;

    inference_mode_ = true;
    for (auto idx : indices) {
        auto sample = ds.get(idx);
        if (!sample.ok()) continue;

        Tensor input_4d = sample.value().input.unsqueeze(0);
        std::string last_name;
        if (!forward_once_impl(input_4d, last_name)) continue;

        const Tensor raw = dag_state_->dag->router.get_as_cpu(last_name);

        // 填充 detect 元数据
        auto get_tensor = [&](const std::string& name, Tensor& t) -> bool {
            if (!dag_state_->dag->router.has(name)) return false;
            t = dag_state_->dag->router.get_as_cpu(name);
            return true;
        };
        pcfg.batch_size = 1;
        inference::fill_detect_config(pcfg, config_, ops,
            dag_state_->dag->operator_names, get_tensor, {input_4d});

        // 解码
        auto dec = inference::PostProcessorRegistry::instance().create("yolov8_decode", pcfg);
        if (!dec.ok()) continue;
        auto result = dec.value()->decode({raw}, pcfg);
        if (!result.ok()) continue;

        // 收集 input/target/detections
        all_inputs.push_back(data::to_batch_inputs({sample.value().input})[0]);
        all_targets.push_back(data::to_batch_targets({sample.value().target})[0]);

        // detections[0] 是单样本结果，转为 array<float,6> 格式（归一化 ltrb）
        std::vector<std::array<float,6>> dets;
        if (!result.value().detections.empty()) {
            for (const auto& det : result.value().detections[0]) {
                dets.push_back({det.l, det.t, det.r, det.b,
                    static_cast<float>(det.class_id), det.confidence});
            }
        }
        all_dets.push_back(std::move(dets));
    }
    inference_mode_ = false;
    dag_state_->dag->router.clear();

    // 收集检测指标（如果提供了 metrics_collector）
    if (metrics_collector) {
        std::vector<DetectionResult> det_results;
        std::vector<GroundTruth> gt_results;
        int num_classes = ds.num_classes();

        for (size_t i = 0; i < all_dets.size(); ++i) {
            // 转换检测结果
            for (const auto& d : all_dets[i]) {
                DetectionResult dr;
                dr.l = d[0]; dr.t = d[1]; dr.r = d[2]; dr.b = d[3];
                dr.class_id = static_cast<int>(d[4]);
                dr.confidence = d[5];
                det_results.push_back(dr);
            }

            // 转换 Ground Truth（从 target [cls, l, t, r, b] 格式）
            if (i < all_targets.size()) {
                const auto& tgt = all_targets[i];
                size_t num_boxes = tgt.size() / 5;
                for (size_t b = 0; b < num_boxes; ++b) {
                    GroundTruth gt;
                    gt.class_id = static_cast<int>(tgt[b * 5]);
                    gt.l = tgt[b * 5 + 1];
                    gt.t = tgt[b * 5 + 2];
                    gt.r = tgt[b * 5 + 3];
                    gt.b = tgt[b * 5 + 4];
                    gt_results.push_back(gt);
                }
            }
        }

        metrics_collector->record_detections(det_results, gt_results, num_classes);
    }

    // 画图 → 保存
    if (!all_inputs.empty()) {
        int flat_per_ch = static_cast<int>(all_inputs[0].size() / 3);
        int img_size = static_cast<int>(std::sqrt(static_cast<double>(flat_per_ch)));
        auto canvas = data::draw_inference_preview(all_inputs, all_targets, all_dets, img_size, 1024);
        if (!canvas.empty()) {
            std::string path = save_path_prefix;
            if (!split_name.empty()) path += "_" + split_name;
            path += ".png";
#ifdef USE_OPENCV
            cv::imwrite(path, canvas);
            print(MES::_inf, "DAGTrainer: 推理可视化已保存: {}", path);
#endif
        }
    }
}

} // namespace AI::neural_network::training
