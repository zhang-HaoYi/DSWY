// batch_norm_operator.cpp - 批归一化算子实现
// 实现 BatchNormOperator 的前向/反向与注册
//
// 实现要点：
// - 输入按通道维（dim 1，C）归一化，形状 [N, C, ...]（含空间维）
// - 训练态：计算每通道 batch 均值/方差 -> 归一化 -> 仿射；更新 running 统计
// - 推理态：用 running_mean/running_var 归一化
// - 反向：dbeta = sum g；dgamma = sum g*xhat；
//         dx = gamma*inv_std*(g - sum(g) - xhat*sum(g*xhat))
//         （纪律：梯度不除以 batch 数，与 GPU 经验一致，纯累积）
// - init_params：gamma=1, beta=0，running_mean=0, running_var=1

#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/registry/operator_registry.h"

#include <cmath>
#include <any>
#include <random>

namespace AI::neural_network::operators {

namespace {

// 从配置读取整数结构参数（支持 int / double），缺失返回默认值
size_t get_uint_param(const OperatorConfig& config, const std::string& key, size_t default_val) {
    auto it = config.params.find(key);
    if (it == config.params.end()) {
        return default_val;
    }
    try {
        if (auto p = std::any_cast<int>(&it->second)) {
            return static_cast<size_t>(*p);
        }
        if (auto p = std::any_cast<double>(&it->second)) {
            return static_cast<size_t>(*p);
        }
        if (auto p = std::any_cast<float>(&it->second)) {
            return static_cast<size_t>(*p);
        }
    } catch (...) {}
    return default_val;
}

} // namespace

BatchNormOperator::BatchNormOperator() = default;

BatchNormOperator::BatchNormOperator(size_t num_features) {
    allocate_params(num_features);
}

void BatchNormOperator::allocate_params(size_t num_features) {
    num_features_ = num_features;
    // 分配 gamma/beta 参数，初始化为单位仿射（gamma=1, beta=0）
    gamma_ = Parameter(Tensor({num_features}));
    beta_ = Parameter(Tensor({num_features}));
    auto& gv = gamma_.value().values();
    std::fill(gv.begin(), gv.end(), 1.0f);
    auto& bv = beta_.value().values();
    std::fill(bv.begin(), bv.end(), 0.0f);

    // running 统计初始为 identity：mean=0, var=1
    running_mean_.assign(num_features, 0.0f);
    running_var_.assign(num_features, 1.0f);

    // 组装参数指针列表
    parameters_.clear();
    parameters_.push_back(&gamma_);
    parameters_.push_back(&beta_);
}

mylib::result<void> BatchNormOperator::setup(const OperatorConfig& config) {
    // 支持多种结构参数 key
    size_t nf = get_uint_param(config, "num_features", 0);
    if (nf == 0) nf = get_uint_param(config, "channels", 0);
    if (nf == 0) nf = get_uint_param(config, "out_channels", 0);
    if (nf == 0) nf = get_uint_param(config, "features", 0);
    if (nf == 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "BatchNormOperator::setup: 缺少有效的特征数");
    }
    allocate_params(nf);
    return mylib::result<void>::success();
}

mylib::result<Tensor> BatchNormOperator::forward(const Tensor& input) {
    // 结构未配置时失败
    if (num_features_ == 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "BatchNormOperator::forward: 算子未配置特征数");
    }
    // 输入至少 2D（[N, C]）
    if (input.ndim() < 2) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "BatchNormOperator::forward: 输入须至少 2D [N,C,...]");
    }

    // ── 统一为 4D [N,C,H,W] 处理 ──
    // 3D [C,H,W] → 视作 N=1，包装为 [1,C,H,W]
    const bool was_3d = (input.ndim() == 3);
    Tensor x_4d = was_3d ? input.unsqueeze(0) : input;

    const size_t N = x_4d.dim(0);
    const size_t C = x_4d.dim(1);
    const size_t H = x_4d.dim(2);
    const size_t W = x_4d.dim(3);

    if (C != num_features_) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "BatchNormOperator::forward: 通道数不匹配 (C=" + std::to_string(C)
            + ", num_features=" + std::to_string(num_features_)
            + ", ndim=" + std::to_string(input.ndim()) + ")");
    }

    const size_t spatial = H * W;            // 每通道空间元素数
    const size_t per_chan = N * spatial;     // 每通道统计元素总数

    const float* x = x_4d.data();
    cached_xhat_ = Tensor(x_4d.shape());    // 保存归一化结果，供反向使用
    cached_inv_std_.resize(C);

    const float* gamma = gamma_.value().data();
    const float* beta = beta_.value().data();
    float* xhat = cached_xhat_.data();

    // 确定使用的归一化统计（均值/方差）
    core::aligned_vector<float> batch_mean(C, 0.0f), batch_var(C, 0.0f);
    const core::aligned_vector<float>* use_mean = nullptr;
    const core::aligned_vector<float>* use_var = nullptr;

    if (training_) {
        // 计算每通道 batch 均值/方差（有偏）
        // 4D [N,C,H,W]: 通道 c 的数据在 (n, c, h, w) → flat_idx = ((n*C + c)*H + h)*W + w
        // 每通道的 flat_idx 满足：(idx / spatial) % C == c
        for (size_t idx = 0; idx < x_4d.size(); ++idx) {
            size_t c = (idx / spatial) % C;
            batch_mean[c] += x[idx];
        }
        for (size_t c = 0; c < C; ++c) batch_mean[c] /= static_cast<float>(per_chan);
        for (size_t idx = 0; idx < x_4d.size(); ++idx) {
            size_t c = (idx / spatial) % C;
            float d = x[idx] - batch_mean[c];
            batch_var[c] += d * d;
        }
        for (size_t c = 0; c < C; ++c) batch_var[c] /= static_cast<float>(per_chan);
        use_mean = &batch_mean;
        use_var = &batch_var;
    } else {
        use_mean = &running_mean_;
        use_var = &running_var_;
    }

    // 归一化 + 仿射变换：out = gamma * ((x - mean)/sqrt(var+eps)) + beta
    Tensor out(x_4d.shape());
    float* y = out.data();
    for (size_t c = 0; c < C; ++c) {
        float inv_std = 1.0f / std::sqrt((*use_var)[c] + eps_);
        cached_inv_std_[c] = inv_std;
        float mc = (*use_mean)[c];
        float gc = gamma[c], bc = beta[c];
        for (size_t idx = 0; idx < x_4d.size(); ++idx) {
            if ((idx / spatial) % C != c) continue;
            float xh = (x[idx] - mc) * inv_std;
            xhat[idx] = xh;
            y[idx] = gc * xh + bc;
        }
    }

    // 训练态更新 running 统计（滑动平均）
    if (training_) {
        for (size_t c = 0; c < C; ++c) {
            running_mean_[c] = (1.0f - momentum_) * running_mean_[c] + momentum_ * batch_mean[c];
            running_var_[c] = (1.0f - momentum_) * running_var_[c] + momentum_ * batch_var[c];
        }
    }

    // 如果输入是 3D，输出也 squeeze 回 3D
    if (was_3d) {
        return mylib::result<Tensor>::success(out.squeeze(0));
    }
    return mylib::result<Tensor>::success(std::move(out));
}

mylib::result<Tensor> BatchNormOperator::backward(const Tensor& grad_output) {
    if (grad_output.shape() != cached_xhat_.shape()) {
        // 3D backward 兼容：将 3D 梯度 unsqueeze 为 4D 匹配 cached_xhat_
        if (grad_output.ndim() == 3 && cached_xhat_.ndim() == 4) {
            // 通过下面的 unsqueeze 逻辑处理
        } else {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "BatchNormOperator::backward: 梯度形状不匹配");
        }
    }

    // ── 统一为 4D 处理 ──
    const bool was_3d = (grad_output.ndim() == 3);
    Tensor g_4d = was_3d ? grad_output.unsqueeze(0) : grad_output;

    const size_t C = num_features_;
    const size_t N = g_4d.dim(0);
    const size_t H = g_4d.dim(2);
    const size_t W = g_4d.dim(3);
    const size_t spatial = H * W;

    const float* g = g_4d.data();
    const float* xhat = cached_xhat_.data();
    const float* gamma = gamma_.value().data();

    const size_t per_chan = N * spatial;
    const float inv_per_chan = 1.0f / static_cast<float>(per_chan);

    core::aligned_vector<float> dgamma(C, 0.0f);
    core::aligned_vector<float> dbeta(C, 0.0f);
    Tensor dx(g_4d.shape());

    // 每通道统计（累加，不除以 batch 数）
    for (size_t idx = 0; idx < g_4d.size(); ++idx) {
        size_t c = (idx / spatial) % C;
        dbeta[c] += g[idx];
        dgamma[c] += g[idx] * xhat[idx];
    }

    for (size_t c = 0; c < C; ++c) {
        float inv_std = cached_inv_std_[c];
        float gc = gamma[c];
        float sum_g = dbeta[c] * inv_per_chan;   // (1/N·spatial) * Σg
        float sum_gx = dgamma[c] * inv_per_chan;  // (1/N·spatial) * Σ(g·x̂)
        for (size_t idx = 0; idx < g_4d.size(); ++idx) {
            if ((idx / spatial) % C != c) continue;
            dx.data()[idx] = gc * inv_std *
                (g[idx] - sum_g - xhat[idx] * sum_gx);
        }
    }

    // 累积到参数梯度（纯累积，不除以 batch 数）
    gamma_.add_grad_inplace(dgamma);
    beta_.add_grad_inplace(dbeta);

    if (was_3d) {
        return mylib::result<Tensor>::success(dx.squeeze(0));
    }
    return mylib::result<Tensor>::success(std::move(dx));
}

const std::vector<Parameter*>& BatchNormOperator::parameters() {
    return parameters_;
}

std::string BatchNormOperator::type() const { return "batch_norm"; }

mylib::result<void> BatchNormOperator::init_params(std::mt19937& /*rng*/) {
    if (num_features_ == 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "BatchNormOperator::init_params: 算子未配置");
    }
    // gamma=1, beta=0
    auto& gv = gamma_.value().values();
    std::fill(gv.begin(), gv.end(), 1.0f);
    auto& bv = beta_.value().values();
    std::fill(bv.begin(), bv.end(), 0.0f);
    return mylib::result<void>::success();
}

mylib::result<std::string> BatchNormOperator::serialize() const {
    return mylib::result<std::string>::success("{}");
}

mylib::result<void> BatchNormOperator::deserialize(const std::string& /*data*/) {
    return mylib::result<void>::success();
}

// ------------------------------------------------------------------------------
// 静态注册算子
// ------------------------------------------------------------------------------
struct BatchNormRegistrar {
    BatchNormRegistrar() {
        registry::OperatorRegistry::register_operator("batch_norm",
            []() { return std::make_unique<BatchNormOperator>(); });
    }
};

static BatchNormRegistrar batch_norm_registrar;

} // namespace AI::neural_network::operators