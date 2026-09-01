// conv_bn_silu_operator.cpp - Conv+BN+SiLU 融合算子实现
// 实现 ConvBnSiLUOperator 的 setup 与推理融合前向转发、以及融合单 pass 数学
//
// 实现要点：
// - setup：从原 conv config 读取结构参数，构建 conv/bn/silu 三个子算子
// - forward：训练态委托 CompositeOperator::forward（子链），推理态走 fuse_forward
// - fuse_forward：对卷积输出 z 做 BN+SiLU 单 pass——
//     u = gamma[c] * ((z - running_mean[c]) * inv_std[c]) + beta[c]
//     y = u * sigmoid(u)
//   免去独立 BN 全量归一化与独立 SiLU 全量扫描，中间不落独立 BN 张量
// - backward：继承 CompositeOperator 逆序子链（训练态 forward 已让子缓存就位）

#include "AI/neural_network/operators/conv_bn_silu_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/core/aligned_allocator.h"
#include "AI/neural_network/registry/operator_registry.h"

#include <any>
#include <cmath>
#include <map>
#include <string>

namespace AI::neural_network::operators {

namespace {

// 从配置读取整数结构参数（支持 int / double / float），缺失返回默认值
// 与 conv2d/batch_norm 的读取约定保持一致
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

// SiLU：y = x * sigmoid(x)
inline float silu(float x) {
    float sig = 1.0f / (1.0f + std::exp(-x));
    return x * sig;
}

} // namespace

mylib::result<void> ConvBnSiLUOperator::setup(const OperatorConfig& config) {
    size_t in = get_uint_param(config, "in_channels", 0);
    size_t out = get_uint_param(config, "out_channels", 0);
    size_t kernel = get_uint_param(config, "kernel_size", 0);
    if (in == 0 || out == 0 || kernel == 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "ConvBnSiLUOperator::setup: 缺少有效的 in_channels/out_channels/kernel_size");
    }

    // conv 子算子：复用原 conv 配置（含 stride/padding 等结构参数）
    OperatorConfig conv_cfg;
    conv_cfg.type = "conv2d";
    conv_cfg.params = config.params;

    // bn 子算子：特征数 = 卷积输出通道
    OperatorConfig bn_cfg;
    bn_cfg.type = "batch_norm";
    bn_cfg.params["num_features"] = static_cast<int>(out);

    // silu 子算子：无参数
    OperatorConfig silu_cfg;
    silu_cfg.type = "silu";

    auto conv_sub = create_sub("conv2d", conv_cfg);
    if (!conv_sub.ok()) return mylib::result<void>::failure(conv_sub.error(), conv_sub.message());
    auto bn_sub = create_sub("batch_norm", bn_cfg);
    if (!bn_sub.ok()) return mylib::result<void>::failure(bn_sub.error(), bn_sub.message());
    auto silu_sub = create_sub("silu", silu_cfg);
    if (!silu_sub.ok()) return mylib::result<void>::failure(silu_sub.error(), silu_sub.message());

    conv_sub_ = conv_sub.value();
    bn_sub_ = bn_sub.value();
    silu_sub_ = silu_sub.value();

    add_sub_operator(conv_sub_);
    add_sub_operator(bn_sub_);
    add_sub_operator(silu_sub_);

    return mylib::result<void>::success();
}

std::string ConvBnSiLUOperator::type() const { return "conv_bn_silu"; }

mylib::result<Tensor> ConvBnSiLUOperator::forward(const Tensor& input) {
    if (!conv_sub_ || !bn_sub_ || !silu_sub_) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "ConvBnSiLUOperator::forward: 算子未 setup");
    }

    // ── 训练态处理 ──
    // 训练态 BN 需动态 batch 统计并更新 running，且反向要梯度一致：
    // 走标准子链 conv→bn→silu（CompositeOperator::forward），子算子缓存自然就位，
    // 继承的默认 backward（逆序子链）即可正确委托。这是方案文档认可的"训练分步"边界。
    bool training = true;
    if (auto* bn = dynamic_cast<BatchNormOperator*>(bn_sub_.get())) {
        training = bn->training();
    }
    if (training) {
        return CompositeOperator::forward(input);
    }

    // ── 推理态：融合前向 ──
    auto zr = conv_sub_->forward(input);
    if (!zr.ok()) {
        return mylib::result<Tensor>::failure(zr.error(), zr.message());
    }
    return fuse_forward(zr.value());
}

// BN+SiLU 融合单 pass：对卷积输出逐像素 归一化+仿射+SiLU，无独立 BN/SiLU 中间张量
mylib::result<Tensor> ConvBnSiLUOperator::fuse_forward(const Tensor& conv_out) {
    if (conv_out.ndim() != 3 && conv_out.ndim() != 4) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "ConvBnSiLUOperator::fuse_forward: 卷积输出须为 4D [N,C,H,W] 或 3D [C,H,W]");
    }

    auto* bn = dynamic_cast<BatchNormOperator*>(bn_sub_.get());
    if (!bn) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "ConvBnSiLUOperator::fuse_forward: bn 子算子类型异常");
    }

    const bool was_3d = (conv_out.ndim() == 3);
    const Tensor z4 = was_3d ? conv_out.unsqueeze(0) : conv_out;

    const size_t N = z4.dim(0);
    const size_t C = z4.dim(1);
    const size_t H = z4.dim(2);
    const size_t W = z4.dim(3);
    const size_t spatial = H * W;

    // BN 可训练参数：parameters()[0]=gamma, [1]=beta
    if (bn->parameters().size() < 2) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "ConvBnSiLUOperator::fuse_forward: bn 参数缺失");
    }
    const float* gamma = bn->parameters()[0]->value().data();
    const float* beta = bn->parameters()[1]->value().data();
    const auto& mean = bn->running_mean();
    const auto& var = bn->running_var();
    const float eps = bn->eps();

    if (mean.size() != C || var.size() != C) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "ConvBnSiLUOperator::fuse_forward: bn 运行统计与通道数不一致");
    }

    const float* z = z4.data();
    Tensor out(z4.shape());
    float* y = out.data();

    // 每通道 inv_std 提前算好
    core::aligned_vector<float> inv_std(C);
    for (size_t c = 0; c < C; ++c) {
        inv_std[c] = 1.0f / std::sqrt(var[c] + eps);
    }

    for (size_t idx = 0; idx < z4.size(); ++idx) {
        size_t c = (idx / spatial) % C;
        float u = gamma[c] * ((z[idx] - mean[c]) * inv_std[c]) + beta[c];
        y[idx] = silu(u);
    }

    if (was_3d) {
        return mylib::result<Tensor>::success(out.squeeze(0));
    }
    return mylib::result<Tensor>::success(std::move(out));
}

} // namespace AI::neural_network::operators