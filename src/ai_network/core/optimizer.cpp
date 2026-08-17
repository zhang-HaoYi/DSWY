// optimizer.cpp - 优化器实现
// 实现 SGD、Adam、AdamW 优化器及学习率调度器

#include "AI/network/core/optimizer.h"
#include <cmath>
#include <algorithm>

namespace AI {
namespace network {
namespace core {

// ========== sgd_optimizer 实现 ==========

std::string sgd_optimizer::name() const { 
    return "SGD"; 
}

void sgd_optimizer::update(param_group& group) {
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

void sgd_optimizer::reset() {
    optimizer_base::reset();
    velocity_w_.clear();
    velocity_b_.clear();
    initialized_ = false;
}

// ========== adam_optimizer 实现 ==========

std::string adam_optimizer::name() const { 
    return "Adam"; 
}

void adam_optimizer::update(param_group& group) {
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

void adam_optimizer::reset() {
    optimizer_base::reset();
    m_.clear();
    v_.clear();
    t_ = 0;
    param_size_ = 0;
}

// ========== adamw_optimizer 实现 ==========

std::string adamw_optimizer::name() const { 
    return "AdamW"; 
}

void adamw_optimizer::update(param_group& group) {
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

void adamw_optimizer::reset() {
    optimizer_base::reset();
    m_.clear();
    v_.clear();
    t_ = 0;
    param_size_ = 0;
}

// ========== 梯度裁剪工具实现 ==========

void clip_grad_norm(core::aligned_vector<float>& grads, float max_norm) {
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

void clip_grad_value(core::aligned_vector<float>& grads, float clip_value) {
    for (float& g : grads) {
        g = (std::max)(-clip_value, (std::min)(clip_value, g));
    }
}

// ========== 工厂函数实现 ==========

std::unique_ptr<optimizer_base> create_optimizer(
    optimizer_type type, float lr, float momentum,
    float weight_decay)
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
