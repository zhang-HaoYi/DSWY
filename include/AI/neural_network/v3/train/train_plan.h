// train_plan.h - T7 训练计划：同一 IR 派生 train 变体 ExecPlan（编译期 pass）
//
// 方案 §6 T7 / C11：
// - **train|infer 是编译变体**，不是图字段：同一 IR 先按 infer 变体编译出前向计划
//   （前向节点/参数/权重布局逐字复用推理计划），再由本 pass 派生 train 计划：
//     ① 追加损失节点（每任务一个，参数来自 task head spec / 配置，表驱动）
//     ② 由 plan 的依赖图生成反向序（不是手写逆序循环；只含对损失有梯度贡献的节点）
//     ③ 按 plan 的 value 形状登记梯度缓冲（追加到 plan.memory 槽表）
//     ④ 绑定优化器/调度器参数（TrainOptions 随计划保存，执行体只读）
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

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "AI/neural_network/compute/compute_device.h"
#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/exec_plan.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/loss/loss.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3::train {

// ── 训练选项（v3 自有，不借 v1 训练头）──────────────────────────────────────
// 一份结构同时承担「编译期派生输入」与「计划内随存配置」两职：损失参数、优化器/调度器
// 与训练循环参数都在这里定义语义，TrainPlan 原样保存一份，执行体只读不再另求配置。
struct TrainOptions {
    // 全局损失配置（键见 loss::apply_loss_params）；任务 head spec 内的 loss_* 键
    // 可按任务覆盖（表驱动，改配置零代码）
    Params loss_params;
    // 优化器 / 学习率调度（字段语义对齐 v1 TrainConfig，缺省值同 v1）
    std::string optimizer = "sgd";  // sgd | adam | adamw（经 training::Optimizer）
    double lr = 0.01;
    double momentum = 0.937;        // >0 或 adam ⇒ stateful（检查点不覆盖动量/矩）
    double weight_decay = 0.0005;
    double max_grad_norm = 10.0;    // 梯度裁剪阈值（0 = 关闭；裁剪在 Optimizer::step 首部）
    std::string lr_scheduler_type = "cosine";  // cosine | step | exponential | none
    int warmup_epochs = 3;
    double warmup_lr = 0.001;
    double final_lr = 0.0001;
    // 训练循环
    int epochs = 100;
    std::size_t batch_size = 16;
    unsigned seed = 42;
    compute::compute_device device = compute::compute_device::CPU;
    int log_every = 10;             // 每 N 批打印（0 关闭）
    int save_every = 0;             // 每 N epoch 落检查点（0 关闭）
    std::string checkpoint_dir;     // 检查点目录（空 = 不落盘）
    bool log = true;                // 逐 epoch / 逐批日志总开关
    bool evaluate_val = true;       // 验证总开关（false = 不评估验证集）
    // 验证间隔（epoch 粒度，T5）：仅当 evaluate_val 为真、val_interval > 0 且
    // (epoch + 1) % val_interval == 0 的 epoch（1-based 轮次）才运行验证；<=0 关闭验证。
    // 库侧缺省 1 = 保留既有「每 epoch 验证」行为；model 侧 app_config.val_interval
    // （缺省 10）映射到本字段，使 v3 与 v1 的 val_interval 语义一致。
    int val_interval = 1;
    // 训练批次预览（T4：移植 v1 DAGTrainer 的当前批次图像预览，绘制复用
    // data::batch_visualizer）。缺省值与 v1 同源：visualize=false / visualize_every=1
    // 对齐 dag_trainer.h:82-83；model 侧由训练配置菜单项16 的 vis_enabled 映射为
    // true，v1 映射口径见 examples/model/train/train_common.cpp:61-62，v3 同款映射在
    // examples/model/train/train_v3.cpp 的 map_train_options。
    bool visualize = false;         // 是否绘制当前批次图像网格（关态零拷贝零窗口）
    int visualize_every = 1;        // 降频：1=每批；>1 每 N 批取模触发一次；<=0 关闭
    // ── 混合精度（T13；路线 A：存储 fp16 + 计算 fp32）──
    // 库侧缺省 false = 既有 fp32 路径逐位不变；仅显式开启且设备为 GPU/DX12 时生效。
    // CPU/GL 路径 no-op/拒绝（Trainer init 打告警，v3 训练设备只支持 CPU 与 RHI-DX12）。
    // 主权重/优化器状态/BN 统计/loss 仍为 CPU fp32；仅 GPU 激活与梯度缓冲以 fp16 存储，
    // 计算核保持路线 A（fp32 算）；TrainSession 的 upload_grad 等按 active_dtype 收口。
    bool autocast = false;
    // 动态 loss scaling（语义对齐 v1 TrainConfig）：仅 autocast 且 GPU 生效；
    // loss_scale_init=0 取默认 2^16，growth_interval=0 取默认 2000。
    // pose（has_kpt）训练在 Trainer 侧把默认/非法初值替换为安全默认 4（默认 2^16 会
    // 使 kpt 权重 12 的梯度在 fp16 缓冲溢出丢步）；显式合法值仍按用户配置生效。
    float loss_scale_init = 0.0f;
    int loss_scale_growth_interval = 0;
    // 计划派生结果：由 compile_train 按 optimizer / momentum 算出，执行体只读
    bool stateful = false;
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

// ── train 计划 ──────────────────────────────────────────────────────────────
struct TrainPlan {
    ExecPlan plan;                    // variant == train（含损失节点 / 反向序 / 梯度槽）
    // 计划随存训练配置（优化器/调度器参数已由 compile_train 补齐 stateful）
    TrainOptions options;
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
