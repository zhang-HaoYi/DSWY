// optimizer.cpp - 神经网络优化器实现（SGD / Adam / AdamW）
//
// 更新顺序：梯度裁剪（L2 范数 + NaN/inf 置零）-> 权重衰减 -> 按算法更新
// 全程 mylib::result，不抛异常

#include "AI/neural_network/training/optimizer.h"

#include <algorithm>
#include <cmath>

namespace AI::neural_network {
namespace training {

Optimizer::Optimizer(OptimizerConfig cfg)
    : config_(cfg),
      learning_rate_(cfg.learning_rate) {
    // 状态表按需惰性初始化
}

// 注册可训练参数：累加语义（可多次调用，既有登记不被清空）
// 说明：DAGTrainer/Trainer 按算子循环调用本接口（每个算子一次），若此处 reset 注册表，
//       循环结束后只剩拓扑序末位算子的参数 ⇒ 其余层参数永不更新（P0 缺陷）。
//       需要重置时另行构造新的 Optimizer 实例（当前无调用方需要 reset）。
mylib::result<void> Optimizer::add_parameters(const std::vector<Parameter*>& params) {
    for (auto* p : params) {
        if (p == nullptr) {
            return mylib::result<void>::failure(mylib::error_code::null_pointer, "Optimizer::add_parameters 收到空参数指针");
        }
        params_.push_back(p);
    }
    return mylib::result<void>::success();
}

float Optimizer::compute_clip_scale_() {
    // 1. NaN/inf 防御：将含非有限元素的参数梯度整体置零
    for (auto* p : params_) {
        core::aligned_vector<float>& g = p->grad();
        bool bad = false;
        for (float x : g) {
            if (!std::isfinite(x)) { bad = true; break; }
        }
        if (bad) g.assign(g.size(), 0.0f);
    }

    // 2. 计算全局梯度 L2 范数
    double sum_sq = 0.0;
    for (auto* p : params_) {
        for (float x : p->grad()) {
            sum_sq += static_cast<double>(x) * static_cast<double>(x);
        }
    }
    const float max_norm = config_.max_grad_norm;
    if (max_norm <= 0.0f) return 1.0f;  // 未开启裁剪
    const float global_norm = static_cast<float>(std::sqrt(sum_sq));
    if (global_norm > max_norm && global_norm > 0.0f) {
        return max_norm / global_norm;  // 缩放系数，使全局范数降至阈值
    }
    return 1.0f;
}

void Optimizer::ensure_state_(ParamState& st, size_t n) {
    if (st.m.size() != n) st.m.assign(n, 0.0f);
    if (st.v.size() != n) st.v.assign(n, 0.0f);
    if (st.velocity.size() != n) st.velocity.assign(n, 0.0f);
}

mylib::result<void> Optimizer::step() {
    if (params_.empty()) return mylib::result<void>::success();

    const float scale = compute_clip_scale_();   // 梯度裁剪缩放
    const float lr = learning_rate_;
    const float wd = config_.weight_decay;
    const bool decoupled = config_.decoupled_weight_decay;

    for (auto* p : params_) {
        const core::aligned_vector<float>& g = p->grad();
        core::aligned_vector<float>& param = p->value().values();
        const size_t n = param.size();
        if (n == 0) continue;

        ParamState& st = state_[p];
        ensure_state_(st, n);

        // 若梯度长度与参数不一致（尚未累积），按零梯度处理
        const size_t gn = std::min(g.size(), n);
        auto grad_at = [&](size_t i) -> float {
            return i < gn ? g[i] : 0.0f;
        };

        core::aligned_vector<float> delta(n, 0.0f);

        if (config_.kind == OptimizerKind::SGD) {
            if (config_.momentum > 0.0f && config_.momentum < 1.0f) {
                // 带动量的 SGD：velocity = momentum*v + grad；param -= lr*v
                for (size_t i = 0; i < n; ++i) {
                    float ge = grad_at(i) * scale;
                    if (wd > 0.0f && !decoupled) ge += wd * param[i];  // L2 风格梯度加 wd*param
                    st.velocity[i] = config_.momentum * st.velocity[i] + ge;
                    delta[i] = lr * st.velocity[i];
                }
            } else {
                // 无动量的朴素 SGD：param -= lr*grad
                for (size_t i = 0; i < n; ++i) {
                    float ge = grad_at(i) * scale;
                    if (wd > 0.0f && !decoupled) ge += wd * param[i];  // L2 风格梯度加 wd*param
                    delta[i] = lr * ge;
                }
            }
        } else {
            // Adam / AdamW：偏差校正的一阶、二阶矩更新
            const float b1 = config_.beta1;
            const float b2 = config_.beta2;
            const float eps = config_.eps;
            st.t++;
            const float b1_t = std::pow(b1, static_cast<float>(st.t));
            const float b2_t = std::pow(b2, static_cast<float>(st.t));
            const float corr1 = 1.0f - b1_t;
            const float corr2 = 1.0f - b2_t;
            for (size_t i = 0; i < n; ++i) {
                float ge = grad_at(i) * scale;
                if (wd > 0.0f && !decoupled) ge += wd * param[i];  // L2 风格梯度加 wd*param
                st.m[i] = b1 * st.m[i] + (1.0f - b1) * ge;
                st.v[i] = b2 * st.v[i] + (1.0f - b2) * ge * ge;
                const float m_hat = st.m[i] / corr1;
                const float v_hat = st.v[i] / corr2;
                delta[i] = lr * m_hat / (std::sqrt(v_hat) + eps);
            }
        }

        // decoupled 权重衰减（AdamW 风格）：param -= lr*wd*param
        if (wd > 0.0f && decoupled) {
            for (size_t i = 0; i < n; ++i) {
                delta[i] += lr * wd * param[i];
            }
        }

        p->dec_inplace(delta);  // param -= delta
    }

    return mylib::result<void>::success();
}

void Optimizer::zero_grad() {
    for (auto* p : params_) {
        // 保留长度置零（与 Parameter::zero_grad 语义一致，避免越界）
        p->grad().assign(p->value().values().size(), 0.0f);
    }
}

} // namespace training
} // namespace AI::neural_network