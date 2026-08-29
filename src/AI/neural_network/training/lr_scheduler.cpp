// lr_scheduler.cpp - 学习率调度器实现
//
// 计算规则：
// - Warmup 阶段（warmup_epochs>0 且 e<warmup_epochs）：线性插值升到 initial_lr
//   lr = warmup_initial_lr + (initial_lr - warmup_initial_lr)*e/warmup_epochs
// - 之后按原算法退火（epoch 以 e-warmup_epochs 计算，余弦分母仍用 total_epochs）：
//   None:        current = initial_lr
//   Step:        current = initial_lr * gamma^(floor(epoch/step_size))
//   Cosine:      current = final_lr + 0.5*(initial_lr-final_lr)*(1+cos(pi*epoch/total_epochs))
//   Exponential: current = initial_lr * gamma^epoch
// - warmup_epochs=0 时完全沿用旧行为，输出不变

#include "AI/neural_network/training/lr_scheduler.h"

#include <cmath>

namespace AI::neural_network {
namespace training {

// 圆周率常量（避免依赖平台相关的 M_PI）
namespace {
constexpr float kPi = 3.14159265358979323846f;
}

LRScheduler::LRScheduler(LRSchedulerConfig cfg)
    : config_(cfg),
      current_lr_(cfg.initial_lr) {}

float LRScheduler::compute_lr_(int epoch) const {
    // 防御：防止负 epoch 造成的异常效果
    const int e_raw = epoch < 0 ? 0 : epoch;
    const int warm = config_.warmup_epochs > 0 ? config_.warmup_epochs : 0;

    // 线性热身阶段：从 warmup_initial_lr 线性插值到 initial_lr
    if (warm > 0 && e_raw < warm) {
        const float frac = static_cast<float>(e_raw) / static_cast<float>(warm);
        return config_.warmup_initial_lr +
               (config_.initial_lr - config_.warmup_initial_lr) * frac;
    }

    // 正常退火阶段：warmup 开启时 epoch 偏移 warmup，保证 warmup 结束后衔接 initial_lr
    const int e = (warm > 0) ? (e_raw - warm) : e_raw;
    switch (config_.kind) {
        case LRSchedulerKind::Step: {
            const int steps = config_.step_size > 0 ? config_.step_size : 1;
            return config_.initial_lr * std::pow(config_.gamma, static_cast<float>(e / steps));
        }
        case LRSchedulerKind::Cosine: {
            const float denom = config_.total_epochs > 0 ? static_cast<float>(config_.total_epochs) : 1.0f;
            const float progress = static_cast<float>(e) / denom;
            return config_.final_lr + 0.5f * (config_.initial_lr - config_.final_lr) *
                                          (1.0f + std::cos(kPi * progress));
        }
        case LRSchedulerKind::Exponential:
            return config_.initial_lr * std::pow(config_.gamma, static_cast<float>(e));
        case LRSchedulerKind::None:
        default:
            return config_.initial_lr;
    }
}

void LRScheduler::step(Optimizer& opt, int epoch) {
    current_lr_ = compute_lr_(epoch);
    opt.set_learning_rate(current_lr_);
}

} // namespace training
} // namespace AI::neural_network