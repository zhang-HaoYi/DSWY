// loss_operators.cpp - 内置损失函数实现
// 实现 MSE 与 CrossEntropy 两个损失函数并注册到 LossRegistry
//
// 功能：
// - MseLoss：均方误差，compute 返回 mean((pred-target)^2)，gradient 返回 2*(pred-target)/N
// - CrossEntropyLoss：多分类交叉熵（配合 softmax 使用，pred 为各类 logits）
//
// 全程 mylib::result，不抛异常

#include "AI/neural_network/registry/loss_operators.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/registry/loss_registry.h"

#include <cmath>
#include <algorithm>
#include <vector>

namespace AI::neural_network::operators {

// ─────────────── MSE 均方误差 ───────────────
mylib::result<float> MseLoss::compute(const Tensor& pred, const Tensor& target) {
    const size_t n = pred.size();
    const size_t tn = target.size();
    if (n == 0 || tn != n) {
        return mylib::result<float>::failure(
            mylib::error_code::invalid_argument,
            "MseLoss::compute: pred 与 target 尺寸不一致");
    }
    const float* p = pred.data();
    const float* t = target.data();
    double acc = 0.0;
    for (size_t i = 0; i < n; ++i) {
        double d = static_cast<double>(p[i]) - static_cast<double>(t[i]);
        acc += d * d;
    }
    return mylib::result<float>::success(static_cast<float>(acc / static_cast<double>(n)));
}

mylib::result<Tensor> MseLoss::gradient(const Tensor& pred, const Tensor& target) {
    const size_t n = pred.size();
    if (target.size() != n) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "MseLoss::gradient: pred 与 target 尺寸不一致");
    }
    std::vector<float> g((n > 0) ? n : 0, 0.0f);
    if (n > 0) {
        const float* p = pred.data();
        const float* t = target.data();
        const float inv_n = 1.0f / static_cast<float>(n);
        for (size_t i = 0; i < n; ++i) {
            g[i] = 2.0f * (p[i] - t[i]) * inv_n;
        }
    }
    return mylib::result<Tensor>::success(Tensor(pred.shape(), g));
}

mylib::result<std::string> MseLoss::serialize_config() const {
    return mylib::result<std::string>::success(R"({"type":"mse"})");
}

// ─────────────── CrossEntropy 交叉熵（配合 softmax）───────────────
mylib::result<float> CrossEntropyLoss::compute(const Tensor& pred, const Tensor& target) {
    // pred: [N] logits 或 [1, C]；target: [N] 或标量类别索引
    const size_t n = pred.size();
    if (n == 0) {
        return mylib::result<float>::failure(
            mylib::error_code::invalid_argument,
            "CrossEntropyLoss::compute: 空输入");
    }
    // 数值稳定 softmax
    const float* p = pred.data();
    float maxv = p[0];
    for (size_t i = 1; i < n; ++i) maxv = std::fmax(maxv, p[i]);
    double sum_exp = 0.0;
    for (size_t i = 0; i < n; ++i) sum_exp += std::exp(static_cast<double>(p[i]) - maxv);
    // 目标类别
    long label = static_cast<long>(target.size() > 0 ? target.data()[0] : 0.0f);
    label = std::clamp<long>(label, 0, static_cast<long>(n) - 1);
    double log_softmax = (p[label] - maxv) - std::log(sum_exp);
    return mylib::result<float>::success(static_cast<float>(-log_softmax));
}

mylib::result<Tensor> CrossEntropyLoss::gradient(const Tensor& pred, const Tensor& target) {
    const size_t n = pred.size();
    if (n == 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "CrossEntropyLoss::gradient: 空输入");
    }
    const float* p = pred.data();
    float maxv = p[0];
    for (size_t i = 1; i < n; ++i) maxv = std::fmax(maxv, p[i]);
    double sum_exp = 0.0;
    for (size_t i = 0; i < n; ++i) sum_exp += std::exp(static_cast<double>(p[i]) - maxv);
    long label = static_cast<long>(target.size() > 0 ? target.data()[0] : 0.0f);
    label = std::clamp<long>(label, 0, static_cast<long>(n) - 1);
    // dL/dp = softmax(p) - onehot(label)
    std::vector<float> g(n, 0.0f);
    for (size_t i = 0; i < n; ++i) {
        float soft = static_cast<float>(std::exp(static_cast<double>(p[i]) - maxv) / sum_exp);
        g[i] = soft - (i == static_cast<size_t>(label) ? 1.0f : 0.0f);
    }
    return mylib::result<Tensor>::success(Tensor(pred.shape(), g));
}

mylib::result<std::string> CrossEntropyLoss::serialize_config() const {
    return mylib::result<std::string>::success(R"({"type":"cross_entropy"})");
}

// ─────────────── 静态注册 ───────────────
struct LossRegistrar {
    LossRegistrar() {
        registry::LossRegistry::register_loss("mse",
            []() { return std::make_unique<MseLoss>(); });
        registry::LossRegistry::register_loss("cross_entropy",
            []() { return std::make_unique<CrossEntropyLoss>(); });
    }
};

static LossRegistrar loss_registrar;

} // namespace AI::neural_network::operators