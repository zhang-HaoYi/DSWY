// sppf_operator.cpp - SPPF 复合算子实现
// 实现 SPPFOperator 的 setup、forward 和注册
//
// 实现要点：
// - setup: 从 params 读取 in_channels, out_channels, kernel_size，构建子算子链
// - forward: override CompositeOperator 的默认 forward，处理分支逻辑和 batch 维度
//   - 统一 4D [N,C,H,W] 整批处理（Conv2d/BN/SiLU/MaxPool 原生支持 4D）
//   - cv1 → x0; mp1(x0)→x1; mp2(x1)→x2; mp3(x2)→x3
//   - cat([x0,x1,x2,x3]) 沿通道维 → cv2 → output
// - backward: 接收并回传 4D 梯度，经 cv2 → 拆分4路 → 逆序 maxpool → cv1
// - 静态注册 "sppf" 类型到 OperatorRegistry
// - 全程 mylib::result，不抛异常

#include "AI/neural_network/operators/sppf_operator.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/operators/pooling_operator.h"
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/compute/compute_context.h"

#include <any>
#include <cmath>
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

// 沿通道维（dim 1）提取 4D [N,C,H,W] 的第 [c0, c0+len_c) 通道 → [N, len_c, H, W]
Tensor slice_4d_channels(const Tensor& t, size_t c0, size_t len_c) {
    const size_t N = t.dim(0);
    const size_t C = t.dim(1);
    const size_t spatial = t.dim(2) * t.dim(3);
    Tensor out({N, len_c, t.dim(2), t.dim(3)});
    for (size_t n = 0; n < N; ++n) {
        std::copy(t.data() + (n * C + c0) * spatial,
                  t.data() + (n * C + c0 + len_c) * spatial,
                  out.data() + n * len_c * spatial);
    }
    return out;
}

// 沿通道维（dim 1）拼接多个 4D [N,Ci,H,W] → [N, ΣCi, H, W]
Tensor cat_4d_channels(const std::vector<Tensor>& ts) {
    const size_t N = ts[0].dim(0);
    const size_t H = ts[0].dim(2);
    const size_t W = ts[0].dim(3);
    const size_t spatial = H * W;
    size_t total_c = 0;
    for (auto& t : ts) total_c += t.dim(1);
    Tensor out({N, total_c, H, W});
    for (size_t n = 0; n < N; ++n) {
        size_t offset = 0;
        for (auto& t : ts) {
            const size_t ci = t.dim(1);
            std::copy(t.data() + n * ci * spatial,
                      t.data() + (n + 1) * ci * spatial,
                      out.data() + (n * total_c + offset) * spatial);
            offset += ci;
        }
    }
    return out;
}

// 梯度 NaN/inf 防护：将 NaN/inf 元素原地置 0
void sanitize_grad(Tensor& g) {
    float* d = g.data();
    for (size_t i = 0; i < g.size(); ++i) {
        if (!std::isfinite(d[i])) d[i] = 0.0f;
    }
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
    add_sub_operator(r.value());

    OperatorConfig bn1_cfg;
    bn1_cfg.params["out_channels"] = out_channels_;
    r = create_sub("batch_norm", bn1_cfg);
    if (!r.ok()) {
        return mylib::result<void>::failure(
            r.error(), "SPPFOperator::setup: 创建 cv1 bn 失败: " + r.error_string());
    }
    cv1_bn_ = r.value();
    add_sub_operator(r.value());

    OperatorConfig silu1_cfg;
    r = create_sub("silu", silu1_cfg);
    if (!r.ok()) {
        return mylib::result<void>::failure(
            r.error(), "SPPFOperator::setup: 创建 cv1 silu 失败: " + r.error_string());
    }
    cv1_silu_ = r.value();
    add_sub_operator(r.value());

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
    add_sub_operator(r.value());

    OperatorConfig bn2_cfg;
    bn2_cfg.params["out_channels"] = out_channels_;
    r = create_sub("batch_norm", bn2_cfg);
    if (!r.ok()) {
        return mylib::result<void>::failure(
            r.error(), "SPPFOperator::setup: 创建 cv2 bn 失败: " + r.error_string());
    }
    cv2_bn_ = r.value();
    add_sub_operator(r.value());

    OperatorConfig silu2_cfg;
    r = create_sub("silu", silu2_cfg);
    if (!r.ok()) {
        return mylib::result<void>::failure(
            r.error(), "SPPFOperator::setup: 创建 cv2 silu 失败: " + r.error_string());
    }
    cv2_silu_ = r.value();
    add_sub_operator(r.value());

    return mylib::result<void>::success();
}

// ==============================================================================
// type
// ==============================================================================

std::string SPPFOperator::type() const { return "sppf"; }

// ==============================================================================
// forward：统一 4D [N,C,H,W] 整批处理，分支拓扑
// ==============================================================================

mylib::result<Tensor> SPPFOperator::forward(const Tensor& input) {
    // 输入须为4D [N, C, H, W]
    if (input.ndim() != 4) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "SPPFOperator::forward: 输入须为 4D [N, C, H, W]");
    }

    // ── cv1: Conv2d → BN → SiLU（整批 4D） → x0 [N, oc, H, W] ──
    auto r = cv1_conv_->forward(input);
    if (!r.ok()) return mylib::result<Tensor>::failure(r.error(),
        "SPPFOperator::forward: cv1 conv 失败: " + r.error_string());
    r = cv1_bn_->forward(r.value());
    if (!r.ok()) return mylib::result<Tensor>::failure(r.error(),
        "SPPFOperator::forward: cv1 bn 失败: " + r.error_string());
    r = cv1_silu_->forward(r.value());
    if (!r.ok()) return mylib::result<Tensor>::failure(r.error(),
        "SPPFOperator::forward: cv1 silu 失败: " + r.error_string());
    Tensor x0 = std::move(r.value());

    // ── 缓存 x0 供 backward 判定前向已完成 ──
    cached_x0_ = x0;

    // ── mp1: MaxPool(x0) → x1 ──
    r = mp1_->forward(x0);
    if (!r.ok()) return mylib::result<Tensor>::failure(r.error(),
        "SPPFOperator::forward: mp1 失败: " + r.error_string());
    Tensor x1 = std::move(r.value());
    cached_x1_ = x1;

    // ── mp2: MaxPool(x1) → x2 ──
    r = mp2_->forward(x1);
    if (!r.ok()) return mylib::result<Tensor>::failure(r.error(),
        "SPPFOperator::forward: mp2 失败: " + r.error_string());
    Tensor x2 = std::move(r.value());
    cached_x2_ = x2;

    // ── mp3: MaxPool(x2) → x3 ──
    r = mp3_->forward(x2);
    if (!r.ok()) return mylib::result<Tensor>::failure(r.error(),
        "SPPFOperator::forward: mp3 失败: " + r.error_string());
    Tensor x3 = std::move(r.value());
    cached_x3_ = x3;

    // ── cat([x0, x1, x2, x3]) 沿通道维 → [N, 4*oc, H, W] ──
    Tensor cat = cat_4d_channels({x0, x1, x2, x3});

    // ── cv2: Conv2d → BN → SiLU（整批 4D）→ [N, oc, H, W] ──
    r = cv2_conv_->forward(cat);
    if (!r.ok()) return mylib::result<Tensor>::failure(r.error(),
        "SPPFOperator::forward: cv2 conv 失败: " + r.error_string());
    r = cv2_bn_->forward(r.value());
    if (!r.ok()) return mylib::result<Tensor>::failure(r.error(),
        "SPPFOperator::forward: cv2 bn 失败: " + r.error_string());
    r = cv2_silu_->forward(r.value());
    if (!r.ok()) return mylib::result<Tensor>::failure(r.error(),
        "SPPFOperator::forward: cv2 silu 失败: " + r.error_string());

    return r;
}

// ==============================================================================
// backward: SPPF 反向传播（统一 4D 梯度，4路分支梯度正确实现）
// ==============================================================================

mylib::result<Tensor> SPPFOperator::backward(const Tensor& grad_output) {
    if (cached_x0_.size() == 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::not_initialized,
            "SPPFOperator::backward: 未执行前向或缓存失效");
    }

    const size_t oc = static_cast<size_t>(out_channels_);

    // 1. cv2 逆序 backward: grad_output 4D → grad_cat [N, 4*oc, H, W]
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
    // g = grad_cat [N, 4*oc, H, W]

    // 2. 拆分 grad_cat 为 4 路（沿通道维）: grad_x0, grad_x1, grad_x2, grad_x3
    Tensor grad_x0 = slice_4d_channels(g, 0, oc);
    Tensor grad_x1 = slice_4d_channels(g, oc, oc);
    Tensor grad_x2 = slice_4d_channels(g, 2 * oc, oc);
    Tensor grad_x3 = slice_4d_channels(g, 3 * oc, oc);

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

    // 6. cv1 逆序 backward: grad_x0 → grad_input (4D)
    r = cv1_silu_->backward(grad_x0);
    if (!r.ok()) return mylib::result<Tensor>::failure(r.error(), "SPPF backward: cv1 silu");
    g = std::move(r.value());
    r = cv1_bn_->backward(g);
    if (!r.ok()) return mylib::result<Tensor>::failure(r.error(), "SPPF backward: cv1 bn");
    g = std::move(r.value());
    r = cv1_conv_->backward(g);
    if (!r.ok()) return mylib::result<Tensor>::failure(r.error(), "SPPF backward: cv1 conv");

    // 7. 梯度 NaN/inf 防护
    sanitize_grad(r.value());
    return r;
}

// ==============================================================================
// GPU 快路径：子链 forward_device 委托（分支驻留，零冗余传输）
// ==============================================================================

mylib::result<gpu::ComputeOutput> SPPFOperator::forward_device(
    const gpu::ComputeInput& in) {
    auto& ctx = compute::compute_context::instance();
    const bool want_gpu = (compute_device() == compute::compute_device::RHI)
        && ctx.available();
    if (!want_gpu || in_channels_ == 0) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::unavailable, "SPPF GPU 路径不可用");
    }

    // 设备一致性 + 最少传输：将目标设备下发给子算子（后层自管理传输）
    auto push_device = [this](OperatorBase* sub) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub)) {
            gop->set_compute_device(compute_device());
        }
    };
    for (auto& sub : subs_) push_device(sub.get());

    // ── cv1: conv → bn → silu → x0（GPU 驻留）──
    auto r0 = cv1_conv_->forward_device(in);
    if (!r0.ok()) return mylib::result<gpu::ComputeOutput>::failure(r0.error(),
        "SPPF GPU: cv1 conv 失败: " + r0.message());
    auto r1 = cv1_bn_->forward_device(gpu::ComputeInput::from_gpu(r0.value().gpu, r0.value().layout));
    if (!r1.ok()) return mylib::result<gpu::ComputeOutput>::failure(r1.error(),
        "SPPF GPU: cv1 bn 失败: " + r1.message());
    auto x0 = cv1_silu_->forward_device(gpu::ComputeInput::from_gpu(r1.value().gpu, r1.value().layout));
    if (!x0.ok()) return mylib::result<gpu::ComputeOutput>::failure(x0.error(),
        "SPPF GPU: cv1 silu 失败: " + x0.message());
    gpu_x0_ = x0.value();

    // ── mp1→x1, mp2→x2, mp3→x3（GPU 驻留，链式共享）──
    auto x1 = mp1_->forward_device(gpu::ComputeInput::from_gpu(gpu_x0_.gpu, gpu_x0_.layout));
    if (!x1.ok()) return mylib::result<gpu::ComputeOutput>::failure(x1.error(),
        "SPPF GPU: mp1 失败: " + x1.message());
    gpu_x1_ = x1.value();
    auto x2 = mp2_->forward_device(gpu::ComputeInput::from_gpu(gpu_x1_.gpu, gpu_x1_.layout));
    if (!x2.ok()) return mylib::result<gpu::ComputeOutput>::failure(x2.error(),
        "SPPF GPU: mp2 失败: " + x2.message());
    gpu_x2_ = x2.value();
    auto x3 = mp3_->forward_device(gpu::ComputeInput::from_gpu(gpu_x2_.gpu, gpu_x2_.layout));
    if (!x3.ok()) return mylib::result<gpu::ComputeOutput>::failure(x3.error(),
        "SPPF GPU: mp3 失败: " + x3.message());
    gpu_x3_ = x3.value();

    // ── cat([x0, x1, x2, x3]) 沿通道维（GPU shader 路径，零下载）──
    ConcatOperator concat(1);  // dim=1：通道维拼接
    std::vector<gpu::ComputeInput> cat_inputs = {
        gpu::ComputeInput::from_gpu(gpu_x0_.gpu, gpu_x0_.layout),
        gpu::ComputeInput::from_gpu(gpu_x1_.gpu, gpu_x1_.layout),
        gpu::ComputeInput::from_gpu(gpu_x2_.gpu, gpu_x2_.layout),
        gpu::ComputeInput::from_gpu(gpu_x3_.gpu, gpu_x3_.layout),
    };
    auto cat = concat.forward_multi_device(cat_inputs);
    if (!cat.ok()) return mylib::result<gpu::ComputeOutput>::failure(cat.error(),
        "SPPF GPU: concat 失败: " + cat.message());

    // ── cv2: conv → bn → silu（GPU 驻留）──
    auto r2 = cv2_conv_->forward_device(gpu::ComputeInput::from_gpu(cat.value().gpu, cat.value().layout));
    if (!r2.ok()) return mylib::result<gpu::ComputeOutput>::failure(r2.error(),
        "SPPF GPU: cv2 conv 失败: " + r2.message());
    auto r3 = cv2_bn_->forward_device(gpu::ComputeInput::from_gpu(r2.value().gpu, r2.value().layout));
    if (!r3.ok()) return mylib::result<gpu::ComputeOutput>::failure(r3.error(),
        "SPPF GPU: cv2 bn 失败: " + r3.message());
    auto out = cv2_silu_->forward_device(gpu::ComputeInput::from_gpu(r3.value().gpu, r3.value().layout));
    if (!out.ok()) return mylib::result<gpu::ComputeOutput>::failure(out.error(),
        "SPPF GPU: cv2 silu 失败: " + out.message());

    gpu_forward_valid_ = true;
    return out;
}

// ==============================================================================
// 回退 CPU backward 前惰性取回：下载驻留 x0..x3 + 遍历子算子重建 CPU 反向缓存
// ==============================================================================

bool SPPFOperator::sync_cpu_backward_cache_from_gpu() {
    // CPU 反向缓存已就绪（CPU 前向）→ 无需取回
    if (cached_x0_.size() > 0) return true;
    if (!gpu_forward_valid_ || !gpu_x0_.has_gpu() || !gpu_x1_.has_gpu() ||
        !gpu_x2_.has_gpu() || !gpu_x3_.has_gpu()) {
        return false;
    }
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) return false;

    // 下载分支缓冲，重建本层 backward 缓存（仅回退时这一次下载）
    auto download = [&ctx](const gpu::ComputeOutput& co, Tensor& out) -> bool {
        gpu::GpuTensor copy = co.gpu.share_buffer();
        if (!copy.has_shape() || copy.shape().empty()) return false;
        if (!ctx.download_from_gpu(copy)) return false;
        out = Tensor(copy.shape());
        std::copy(copy.host_data().begin(), copy.host_data().end(), out.data());
        return true;
    };
    if (!download(gpu_x0_, cached_x0_) || !download(gpu_x1_, cached_x1_) ||
        !download(gpu_x2_, cached_x2_) || !download(gpu_x3_, cached_x3_)) {
        return false;
    }

    // 子算子 CPU 反向缓存重建：各子算子从自身 GPU 输入缓存惰性下载
    // （conv 重建 cached_input_/cached_col_，bn 重建 xhat/统计，silu 重建 sigmoid，
    //   maxpool 重建输入镜像）
    for (auto& sub : subs_) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            if (!gop->sync_cpu_backward_cache_from_gpu()) return false;
        }
    }
    return true;
}

} // namespace AI::neural_network::operators
