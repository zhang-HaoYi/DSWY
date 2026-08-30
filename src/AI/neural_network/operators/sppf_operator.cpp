// sppf_operator.cpp - SPPF 复合算子实现
// 实现 SPPFOperator 的 setup、forward 和注册
//
// 实现要点：
// - setup: 从 params 读取 in_channels, out_channels, kernel_size，构建子算子链
// - forward: override CompositeOperator 的默认 forward，处理分支逻辑和 batch 维度
//   - 逐样本处理（Conv2d/MaxPool 仅支持3D [C,H,W]）
//   - cv1 → x0; mp1(x0)→x1; mp2(x1)→x2; mp3(x2)→x3
//   - cat([x0,x1,x2,x3]) → cv2 → output
// - 静态注册 "sppf" 类型到 OperatorRegistry
// - 全程 mylib::result，不抛异常

#include "AI/neural_network/operators/sppf_operator.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/operators/pooling_operator.h"
#include "AI/neural_network/registry/operator_registry.h"

#include <any>
#include <cstring>
#include <string>

namespace AI::neural_network::operators {

// ==============================================================================
// 辅助：从 OperatorConfig 读取整数参数
// ==============================================================================

namespace {

size_t get_int_param(const OperatorConfig& config, const std::string& key, size_t default_val) {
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

} // anonymous namespace

// ==============================================================================
// setup：构建子算子链
// ==============================================================================

mylib::result<void> SPPFOperator::setup(const OperatorConfig& config) {
    in_channels_ = static_cast<int>(get_int_param(config, "in_channels", 0));
    out_channels_ = static_cast<int>(get_int_param(config, "out_channels", 0));
    kernel_size_ = static_cast<int>(get_int_param(config, "kernel_size", 5));

    if (in_channels_ <= 0 || out_channels_ <= 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "SPPFOperator::setup: in_channels 和 out_channels 必须为正数");
    }
    if (kernel_size_ <= 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "SPPFOperator::setup: kernel_size 必须为正数");
    }

    // ── cv1: Conv2d(in_channels → out_channels, 1×1) + BN + SiLU ──
    OperatorConfig conv1_cfg;
    conv1_cfg.params["in_channels"] = in_channels_;
    conv1_cfg.params["out_channels"] = out_channels_;
    conv1_cfg.params["kernel_size"] = 1;
    conv1_cfg.params["stride"] = 1;
    conv1_cfg.params["padding"] = 0;
    auto r = create_sub("conv2d", conv1_cfg);
    if (!r.ok()) {
        return mylib::result<void>::failure(
            r.error(), "SPPFOperator::setup: 创建 cv1 conv 失败: " + r.error_string());
    }
    cv1_conv_ = r.value();

    OperatorConfig bn1_cfg;
    bn1_cfg.params["out_channels"] = out_channels_;
    r = create_sub("batch_norm", bn1_cfg);
    if (!r.ok()) {
        return mylib::result<void>::failure(
            r.error(), "SPPFOperator::setup: 创建 cv1 bn 失败: " + r.error_string());
    }
    cv1_bn_ = r.value();

    OperatorConfig silu1_cfg;
    r = create_sub("silu", silu1_cfg);
    if (!r.ok()) {
        return mylib::result<void>::failure(
            r.error(), "SPPFOperator::setup: 创建 cv1 silu 失败: " + r.error_string());
    }
    cv1_silu_ = r.value();

    // ── mp1, mp2, mp3: MaxPool2d(kernel_size, stride=1, padding=kernel_size/2) ──
    auto mp = std::make_shared<MaxPoolOperator>(static_cast<size_t>(kernel_size_), 1, static_cast<size_t>(kernel_size_ / 2));
    add_sub_operator(mp);
    mp1_ = mp;

    mp = std::make_shared<MaxPoolOperator>(static_cast<size_t>(kernel_size_), 1, static_cast<size_t>(kernel_size_ / 2));
    add_sub_operator(mp);
    mp2_ = mp;

    mp = std::make_shared<MaxPoolOperator>(static_cast<size_t>(kernel_size_), 1, static_cast<size_t>(kernel_size_ / 2));
    add_sub_operator(mp);
    mp3_ = mp;

    // ── cv2: Conv2d(out_channels×4 → out_channels, 1×1) + BN + SiLU ──
    OperatorConfig conv2_cfg;
    conv2_cfg.params["in_channels"] = out_channels_ * 4;
    conv2_cfg.params["out_channels"] = out_channels_;
    conv2_cfg.params["kernel_size"] = 1;
    conv2_cfg.params["stride"] = 1;
    conv2_cfg.params["padding"] = 0;
    r = create_sub("conv2d", conv2_cfg);
    if (!r.ok()) {
        return mylib::result<void>::failure(
            r.error(), "SPPFOperator::setup: 创建 cv2 conv 失败: " + r.error_string());
    }
    cv2_conv_ = r.value();

    OperatorConfig bn2_cfg;
    bn2_cfg.params["out_channels"] = out_channels_;
    r = create_sub("batch_norm", bn2_cfg);
    if (!r.ok()) {
        return mylib::result<void>::failure(
            r.error(), "SPPFOperator::setup: 创建 cv2 bn 失败: " + r.error_string());
    }
    cv2_bn_ = r.value();

    OperatorConfig silu2_cfg;
    r = create_sub("silu", silu2_cfg);
    if (!r.ok()) {
        return mylib::result<void>::failure(
            r.error(), "SPPFOperator::setup: 创建 cv2 silu 失败: " + r.error_string());
    }
    cv2_silu_ = r.value();

    return mylib::result<void>::success();
}

// ==============================================================================
// type
// ==============================================================================

std::string SPPFOperator::type() const { return "sppf"; }

// ==============================================================================
// forward：逐样本处理，分支拓扑
// ==============================================================================

mylib::result<Tensor> SPPFOperator::forward(const Tensor& input) {
    // 输入须为4D [N, C, H, W]
    if (input.ndim() != 4) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "SPPFOperator::forward: 输入须为 4D [N, C, H, W]");
    }

    size_t N = input.dim(0);
    size_t C = input.dim(1);
    size_t H = input.dim(2);
    size_t W = input.dim(3);
    size_t oc = static_cast<size_t>(out_channels_);
    size_t spatial = H * W;
    size_t sample_in_size = C * spatial;
    size_t sample_out_size = oc * spatial;

    const float* in_data = input.data();
    Tensor output({N, oc, H, W});
    float* out_data = output.data();

    for (size_t n = 0; n < N; ++n) {
        // ── 提取第 n 个样本 [C, H, W] ──
        Tensor sample({C, H, W});
        std::memcpy(sample.data(), in_data + n * sample_in_size,
                    sample_in_size * sizeof(float));

        // ── cv1: Conv2d → BN → SiLU ──
        auto r = cv1_conv_->forward(sample);
        if (!r.ok()) {
            return mylib::result<Tensor>::failure(
                r.error(), "SPPFOperator::forward: cv1 conv 失败: " + r.error_string());
        }
        r = cv1_bn_->forward(r.value());
        if (!r.ok()) {
            return mylib::result<Tensor>::failure(
                r.error(), "SPPFOperator::forward: cv1 bn 失败: " + r.error_string());
        }
        r = cv1_silu_->forward(r.value());
        if (!r.ok()) {
            return mylib::result<Tensor>::failure(
                r.error(), "SPPFOperator::forward: cv1 silu 失败: " + r.error_string());
        }
        Tensor x0 = std::move(r.value());  // [out_channels, H, W]

        // 缓存第一个样本的中间结果供 backward 使用
        if (n == 0) cached_x0_ = x0;

        // ── mp1: MaxPool(x0) → x1 ──
        r = mp1_->forward(x0);
        if (!r.ok()) {
            return mylib::result<Tensor>::failure(
                r.error(), "SPPFOperator::forward: mp1 失败: " + r.error_string());
        }
        Tensor x1 = std::move(r.value());
        if (n == 0) cached_x1_ = x1;

        // ── mp2: MaxPool(x1) → x2 ──
        r = mp2_->forward(x1);
        if (!r.ok()) {
            return mylib::result<Tensor>::failure(
                r.error(), "SPPFOperator::forward: mp2 失败: " + r.error_string());
        }
        Tensor x2 = std::move(r.value());
        if (n == 0) cached_x2_ = x2;

        // ── mp3: MaxPool(x2) → x3 ──
        r = mp3_->forward(x2);
        if (!r.ok()) {
            return mylib::result<Tensor>::failure(
                r.error(), "SPPFOperator::forward: mp3 失败: " + r.error_string());
        }
        Tensor x3 = std::move(r.value());
        if (n == 0) cached_x3_ = x3;

        // ── cat([x0, x1, x2, x3]) 沿通道维 ──
        Tensor cat({oc * 4, H, W});
        float* cat_data = cat.data();
        std::memcpy(cat_data, x0.data(), sample_out_size * sizeof(float));
        std::memcpy(cat_data + sample_out_size, x1.data(), sample_out_size * sizeof(float));
        std::memcpy(cat_data + 2 * sample_out_size, x2.data(), sample_out_size * sizeof(float));
        std::memcpy(cat_data + 3 * sample_out_size, x3.data(), sample_out_size * sizeof(float));

        // ── cv2: Conv2d → BN → SiLU ──
        r = cv2_conv_->forward(cat);
        if (!r.ok()) {
            return mylib::result<Tensor>::failure(
                r.error(), "SPPFOperator::forward: cv2 conv 失败: " + r.error_string());
        }
        r = cv2_bn_->forward(r.value());
        if (!r.ok()) {
            return mylib::result<Tensor>::failure(
                r.error(), "SPPFOperator::forward: cv2 bn 失败: " + r.error_string());
        }
        r = cv2_silu_->forward(r.value());
        if (!r.ok()) {
            return mylib::result<Tensor>::failure(
                r.error(), "SPPFOperator::forward: cv2 silu 失败: " + r.error_string());
        }

        // ── 写入输出的第 n 个样本 ──
        std::memcpy(out_data + n * sample_out_size, r.value().data(),
                    sample_out_size * sizeof(float));
    }

    return mylib::result<Tensor>::success(std::move(output));
}

// ==============================================================================
// backward: SPPF 反向传播（4路分支梯度正确实现）
// ==============================================================================

mylib::result<Tensor> SPPFOperator::backward(const Tensor& grad_output) {
    if (cached_x0_.size() == 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::not_initialized,
            "SPPFOperator::backward: 未执行前向或缓存失效");
    }

    const size_t oc = static_cast<size_t>(out_channels_);
    const size_t H = cached_x0_.dim(1);
    const size_t W = cached_x0_.dim(2);
    const size_t sample_out_size = oc * H * W;

    // 1. cv2 backward: grad_output [out_channels, H, W] → grad_cat [4*out_channels, H, W]
    Tensor g = grad_output;
    // cv2 = conv → bn → silu
    auto r = cv2_silu_->backward(g);
    if (!r.ok()) return mylib::result<Tensor>::failure(r.error(), "SPPF backward: cv2 silu");
    g = std::move(r.value());
    r = cv2_bn_->backward(g);
    if (!r.ok()) return mylib::result<Tensor>::failure(r.error(), "SPPF backward: cv2 bn");
    g = std::move(r.value());
    r = cv2_conv_->backward(g);
    if (!r.ok()) return mylib::result<Tensor>::failure(r.error(), "SPPF backward: cv2 conv");
    g = std::move(r.value());
    // g = grad_cat [4*out_channels, H, W]

    // 2. 拆分 grad_cat 为 4 路: grad_x0, grad_x1, grad_x2, grad_x3
    const float* gc = g.data();
    core::aligned_vector<float> gx0_data(gc, gc + sample_out_size);
    core::aligned_vector<float> gx1_data(gc + sample_out_size, gc + 2 * sample_out_size);
    core::aligned_vector<float> gx2_data(gc + 2 * sample_out_size, gc + 3 * sample_out_size);
    core::aligned_vector<float> gx3_data(gc + 3 * sample_out_size, gc + 4 * sample_out_size);

    Tensor grad_x0({oc, H, W}, std::move(gx0_data));
    Tensor grad_x1({oc, H, W}, std::move(gx1_data));
    Tensor grad_x2({oc, H, W}, std::move(gx2_data));
    Tensor grad_x3({oc, H, W}, std::move(gx3_data));

    // 3. mp3 backward: grad_x3 → grad_x2 增量
    r = mp3_->backward(grad_x3);
    if (!r.ok()) return mylib::result<Tensor>::failure(r.error(), "SPPF backward: mp3");
    auto add2 = grad_x2.add(r.value());
    if (add2.ok()) grad_x2 = std::move(add2.value());

    // 4. mp2 backward: grad_x2 → grad_x1 增量
    r = mp2_->backward(grad_x2);
    if (!r.ok()) return mylib::result<Tensor>::failure(r.error(), "SPPF backward: mp2");
    auto add1 = grad_x1.add(r.value());
    if (add1.ok()) grad_x1 = std::move(add1.value());

    // 5. mp1 backward: grad_x1 → grad_x0 增量
    r = mp1_->backward(grad_x1);
    if (!r.ok()) return mylib::result<Tensor>::failure(r.error(), "SPPF backward: mp1");
    auto add0 = grad_x0.add(r.value());
    if (add0.ok()) grad_x0 = std::move(add0.value());

    // 6. cv1 backward: grad_x0 → grad_input
    r = cv1_silu_->backward(grad_x0);
    if (!r.ok()) return mylib::result<Tensor>::failure(r.error(), "SPPF backward: cv1 silu");
    g = std::move(r.value());
    r = cv1_bn_->backward(g);
    if (!r.ok()) return mylib::result<Tensor>::failure(r.error(), "SPPF backward: cv1 bn");
    g = std::move(r.value());
    r = cv1_conv_->backward(g);
    if (!r.ok()) return mylib::result<Tensor>::failure(r.error(), "SPPF backward: cv1 conv");

    return r;
}

// ==============================================================================
// 静态注册
// ==============================================================================

namespace {
struct SPPFRelay {
    SPPFRelay() {
        registry::OperatorRegistry::register_operator("sppf",
            []() -> std::unique_ptr<OperatorBase> {
                return std::make_unique<SPPFOperator>();
            });
    }
};
static SPPFRelay sppf_relay;
}

} // namespace AI::neural_network::operators
