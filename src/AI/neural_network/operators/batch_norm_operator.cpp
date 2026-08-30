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

    // ── 布局识别 ──
    // 3D [C,H,W]：conv 单样本输出（NCHW，无 batch 维），通道在 dim0
    // 其余（如 2D [N,C] / 4D [N,C,H,W]）：通道在 dim1
    const bool is3d = (input.ndim() == 3);
    const size_t C = is3d ? input.dim(0) : input.dim(1);
    if (C != num_features_) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "BatchNormOperator::forward: 通道数不匹配 (C=" + std::to_string(C)
            + ", num_features=" + std::to_string(num_features_)
            + ", ndim=" + std::to_string(input.ndim())
            + ", shape=[" + std::to_string(input.dim(0))
            + "," + std::to_string(input.dim(1))
            + "," + (input.ndim() > 2 ? std::to_string(input.dim(2)) : "?") + "])");
    }

    const size_t N = is3d ? 1 : input.dim(0);       // batch 数（3D 视作 1）
    const size_t spatial = input.size() / (N * C);  // 每通道空间元素数
    const size_t per_chan = input.size() / C;       // 每通道统计元素总数 = N*spatial

    // 通道归属：3D → c = idx/spatial；NCHW → c = (idx/spatial)%C
    auto channel_of = [&](size_t idx) -> size_t {
        return is3d ? (idx / spatial) : ((idx / spatial) % C);
    };

    const float* x = input.data();
    cached_xhat_ = Tensor(input.shape());    // 保存归一化结果，供反向使用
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
        for (size_t idx = 0; idx < input.size(); ++idx) {
            batch_mean[channel_of(idx)] += x[idx];
        }
        for (size_t c = 0; c < C; ++c) batch_mean[c] /= static_cast<float>(per_chan);
        for (size_t idx = 0; idx < input.size(); ++idx) {
            size_t c = channel_of(idx);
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
    Tensor out(input.shape());
    float* y = out.data();
    for (size_t c = 0; c < C; ++c) {
        float inv_std = 1.0f / std::sqrt((*use_var)[c] + eps_);
        cached_inv_std_[c] = inv_std;
        float mc = (*use_mean)[c];
        float gc = gamma[c], bc = beta[c];
        for (size_t idx = 0; idx < input.size(); ++idx) {
            if (channel_of(idx) != c) continue;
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

    return mylib::result<Tensor>::success(std::move(out));
}

mylib::result<Tensor> BatchNormOperator::backward(const Tensor& grad_output) {
    if (grad_output.shape() != cached_xhat_.shape()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "BatchNormOperator::backward: 梯度形状不匹配");
    }
    const bool is3d = (grad_output.ndim() == 3);
    const size_t C = num_features_;
    const size_t N = is3d ? 1 : grad_output.dim(0);
    const size_t spatial = grad_output.size() / (N * C);
    auto channel_of = [&](size_t idx) -> size_t {
        return is3d ? (idx / spatial) : ((idx / spatial) % C);
    };

    const float* g = grad_output.data();
    const float* xhat = cached_xhat_.data();
    const float* gamma = gamma_.value().data();

    const size_t per_chan = grad_output.size() / C;  // N * spatial
    const float inv_per_chan = 1.0f / static_cast<float>(per_chan);

    core::aligned_vector<float> dgamma(C, 0.0f);
    core::aligned_vector<float> dbeta(C, 0.0f);
    Tensor dx(grad_output.shape());

    // 每通道统计（累加，不除以 batch 数）
    for (size_t idx = 0; idx < grad_output.size(); ++idx) {
        size_t c = channel_of(idx);
        dbeta[c] += g[idx];
        dgamma[c] += g[idx] * xhat[idx];
    }

    for (size_t c = 0; c < C; ++c) {
        float inv_std = cached_inv_std_[c];
        float gc = gamma[c];
        float sum_g = dbeta[c] * inv_per_chan;   // (1/N·spatial) * Σg
        float sum_gx = dgamma[c] * inv_per_chan;  // (1/N·spatial) * Σ(g·x̂)
        for (size_t idx = 0; idx < grad_output.size(); ++idx) {
            if (channel_of(idx) != c) continue;
            dx.data()[idx] = gc * inv_std *
                (g[idx] - sum_g - xhat[idx] * sum_gx);
        }
    }

    // 累积到参数梯度（纯累积，不除以 batch 数）
    gamma_.add_grad_inplace(dgamma);
    beta_.add_grad_inplace(dbeta);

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