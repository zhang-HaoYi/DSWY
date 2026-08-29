// lr_scheduler.h - 学习率调度器（Step / Cosine / Exponential，可选线性 Warmup）
//
// 功能：
// - 依据当前 epoch 计算学习率并写入 Optimizer
// - 支持固定（None）、步进衰减（Step）、余弦退火（Cosine）、指数衰减（Exponential）
// - 可选线性热身（Warmup）：warmup_epochs 内从 warmup_initial_lr 线性升到 initial_lr，之后正常退火
// - 全程 mylib::result，不抛异常

#pragma once

#include "AI/neural_network/training/optimizer.h"

namespace AI::neural_network {
namespace training {

// 学习率调度算法类型
enum class LRSchedulerKind {
    None,         // 固定学习率，不调度
    Step,         // 步进衰减：每 step_size 个 epoch 乘以 gamma
    Cosine,       // 余弦退火：从 initial_lr 平滑降到 final_lr
    Exponential,  // 指数衰减：每 epoch 乘以 gamma
};

// 学习率调度器配置
struct LRSchedulerConfig {
    LRSchedulerKind kind = LRSchedulerKind::None;  // 调度算法，默认固定
    float initial_lr = 1e-3f;                      // 初始学习率
    float final_lr = 0.0f;                         // 余弦退火的最终学习率
    int total_epochs = 100;                        // 余弦退火的总 epoch 数
    int step_size = 10;                            // 步进衰减的步长
    float gamma = 0.1f;                            // 衰减因子
    int warmup_epochs = 0;                         // 线性热身 epoch 数（0 表示关闭，行为与旧版完全一致）
    float warmup_initial_lr = 0.0f;                // 热身起始学习率（仅 warmup_epochs>0 时生效）
};

// 学习率调度器
class LRScheduler {
public:
    explicit LRScheduler(LRSchedulerConfig cfg);

    // 依据 epoch 计算学习率并写入 Optimizer，更新 current_lr_
    void step(Optimizer& opt, int epoch);

    // 返回最近一次计算的学习率（未调用 step 前返回 initial_lr）
    float current_lr() const { return current_lr_; }

private:
    // 依据当前 epoch 计算学习率
    float compute_lr_(int epoch) const;

    LRSchedulerConfig config_;
    float current_lr_;
};

} // namespace training
} // namespace AI::neural_network