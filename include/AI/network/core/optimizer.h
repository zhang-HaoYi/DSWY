// optimizer.h - 优化器声明
// 提供各种优化器（SGD、Adam、AdamW）及学习率调度器
//
// 支持的优化器：
// - SGD（随机梯度下降）
// - Momentum SGD（带动量的 SGD）
// - Adam（自适应矩估计）
// - AdamW（解耦权重衰减的 Adam）
//
// 支持的学习率调度器：
// - ConstantLR（固定学习率）
// - StepLR（阶梯衰减）
// - ExponentialLR（指数衰减）
// - CosineAnnealingLR（余弦退火）
// - WarmupCosineLR（预热+余弦退火）

#pragma once

#include <vector>
#include <cmath>
#include <algorithm>
#include <string>
#include <functional>
#include <memory>
#include <numeric>

#include "aligned_allocator.h"
#include "../../../message/print.hpp"

namespace AI {
namespace network {
namespace core {

// ========== 优化器类型枚举 ==========

enum class optimizer_type {
    _SGD,
    _MOMENTUM,
    _ADAM,
    _ADAMW
};

// ========== 学习率调度器 ==========

// 学习率调度器基类
class lr_scheduler {
public:
    virtual ~lr_scheduler() = default;
    virtual float get_lr(int epoch, int step) = 0;
    virtual std::string name() const = 0;
};

// 固定学习率（无调度）
class constant_lr : public lr_scheduler {
    float base_lr_;
public:
    explicit constant_lr(float base_lr) : base_lr_(base_lr) {}
    float get_lr(int, int) override { return base_lr_; }
    std::string name() const override { return "ConstantLR"; }
    float base_lr() const { return base_lr_; }
};

// 阶梯衰减：每隔 step_size 个 epoch，学习率乘以 gamma
class step_lr : public lr_scheduler {
    float base_lr_;
    int step_size_;
    float gamma_;
public:
    step_lr(float base_lr, int step_size, float gamma = 0.1f)
        : base_lr_(base_lr), step_size_(step_size), gamma_(gamma) {}
    float get_lr(int epoch, int) override {
        int steps = epoch / step_size_;
        return base_lr_ * std::pow(gamma_, static_cast<float>(steps));
    }
    std::string name() const override { return "StepLR"; }
    float base_lr() const { return base_lr_; }
};

// 指数衰减：lr = base_lr * gamma^epoch
class exponential_lr : public lr_scheduler {
    float base_lr_;
    float gamma_;
public:
    exponential_lr(float base_lr, float gamma) : base_lr_(base_lr), gamma_(gamma) {}
    float get_lr(int epoch, int) override {
        return base_lr_ * std::pow(gamma_, static_cast<float>(epoch));
    }
    std::string name() const override { return "ExponentialLR"; }
    float base_lr() const { return base_lr_; }
};

// 余弦退火：lr = min_lr + 0.5*(base_lr - min_lr)*(1 + cos(pi * epoch / max_epochs))
class cosine_annealing_lr : public lr_scheduler {
    float base_lr_;
    float min_lr_;
    int max_epochs_;
public:
    cosine_annealing_lr(float base_lr, int max_epochs, float min_lr = 0.0f)
        : base_lr_(base_lr), min_lr_(min_lr), max_epochs_(max_epochs) {}
    float get_lr(int epoch, int) override {
        if (max_epochs_ <= 0) return base_lr_;
        float ratio = static_cast<float>(epoch) / static_cast<float>(max_epochs_);
        return min_lr_ + 0.5f * (base_lr_ - min_lr_) * (1.0f + std::cos(3.14159265f * ratio));
    }
    std::string name() const override { return "CosineAnnealingLR"; }
    float base_lr() const { return base_lr_; }
};

// 预热+余弦退火：先线性预热 warmup_steps 步，再余弦衰减
class warmup_cosine_lr : public lr_scheduler {
    float base_lr_;
    int warmup_steps_;
    int total_steps_;
    float min_lr_;
public:
    warmup_cosine_lr(float base_lr, int warmup_steps, int total_steps, float min_lr = 0.0f)
        : base_lr_(base_lr), warmup_steps_(warmup_steps), total_steps_(total_steps), min_lr_(min_lr) {}
    float get_lr(int, int step) override {
        if (step < warmup_steps_) {
            return base_lr_ * static_cast<float>(step) / static_cast<float>((std::max)(1, warmup_steps_));
        }
        float progress = static_cast<float>(step - warmup_steps_) /
                         static_cast<float>((std::max)(1, total_steps_ - warmup_steps_));
        progress = (std::min)(progress, 1.0f);
        return min_lr_ + 0.5f * (base_lr_ - min_lr_) * (1.0f + std::cos(3.14159265f * progress));
    }
    std::string name() const override { return "WarmupCosineLR"; }
    float base_lr() const { return base_lr_; }
};

// 预热+固定学习率：先线性预热 warmup_steps 步，之后保持 base_lr 不变
class warmup_constant_lr : public lr_scheduler {
    float base_lr_;
    int warmup_steps_;
public:
    warmup_constant_lr(float base_lr, int warmup_steps)
        : base_lr_(base_lr), warmup_steps_(warmup_steps) {}
    float get_lr(int, int step) override {
        if (step < warmup_steps_) {
            return base_lr_ * static_cast<float>(step) / static_cast<float>((std::max)(1, warmup_steps_));
        }
        return base_lr_;
    }
    std::string name() const override { return "WarmupConstantLR"; }
    float base_lr() const { return base_lr_; }
};

// ========== 参数组（支持不同层使用不同学习率） ==========

struct param_group {
    core::aligned_vector<float>* params = nullptr;
    core::aligned_vector<float>* grads = nullptr;
    float lr = 0.001f;
    float weight_decay = 0.0f;
};

// ========== 优化器基类 ==========

class optimizer_base {
protected:
    float base_lr_;
    float weight_decay_;
    int step_count_ = 0;
    int epoch_count_ = 0;
    std::shared_ptr<lr_scheduler> scheduler_;

public:
    optimizer_base(float lr, float weight_decay = 0.0f)
        : base_lr_(lr), weight_decay_(weight_decay) {}
    virtual ~optimizer_base() = default;

    virtual void update(param_group& group) = 0;
    virtual std::string name() const = 0;

    void set_scheduler(std::shared_ptr<lr_scheduler> scheduler) { scheduler_ = scheduler; }

    void step() {
        ++step_count_;
        if (scheduler_) {
            base_lr_ = scheduler_->get_lr(epoch_count_, step_count_);
        }
    }

    void new_epoch() { ++epoch_count_; }

    float get_lr() const { return base_lr_; }
    void set_lr(float lr) { base_lr_ = lr; }
    int get_step() const { return step_count_; }
    int get_epoch() const { return epoch_count_; }

    virtual void reset() {
        step_count_ = 0;
        epoch_count_ = 0;
    }
};

// ========== SGD 优化器（带动量 + L2权重衰减） ==========

class sgd_optimizer : public optimizer_base {
    float momentum_;
    std::vector<float> velocity_w_;
    std::vector<float> velocity_b_;
    bool initialized_ = false;
    size_t param_size_ = 0;

public:
    sgd_optimizer(float lr = 0.01f, float momentum = 0.9f, float weight_decay = 0.0f)
        : optimizer_base(lr, weight_decay), momentum_(momentum) {}

    std::string name() const override;
    void update(param_group& group) override;
    void reset() override;
};

// ========== Adam 优化器 ==========

class adam_optimizer : public optimizer_base {
    float beta1_;
    float beta2_;
    float epsilon_;
    std::vector<float> m_;  // 一阶矩估计
    std::vector<float> v_;  // 二阶矩估计
    int t_ = 0;
    size_t param_size_ = 0;

public:
    adam_optimizer(float lr = 0.001f, float beta1 = 0.9f, float beta2 = 0.999f,
                   float epsilon = 1e-8f, float weight_decay = 0.0f)
        : optimizer_base(lr, weight_decay), beta1_(beta1), beta2_(beta2), epsilon_(epsilon) {}

    std::string name() const override;
    void update(param_group& group) override;
    void reset() override;
};

// ========== AdamW 优化器（解耦权重衰减） ==========

class adamw_optimizer : public optimizer_base {
    float beta1_;
    float beta2_;
    float epsilon_;
    std::vector<float> m_;
    std::vector<float> v_;
    int t_ = 0;
    size_t param_size_ = 0;

public:
    adamw_optimizer(float lr = 0.001f, float beta1 = 0.9f, float beta2 = 0.999f,
                    float epsilon = 1e-8f, float weight_decay = 0.01f)
        : optimizer_base(lr, weight_decay), beta1_(beta1), beta2_(beta2), epsilon_(epsilon) {}

    std::string name() const override;
    void update(param_group& group) override;
    void reset() override;
};

// ========== 梯度裁剪工具 ==========

// 按范数裁剪梯度
void clip_grad_norm(core::aligned_vector<float>& grads, float max_norm);

// 按值裁剪梯度
void clip_grad_value(core::aligned_vector<float>& grads, float clip_value);

// ========== 工厂函数 ==========

// 创建优化器
std::unique_ptr<optimizer_base> create_optimizer(
    optimizer_type type, float lr = 0.001f, float momentum = 0.9f,
    float weight_decay = 0.0f);

} // namespace core
} // namespace network
} // namespace AI
