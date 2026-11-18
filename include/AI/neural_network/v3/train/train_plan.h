// train_plan.h - T7 训练计划：同一 IR 派生 train 变体 ExecPlan（编译期 pass）
//
// 方案 §6 T7 / C11：
// - **train|infer 是编译变体**，不是图字段：同一 IR 先按 infer 变体编译出前向计划
//   （前向节点/参数/权重布局逐字复用推理计划），再由本 pass 派生 train 计划：
//     ① 追加损失节点（每任务一个，参数来自 task head spec / 配置，表驱动）
//     ② 由 plan 的依赖图生成反向序（不是手写逆序循环；只含对损失有梯度贡献的节点）
//     ③ 按 plan 的 value 形状登记梯度缓冲（追加到 plan.memory 槽表）
//     ④ 绑定优化器/调度器参数（TrainBinding）
// - plan_hash 可区分：train 计划含 variant=train、损失节点、梯度槽 ⇒ canonical_json
//   与 infer 计划不同；infer 计划的 hash 行为一字未改（本 pass 不改 compile）。
// - 派生发生在**编译期**；执行期 TrainRunner 只消费 plan，不做图变换、不分支图结构。
//
// 错误码（确定性前缀 V3TR）：
//   V3TR1001 train 变体缺少可训练任务（IR 无 loss 声明）
//   V3TR1002 任务 head spec 非法 / 缺 branch_node
//   V3TR1003 任务输出 value 不在计划中
//   V3TR1004 损失布局非法（nc/reg_max/class_kpt_* 不匹配）
//   V3TR1005 反向序为空（损失输入无生产者）

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/exec_plan.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/loss/loss.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3::train {

// ── 训练编译选项（损失参数表驱动；优化器/调度器绑定）────────────────────────
struct TrainOptions {
    // 全局损失配置（键见 loss::apply_loss_params）；任务 head spec 内的 loss_* 键
    // 可按任务覆盖（表驱动，改配置零代码）
    Params loss_params;
    std::string optimizer = "sgd";  // sgd | adam | adamw（经 training::Optimizer）
    double lr = 0.01;
    double momentum = 0.0;          // >0 或 adam ⇒ binding.stateful（检查点不覆盖动量/矩）
    double weight_decay = 0.0;
};

// ── 损失节点（plan 内节点 + 消费端规格）────────────────────────────────────
struct LossNodeSpec {
    std::string task;        // IR task 名
    std::string node;        // plan 节点名（loss/<task>）
    std::string output;      // 标量 loss value 名（loss/<task>/scalar）
    std::string pred_value;  // 预测 value 名（det 或 kpt 输出）
    loss::LossSpec spec;     // 布局 + 权重（同时写进节点 params ⇒ 进 plan_hash）
};

// ── 梯度缓冲（来自内存计划；按 value 名登记槽）──────────────────────────────
struct GradBuffer {
    std::string value;           // "grad/<value>" 槽名
    int slot = -1;               // plan.memory.slots 中的槽号
    std::int64_t bytes = 0;      // 0 = 动态轴（形状符号维）
};

// ── 优化器/调度器绑定 ───────────────────────────────────────────────────────
struct TrainBinding {
    std::string optimizer = "sgd";
    double lr = 0.01;
    double momentum = 0.0;
    double weight_decay = 0.0;
    bool stateful = false;  // true ⇒ 动量/Adam 矩不在检查点内（本轮只验无状态 SGD 续训）
    std::vector<std::string> param_owners;  // 有参数的节点名（节点序）
};

// ── train 计划 ──────────────────────────────────────────────────────────────
struct TrainPlan {
    ExecPlan plan;                    // variant == train（含损失节点 / 反向序 / 梯度槽）
    TrainBinding binding;
    std::vector<LossNodeSpec> losses;
    std::size_t forward_node_count = 0;  // plan.nodes[0, forward) = 前向（其余为损失节点）
    std::vector<GradBuffer> grad_buffers;
    const std::string& plan_hash() const { return hash_cache_; }
    std::string hash_cache_;
};

// 从同一 IR 派生 train 计划（内部先按 infer 变体编译前向计划）。
mylib::result<TrainPlan> compile_train(const Ir& ir,
                                       const registry::Registry& reg,
                                       const compile::CompileOptions& opts,
                                       const TrainOptions& train_opts);

}  // namespace AI::neural_network::v3::train
