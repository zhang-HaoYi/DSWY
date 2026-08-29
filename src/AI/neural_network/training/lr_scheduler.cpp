// lr_scheduler.cpp - 学习率调度器实现
//
// 计算规则：
// - None:        current = initial_lr
// - Step:        current = initial_lr * gamma^(floor(epoch/step_size))
// - Cosine:      current = final_lr + 0.5*(initial_lr-final_lr)*(1+cos(pi*epoch/total_epochs))
// - Exponential: current = initial_lr * gamma^epoch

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
    const int e = epoch < 0 ? 0 : epoch;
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