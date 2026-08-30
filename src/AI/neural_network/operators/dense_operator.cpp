// dense_operator.cpp - 全连接算子实现
// 实现 DenseOperator 的前向传播、反向传播和注册
//
// 实现要点（有状态可训练）：
// - weight 形状 [out_features, in_features]，bias 形状 [out_features]
// - 前向：y[b,j] = sum_k input[b,k] * W[j,k] + bias[j]
//   输入为 [batch, in_features]；若为 1D 则视作单样本 [1, in_features]
// - 反向：dw[j,k] = sum_b grad[b,j]*input[b,k]；db[j] = sum_b grad[b,j]
//         dx[b,k] = sum_j grad[b,j]*W[j,k]
// - init_params 用 He 初始化（std = sqrt(2/in_features)），bias 归零
// - 梯度纯累积写入 Parameter，不除 batch，不抛异常

#include "AI/neural_network/operators/dense_operator.h"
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

DenseOperator::DenseOperator() = default;

DenseOperator::DenseOperator(size_t in_features, size_t out_features) {
    allocate_params(in_features, out_features);
}

void DenseOperator::allocate_params(size_t in_features, size_t out_features) {
    in_features_ = in_features;
    out_features_ = out_features;
    // 分配权重 [out, in] 与偏置 [out]，默认填零
    weight_ = Parameter(Tensor({out_features, in_features}));
    bias_ = Parameter(Tensor({out_features}));
    // 组装参数指针列表
    parameters_.clear();
    parameters_.push_back(&weight_);
    parameters_.push_back(&bias_);
}

mylib::result<void> DenseOperator::setup(const OperatorConfig& config) {
    size_t in = get_uint_param(config, "in_features", 0);
    size_t out = get_uint_param(config, "out_features", 0);
    if (in == 0 || out == 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "DenseOperator::setup: 缺少有效的 in_features/out_features");
    }
    allocate_params(in, out);
    return mylib::result<void>::success();
}

mylib::result<Tensor> DenseOperator::forward(const Tensor& input) {
    // 结构未配置时直接失败
    if (in_features_ == 0 || out_features_ == 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "DenseOperator::forward: 算子未配置 in_features/out_features");
    }

    // 解析输入形状：1D 视作单样本
    size_t batch = 1;
    size_t features = 0;
    if (input.ndim() == 1) {
        features = input.dim(0);
    } else if (input.ndim() == 2) {
        batch = input.dim(0);
        features = input.dim(1);
    } else {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "DenseOperator::forward: 输入维度须为 1D 或 2D");
    }

    if (features != in_features_) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "DenseOperator::forward: 输入特征数不匹配");
    }

    // 缓存输入（统一扩展为 [batch, in] 形状）
    if (input.ndim() == 1) {
        cached_input_ = Tensor({batch, features}, input.values());
    } else {
        cached_input_ = input;
    }

    const float* W = weight_.value().data();
    const float* b = bias_.value().data();
    const float* x = cached_input_.data();

    // 输出 [batch, out]
    Tensor out({batch, out_features_});
    float* y = out.data();
    for (size_t j = 0; j < out_features_; ++j) {
        float bias_val = b[j];
        for (size_t bi = 0; bi < batch; ++bi) {
            float acc = bias_val;
            for (size_t k = 0; k < in_features_; ++k) {
                acc += x[bi * in_features_ + k] * W[j * in_features_ + k];
            }
            y[bi * out_features_ + j] = acc;
        }
    }

    return mylib::result<Tensor>::success(std::move(out));
}

mylib::result<Tensor> DenseOperator::backward(const Tensor& grad_output) {
    // 提取缓存输入形状
    size_t batch = cached_input_.ndim() == 2 ? cached_input_.dim(0) : 1;

    // 校验梯度形状
    if (grad_output.ndim() != 2 ||
        grad_output.dim(0) != batch ||
        grad_output.dim(1) != out_features_) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "DenseOperator::backward: 梯度形状不匹配");
    }

    const float* x = cached_input_.data();
    const float* g = grad_output.data();
    const float* W = weight_.value().data();

    // 计算 dw（[out, in]）与 dx（[batch, in]）
    core::aligned_vector<float> dw(out_features_ * in_features_, 0.0f);
    core::aligned_vector<float> db(out_features_, 0.0f);
    Tensor dx({batch, in_features_});
    float* pdx = dx.data();
    std::fill(pdx, pdx + dx.size(), 0.0f);

    for (size_t bi = 0; bi < batch; ++bi) {
        for (size_t j = 0; j < out_features_; ++j) {
            float gj = g[bi * out_features_ + j];
            db[j] += gj;
            for (size_t k = 0; k < in_features_; ++k) {
                dw[j * in_features_ + k] += gj * x[bi * in_features_ + k];
                pdx[bi * in_features_ + k] += gj * W[j * in_features_ + k];
            }
        }
    }

    // 累积到参数梯度（纯累积，不除 batch）
    weight_.add_grad_inplace(dw);
    bias_.add_grad_inplace(db);

    return mylib::result<Tensor>::success(std::move(dx));
}

const std::vector<Parameter*>& DenseOperator::parameters() {
    return parameters_;
}

std::string DenseOperator::type() const { return "dense"; }

mylib::result<void> DenseOperator::init_params(std::mt19937& rng) {
    if (in_features_ == 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "DenseOperator::init_params: 算子未配置");
    }
    // He 初始化（对 ReLU）：std = sqrt(2 / fan_in)
    float std_val = std::sqrt(2.0f / static_cast<float>(in_features_));
    std::normal_distribution<float> dist(0.0f, std_val);
    auto& wval = weight_.value().values();
    for (auto& v : wval) {
        v = dist(rng);
    }
    // bias 归零
    auto& bval = bias_.value().values();
    std::fill(bval.begin(), bval.end(), 0.0f);
    return mylib::result<void>::success();
}

mylib::result<std::string> DenseOperator::serialize() const {
    return mylib::result<std::string>::success("{}");
}

mylib::result<void> DenseOperator::deserialize(const std::string& /*data*/) {
    return mylib::result<void>::success();
}

// ------------------------------------------------------------------------------
// 静态注册算子
// ------------------------------------------------------------------------------
struct DenseRegistrar {
    DenseRegistrar() {
        registry::OperatorRegistry::register_operator("dense",
            []() { return std::make_unique<DenseOperator>(); });
    }
};

static DenseRegistrar dense_registrar;

} // namespace AI::neural_network::operators