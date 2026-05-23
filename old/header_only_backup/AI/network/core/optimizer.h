#pragma once

#include <vector>
#include <cmath>
#include <algorithm>
#include <string>
#include <functional>
#include <memory>
#include <numeric>

#include "../../../message/print.h"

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
            return base_lr_ * static_cast<float>(step) / static_cast<float>(std::max(1, warmup_steps_));
        }
        float progress = static_cast<float>(step - warmup_steps_) /
                         static_cast<float>(std::max(1, total_steps_ - warmup_steps_));
        progress = std::min(progress, 1.0f);
        return min_lr_ + 0.5f * (base_lr_ - min_lr_) * (1.0f + std::cos(3.14159265f * progress));
    }
    std::string name() const override { return "WarmupCosineLR"; }
    float base_lr() const { return base_lr_; }
};

// ========== 参数组（支持不同层使用不同学习率） ==========

struct param_group {
    std::vector<float>* params = nullptr;
    std::vector<float>* grads = nullptr;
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

    std::string name() const override { return "SGD"; }

    void update(param_group& group) override {
        if (!group.params || !group.grads) return;
        if (group.params->size() != group.grads->size()) return;

        size_t n = group.params->size();

        if (!initialized_ || param_size_ != n) {
            velocity_w_.assign(n, 0.0f);
            param_size_ = n;
            initialized_ = true;
        }

        float lr = scheduler_ ? scheduler_->get_lr(epoch_count_, step_count_) : base_lr_;

        for (size_t i = 0; i < n; ++i) {
            float g = (*group.grads)[i];
            if (group.weight_decay > 0.0f) {
                g += group.weight_decay * (*group.params)[i];
            }
            velocity_w_[i] = momentum_ * velocity_w_[i] + lr * g;
            (*group.params)[i] -= velocity_w_[i];
        }
    }

    void reset() override {
        optimizer_base::reset();
        velocity_w_.clear();
        velocity_b_.clear();
        initialized_ = false;
    }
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

    std::string name() const override { return "Adam"; }

    void update(param_group& group) override {
        if (!group.params || !group.grads) return;
        if (group.params->size() != group.grads->size()) return;

        size_t n = group.params->size();

        if (param_size_ != n) {
            m_.assign(n, 0.0f);
            v_.assign(n, 0.0f);
            param_size_ = n;
        }

        ++t_;
        float lr = scheduler_ ? scheduler_->get_lr(epoch_count_, step_count_) : base_lr_;
        float bias_correction1 = 1.0f - std::pow(beta1_, static_cast<float>(t_));
        float bias_correction2 = 1.0f - std::pow(beta2_, static_cast<float>(t_));
        float lr_t = lr * std::sqrt(bias_correction2) / bias_correction1;

        for (size_t i = 0; i < n; ++i) {
            float g = (*group.grads)[i];
            if (group.weight_decay > 0.0f) {
                g += group.weight_decay * (*group.params)[i];
            }

            m_[i] = beta1_ * m_[i] + (1.0f - beta1_) * g;
            v_[i] = beta2_ * v_[i] + (1.0f - beta2_) * g * g;

            (*group.params)[i] -= lr_t * m_[i] / (std::sqrt(v_[i]) + epsilon_);
        }
    }

    void reset() override {
        optimizer_base::reset();
        m_.clear();
        v_.clear();
        t_ = 0;
        param_size_ = 0;
    }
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

    std::string name() const override { return "AdamW"; }

    void update(param_group& group) override {
        if (!group.params || !group.grads) return;
        if (group.params->size() != group.grads->size()) return;

        size_t n = group.params->size();

        if (param_size_ != n) {
            m_.assign(n, 0.0f);
            v_.assign(n, 0.0f);
            param_size_ = n;
        }

        ++t_;
        float lr = scheduler_ ? scheduler_->get_lr(epoch_count_, step_count_) : base_lr_;
        float bias_correction1 = 1.0f - std::pow(beta1_, static_cast<float>(t_));
        float bias_correction2 = 1.0f - std::pow(beta2_, static_cast<float>(t_));
        float lr_t = lr * std::sqrt(bias_correction2) / bias_correction1;

        for (size_t i = 0; i < n; ++i) {
            float g = (*group.grads)[i];

            // 解耦权重衰减：直接作用于参数，不经过动量
            if (group.weight_decay > 0.0f) {
                (*group.params)[i] -= lr * group.weight_decay * (*group.params)[i];
            }

            m_[i] = beta1_ * m_[i] + (1.0f - beta1_) * g;
            v_[i] = beta2_ * v_[i] + (1.0f - beta2_) * g * g;

            (*group.params)[i] -= lr_t * m_[i] / (std::sqrt(v_[i]) + epsilon_);
        }
    }

    void reset() override {
        optimizer_base::reset();
        m_.clear();
        v_.clear();
        t_ = 0;
        param_size_ = 0;
    }
};

// ========== 梯度裁剪工具 ==========

inline void clip_grad_norm(std::vector<float>& grads, float max_norm) {
    float norm_sq = 0.0f;
    for (float g : grads) {
        norm_sq += g * g;
    }
    float norm = std::sqrt(norm_sq);
    if (norm > max_norm) {
        float scale = max_norm / norm;
        for (float& g : grads) {
            g *= scale;
        }
    }
}

inline void clip_grad_value(std::vector<float>& grads, float clip_value) {
    for (float& g : grads) {
        g = std::max(-clip_value, std::min(clip_value, g));
    }
}

// ========== 工厂函数 ==========

inline std::unique_ptr<optimizer_base> create_optimizer(
    optimizer_type type, float lr = 0.001f, float momentum = 0.9f,
    float weight_decay = 0.0f)
{
    switch (type) {
    case optimizer_type::_SGD:
        return std::make_unique<sgd_optimizer>(lr, 0.0f, weight_decay);
    case optimizer_type::_MOMENTUM:
        return std::make_unique<sgd_optimizer>(lr, momentum, weight_decay);
    case optimizer_type::_ADAM:
        return std::make_unique<adam_optimizer>(lr, 0.9f, 0.999f, 1e-8f, weight_decay);
    case optimizer_type::_ADAMW:
        return std::make_unique<adamw_optimizer>(lr, 0.9f, 0.999f, 1e-8f, weight_decay);
    default:
        return std::make_unique<sgd_optimizer>(lr, 0.0f, weight_decay);
    }
}

} // namespace core
} // namespace network
} // namespace AI
