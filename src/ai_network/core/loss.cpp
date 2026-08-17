// loss.cpp - 损失函数实现
// 实现各种损失函数及其梯度计算

#include "AI/network/core/loss.h"
#include "AI/network/core/aligned_allocator.h"
#include <algorithm>

namespace AI {
namespace network {
namespace core {

template<typename T> using aligned_vector = AI::network::core::aligned_vector<T>;

namespace loss {

float mse(const core::aligned_vector<float>& pred, const core::aligned_vector<float>& target) {
    if (pred.size() != target.size()) {
        print(MES::_err, "<AI_NET_LOSS> MSE: 预测值与目标值大小不匹配");
        return 0.0f;
    }
    
    if (pred.empty()) {
        print(MES::_err, "<AI_NET_LOSS> MSE: 输入为空");
        return 0.0f;
    }
    
    float sum = 0.0f;
    for (size_t i = 0; i < pred.size(); ++i) {
        float diff = pred[i] - target[i];
        sum += diff * diff;
    }
    
    return sum / static_cast<float>(pred.size());
}

core::aligned_vector<float> mse_grad(const core::aligned_vector<float>& pred, const core::aligned_vector<float>& target) {
    if (pred.size() != target.size()) {
        print(MES::_err, "<AI_NET_LOSS> MSE_GRAD: 预测值与目标值大小不匹配");
        return {};
    }
    
    if (pred.empty()) {
        print(MES::_err, "<AI_NET_LOSS> MSE_GRAD: 输入为空");
        return {};
    }
    
    core::aligned_vector<float> grad(pred.size());
    float scale = 2.0f / static_cast<float>(pred.size());
    
    for (size_t i = 0; i < pred.size(); ++i) {
        grad[i] = scale * (pred[i] - target[i]);
    }
    
    return grad;
}

float cross_entropy(const core::aligned_vector<float>& pred, const core::aligned_vector<float>& target) {
    if (pred.size() != target.size()) {
        print(MES::_err, "<AI_NET_LOSS> CROSS_ENTROPY: 预测值与目标值大小不匹配");
        return 0.0f;
    }
    
    if (pred.empty()) {
        print(MES::_err, "<AI_NET_LOSS> CROSS_ENTROPY: 输入为空");
        return 0.0f;
    }
    
    float sum = 0.0f;
    constexpr float epsilon = 1e-7f;
    
    for (size_t i = 0; i < pred.size(); ++i) {
        float p = std::clamp(pred[i], epsilon, 1.0f - epsilon);
        sum -= target[i] * std::log(p);
    }
    
    return sum / static_cast<float>(pred.size());
}

core::aligned_vector<float> cross_entropy_grad(const core::aligned_vector<float>& pred, const core::aligned_vector<float>& target) {
    if (pred.size() != target.size()) {
        print(MES::_err, "<AI_NET_LOSS> CROSS_ENTROPY_GRAD: 预测值与目标值大小不匹配");
        return {};
    }
    
    if (pred.empty()) {
        print(MES::_err, "<AI_NET_LOSS> CROSS_ENTROPY_GRAD: 输入为空");
        return {};
    }
    
    core::aligned_vector<float> grad(pred.size());
    constexpr float epsilon = 1e-7f;
    float scale = 1.0f / static_cast<float>(pred.size());
    
    for (size_t i = 0; i < pred.size(); ++i) {
        float p = std::clamp(pred[i], epsilon, 1.0f - epsilon);
        grad[i] = -scale * target[i] / p;
    }
    
    return grad;
}

float cross_entropy_softmax(const core::aligned_vector<float>& logits, int target_class) {
    if (logits.empty()) {
        print(MES::_err, "<AI_NET_LOSS> CROSS_ENTROPY_SOFTMAX: 输入为空");
        return 0.0f;
    }
    
    if (target_class < 0 || target_class >= static_cast<int>(logits.size())) {
        print(MES::_err, "<AI_NET_LOSS> CROSS_ENTROPY_SOFTMAX: 目标类别超出范围");
        return 0.0f;
    }
    
    float max_logit = *std::max_element(logits.begin(), logits.end());
    float sum_exp = 0.0f;
    
    for (const auto& logit : logits) {
        sum_exp += std::exp(logit - max_logit);
    }
    
    float log_sum_exp = max_logit + std::log(sum_exp);
    
    return log_sum_exp - logits[target_class];
}

core::aligned_vector<float> cross_entropy_softmax_grad(const core::aligned_vector<float>& logits, int target_class) {
    if (logits.empty()) {
        print(MES::_err, "<AI_NET_LOSS> CROSS_ENTROPY_SOFTMAX_GRAD: 输入为空");
        return {};
    }
    
    if (target_class < 0 || target_class >= static_cast<int>(logits.size())) {
        print(MES::_err, "<AI_NET_LOSS> CROSS_ENTROPY_SOFTMAX_GRAD: 目标类别超出范围");
        return {};
    }
    
    float max_logit = *std::max_element(logits.begin(), logits.end());
    float sum_exp = 0.0f;
    
    for (const auto& logit : logits) {
        sum_exp += std::exp(logit - max_logit);
    }
    
    core::aligned_vector<float> grad(logits.size());
    for (size_t i = 0; i < logits.size(); ++i) {
        float softmax_val = std::exp(logits[i] - max_logit) / sum_exp;
        grad[i] = softmax_val - (static_cast<int>(i) == target_class ? 1.0f : 0.0f);
    }
    
    return grad;
}

float binary_cross_entropy(const core::aligned_vector<float>& pred, const core::aligned_vector<float>& target) {
    if (pred.size() != target.size()) {
        print(MES::_err, "<AI_NET_LOSS> BCE: 预测值与目标值大小不匹配");
        return 0.0f;
    }
    
    if (pred.empty()) {
        print(MES::_err, "<AI_NET_LOSS> BCE: 输入为空");
        return 0.0f;
    }
    
    float sum = 0.0f;
    constexpr float epsilon = 1e-7f;
    
    for (size_t i = 0; i < pred.size(); ++i) {
        float p = std::clamp(pred[i], epsilon, 1.0f - epsilon);
        sum -= target[i] * std::log(p) + (1.0f - target[i]) * std::log(1.0f - p);
    }
    
    return sum / static_cast<float>(pred.size());
}

core::aligned_vector<float> binary_cross_entropy_grad(const core::aligned_vector<float>& pred, const core::aligned_vector<float>& target) {
    if (pred.size() != target.size()) {
        print(MES::_err, "<AI_NET_LOSS> BCE_GRAD: 预测值与目标值大小不匹配");
        return {};
    }
    
    if (pred.empty()) {
        print(MES::_err, "<AI_NET_LOSS> BCE_GRAD: 输入为空");
        return {};
    }
    
    core::aligned_vector<float> grad(pred.size());
    constexpr float epsilon = 1e-7f;
    float scale = 1.0f / static_cast<float>(pred.size());
    
    for (size_t i = 0; i < pred.size(); ++i) {
        float p = std::clamp(pred[i], epsilon, 1.0f - epsilon);
        grad[i] = scale * ((p - target[i]) / (p * (1.0f - p)));
    }
    
    return grad;
}

float mae(const core::aligned_vector<float>& pred, const core::aligned_vector<float>& target) {
    if (pred.size() != target.size()) {
        print(MES::_err, "<AI_NET_LOSS> MAE: 预测值与目标值大小不匹配");
        return 0.0f;
    }
    
    if (pred.empty()) {
        print(MES::_err, "<AI_NET_LOSS> MAE: 输入为空");
        return 0.0f;
    }
    
    float sum = 0.0f;
    for (size_t i = 0; i < pred.size(); ++i) {
        sum += std::abs(pred[i] - target[i]);
    }
    
    return sum / static_cast<float>(pred.size());
}

core::aligned_vector<float> mae_grad(const core::aligned_vector<float>& pred, const core::aligned_vector<float>& target) {
    if (pred.size() != target.size()) {
        print(MES::_err, "<AI_NET_LOSS> MAE_GRAD: 预测值与目标值大小不匹配");
        return {};
    }
    
    if (pred.empty()) {
        print(MES::_err, "<AI_NET_LOSS> MAE_GRAD: 输入为空");
        return {};
    }
    
    core::aligned_vector<float> grad(pred.size());
    float scale = 1.0f / static_cast<float>(pred.size());
    
    for (size_t i = 0; i < pred.size(); ++i) {
        float diff = pred[i] - target[i];
        grad[i] = scale * (diff > 0.0f ? 1.0f : (diff < 0.0f ? -1.0f : 0.0f));
    }
    
    return grad;
}

float huber_loss(const core::aligned_vector<float>& pred, const core::aligned_vector<float>& target, float delta) {
    if (pred.size() != target.size()) {
        print(MES::_err, "<AI_NET_LOSS> HUBER: 预测值与目标值大小不匹配");
        return 0.0f;
    }
    
    if (pred.empty()) {
        print(MES::_err, "<AI_NET_LOSS> HUBER: 输入为空");
        return 0.0f;
    }
    
    float sum = 0.0f;
    for (size_t i = 0; i < pred.size(); ++i) {
        float diff = std::abs(pred[i] - target[i]);
        if (diff <= delta) {
            sum += 0.5f * diff * diff;
        } else {
            sum += delta * (diff - 0.5f * delta);
        }
    }
    
    return sum / static_cast<float>(pred.size());
}

core::aligned_vector<float> huber_loss_grad(const core::aligned_vector<float>& pred, const core::aligned_vector<float>& target, float delta) {
    if (pred.size() != target.size()) {
        print(MES::_err, "<AI_NET_LOSS> HUBER_GRAD: 预测值与目标值大小不匹配");
        return {};
    }
    
    if (pred.empty()) {
        print(MES::_err, "<AI_NET_LOSS> HUBER_GRAD: 输入为空");
        return {};
    }
    
    core::aligned_vector<float> grad(pred.size());
    float scale = 1.0f / static_cast<float>(pred.size());
    
    for (size_t i = 0; i < pred.size(); ++i) {
        float diff = pred[i] - target[i];
        float abs_diff = std::abs(diff);
        if (abs_diff <= delta) {
            grad[i] = scale * diff;
        } else {
            grad[i] = scale * delta * (diff > 0.0f ? 1.0f : -1.0f);
        }
    }
    
    return grad;
}

}
}
}
}
