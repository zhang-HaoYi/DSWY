// sppf_operator.cpp - SPPF 复合算子实现
// 实现 SPPFOperator 的 setup、forward 和注册
//
// 实现要点：
// - setup: 从 params 读取 in_channels, out_channels, mid_channels, kernel_size, cv1_act，
//   构建子算子链
//   - cv1: Conv2d(in→mid, 1×1) + BN [+ SiLU]（cv1_act=false ⇒ 真不建 SiLU）；
//     cv2: Conv2d(mid×4→out, 1×1) + BN + SiLU
//   - mid_channels 缺省 = out_channels（保持旧行为，位级兼容）
//   - cv1_act 缺省 true（与既有结构逐字节一致）；false 对应裸 Conv 导出形态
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
#include "AI/neural_network/operators/channel_slice_operator.h"
#include "AI/neural_network/operators/elementwise_add_operator.h"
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

// T3：cv1_act 读取（照 c2f_operator.cpp 的 get_bool_param 写法；缺省 true）。
bool get_bool_param(const OperatorConfig& config, const std::string& key, bool default_val) {
    auto it = config.params.find(key);
    if (it == config.params.end()) return default_val;
    try {
        if (auto p = std::any_cast<bool>(&it->second)) return *p;
        if (auto p = std::any_cast<int>(&it->second)) return (*p) != 0;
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
    // mid_channels 缺省 = out_channels（保持旧行为，位级兼容）
    mid_channels_ = static_cast<int>(get_int_param(config, "mid_channels",
                                                   static_cast<size_t>(out_channels_)));
    kernel_size_ = static_cast<int>(get_int_param(config, "kernel_size", 5));
    // T3：cv1 的激活由 IR params 的 cv1_act 决定（缺省 true = 既有结构）。
    cv1_act_ = get_bool_param(config, "cv1_act", true);

    if (in_channels_ <= 0 || out_channels_ <= 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "SPPFOperator::setup: in_channels 和 out_channels 必须为正数");
    }
    if (mid_channels_ <= 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "SPPFOperator::setup: mid_channels 必须为正数");
    }
    if (kernel_size_ <= 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "SPPFOperator::setup: kernel_size 必须为正数");
    }

    // ── cv1: Conv2d(in_channels → mid_channels, 1×1) + BN [+ SiLU] ──
    // cv1_act=false ⇒ 对应裸 Conv 形态（BN 已折进权重，前端补恒等 BN 四元组）：
    // **真不建 cv1 的 silu 子算子**（也不加入子算子链），其余结构不变。
    OperatorConfig conv1_cfg;
    conv1_cfg.params["in_channels"] = in_channels_;
    conv1_cfg.params["out_channels"] = mid_channels_;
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
    bn1_cfg.params["out_channels"] = mid_channels_;
    r = create_sub("batch_norm", bn1_cfg);
    if (!r.ok()) {
        return mylib::result<void>::failure(
            r.error(), "SPPFOperator::setup: 创建 cv1 bn 失败: " + r.error_string());
    }
    cv1_bn_ = r.value();
    add_sub_operator(r.value());

    if (cv1_act_) {
        OperatorConfig silu1_cfg;
        r = create_sub("silu", silu1_cfg);
        if (!r.ok()) {
            return mylib::result<void>::failure(
                r.error(), "SPPFOperator::setup: 创建 cv1 silu 失败: " + r.error_string());
        }
        cv1_silu_ = r.value();
        add_sub_operator(r.value());
    } else {
        // 裸 Conv 形态：cv1_silu_ 保持 nullptr，**不加入 subs_**（参数槽数不受影响：
        // SiLU 无参数；权重槽仍为每个 conv 6 槽：conv w/b + BN γ/β + running μ/σ²）。
        cv1_silu_.reset();
    }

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

    // ── cv2: Conv2d(mid_channels×4 → out_channels, 1×1) + BN + SiLU ──
    OperatorConfig conv2_cfg;
    conv2_cfg.params["in_channels"] = mid_channels_ * 4;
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

    // ── GPU 编排子算子：通道切片 + 逐元素加 ──
    {
        auto r = create_sub("_channel_slice", OperatorConfig{});
        if (!r.ok()) return mylib::result<void>::failure(r.error(),
            "SPPFOperator::setup: _channel_slice 创建失败: " + r.error_string());
        slice_op_ = std::dynamic_pointer_cast<ChannelSliceOperator>(r.value());
        if (!slice_op_) return mylib::result<void>::failure(
            mylib::error_code::internal_error, "SPPFOperator::setup: _channel_slice 类型转换失败");
    }
    {
        auto r = create_sub("_elementwise_add", OperatorConfig{});
        if (!r.ok()) return mylib::result<void>::failure(r.error(),
            "SPPFOperator::setup: _elementwise_add 创建失败: " + r.error_string());
        add_op_ = std::dynamic_pointer_cast<ElementwiseAddOperator>(r.value());
        if (!add_op_) return mylib::result<void>::failure(
            mylib::error_code::internal_error, "SPPFOperator::setup: _elementwise_add 类型转换失败");
    }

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

    // ── cv1: Conv2d → BN [→ SiLU]（整批 4D） → x0 [N, mid_channels, H, W] ──
    auto r = cv1_conv_->forward(input);
    if (!r.ok()) return mylib::result<Tensor>::failure(r.error(),
        "SPPFOperator::forward: cv1 conv 失败: " + r.error_string());
    r = cv1_bn_->forward(r.value());
    if (!r.ok()) return mylib::result<Tensor>::failure(r.error(),
        "SPPFOperator::forward: cv1 bn 失败: " + r.error_string());
    if (cv1_act_) {
        r = cv1_silu_->forward(r.value());
        if (!r.ok()) return mylib::result<Tensor>::failure(r.error(),
            "SPPFOperator::forward: cv1 silu 失败: " + r.error_string());
    }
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

    // ── cat([x0, x1, x2, x3]) 沿通道维 → [N, 4*mid_channels, H, W] ──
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

    // 拆分段宽用 mid_channels（grad_output 通道仍为 out_channels，入口不加新校验）
    const size_t mid = static_cast<size_t>(mid_channels_);

    // 1. cv2 逆序 backward: grad_output 4D → grad_cat [N, 4*mid, H, W]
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
    // g = grad_cat [N, 4*mid, H, W]

    // 2. 拆分 grad_cat 为 4 路（沿通道维，每路 mid 通道）: grad_x0, grad_x1, grad_x2, grad_x3
    Tensor grad_x0 = slice_4d_channels(g, 0, mid);
    Tensor grad_x1 = slice_4d_channels(g, mid, mid);
    Tensor grad_x2 = slice_4d_channels(g, 2 * mid, mid);
    Tensor grad_x3 = slice_4d_channels(g, 3 * mid, mid);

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
    // 前向 cv1 = conv → bn [→ silu] ⇒ 反向按同一结构逆序（cv1_act=false 时无 silu 段）。
    if (cv1_act_) {
        r = cv1_silu_->backward(grad_x0);
        if (!r.ok()) return mylib::result<Tensor>::failure(r.error(), "SPPF backward: cv1 silu");
        g = std::move(r.value());
    } else {
        g = std::move(grad_x0);
    }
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

// T-P1A Prologue：递归预热带参子算子（cv1/cv2 内的 Conv2d 等）。
void SPPFOperator::warm_prologue_params(LayoutKind layout) {
    for (auto& sub : sub_operators()) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            gop->warm_prologue_params(layout);
        }
    }
}

// T-P1B Epilogue：递归 flush 子算子 pending 参数梯度（批尾统一读回）
void SPPFOperator::flush_param_grads_to_parameters() {
    for (auto& sub : sub_operators()) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            gop->flush_param_grads_to_parameters();
        }
    }
}

// N3：递归收集 pending 指针（全网一次 multi 下载）
void SPPFOperator::collect_pending_param_grads(std::vector<gpu::GpuTensor*>& out) {
    for (auto& sub : sub_operators()) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            gop->collect_pending_param_grads(out);
        }
    }
}

// N3：递归完结
void SPPFOperator::finish_pending_param_grads(bool ok) {
    for (auto& sub : sub_operators()) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            gop->finish_pending_param_grads(ok);
        }
    }
}

// T-P1B：递归丢弃子算子 pending 参数梯度（GPU 反向失败回退 CPU 前调用）
void SPPFOperator::clear_pending_param_grads() {
    for (auto& sub : sub_operators()) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            gop->clear_pending_param_grads();
        }
    }
}

mylib::result<gpu::ComputeOutput> SPPFOperator::forward_device(
    const gpu::ComputeInput& in) {
    auto& ctx = compute::compute_context::instance();
    const bool want_gpu = (compute_device() == compute::compute_device::RHI)
        && ctx.available();
    if (!want_gpu || in_channels_ == 0) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::unavailable, "SPPF GPU 路径不可用");
    }

    // ── A4（P4）：每轮 GPU 前向入口**无条件**失效本层 CPU 反向缓存（「契约 C1」）──
    // 与 `C2fOperator::forward_device` 的同名处置逐字同型（见 c2f_operator.cpp 的
    // 「契约（C1）」段）：`cached_x0_..x3_` 只在 CPU forward 与 sync 末尾赋值、**从不清理**，
    // 而 `sync_cpu_backward_cache_from_gpu` 以 `if (cached_x0_.size() > 0) return true;` 早退
    // ⇒ 若不在入口清空，该早退就退化为**一次性闩锁**：第 2 个 batch 起 sync 变 no-op，
    // 而叶子算子（conv2d/silu）的 GPU 前向每轮都会主动清空自身 CPU 反向缓存
    //（`conv2d_operator.cpp` 的 GPU 成功分支 / `silu_operator.cpp:164-168`）⇒ 回退 CPU backward
    // 读到**空叶子缓存**（SiluOperator::backward 报「缺少前向缓存」）⇒ 整层反向失败。
    // 放进入口后，sync 的早退**只能命中两种情形**：① 本轮前向走的就是 CPU 路径
    //（此时 `forward(in.cpu)` 刚填好本层与叶子的 CPU 缓存，确实无需取回）；② 本轮 sync
    // 已成功重建过（重复调用幂等）。
    // ⚠️ ①的调用方语境（实测核对 `dag_trainer.cpp:706-722`）：sync 只在「GPU backward 失败 →
    // 回退精确 CPU backward」之前被调用，其唯一条件是 `use_gpu && op->supports_gpu()`
    //（**不**校验「本轮前向是否走的 GPU」）⇒ 本轮 `forward_device` 失败后回退 CPU `forward()`
    // 的节点同样会走到这里，正是①。
    // ⚠️ **行为迁移（有意）**：若本轮 GPU 前向在入口失效**之后**失败（如 mp1 失败），则缓存为空、
    // `gpu_forward_valid_` 为假 ⇒ sync 返回 false ⇒ `dag_trainer.cpp:712-719` 打印 `_war` 并
    // **跳过该算子整个反向**（响亮丢弃）。A4 之前该情形会拿到**上一轮**的缓存并静默用陈旧分支
    // 求导（静默错值）⇒ 方向正确，但属行为迁移，日志判读须区分「静默丢梯度」与「静默错值」。
    // `gpu_forward_valid_` 一并复位：否则失败的本轮会留着上轮的「有效」标记，
    // 让 sync 去下载**上一轮**的分支缓冲（陈旧梯度）。
    cached_x0_ = Tensor();
    cached_x1_ = Tensor();
    cached_x2_ = Tensor();
    cached_x3_ = Tensor();
    gpu_forward_valid_ = false;

    // 设备一致性 + 最少传输：将目标设备下发给子算子（后层自管理传输）。
    // slice_op_/add_op_ 不在 subs_（避免污染 parameters/sync），但反向累加会调
    // add_op_->forward_multi_device —— 漏下发则 compute_device()!=RHI ⇒ 静默走 CPU
    // 分支返回 CPU 结果（「梯度累加返回 CPU 结果」）。与 C2f 同款处置。
    auto push_device = [this](OperatorBase* sub) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub)) {
            gop->set_compute_device(compute_device());
        }
    };
    for (auto& sub : subs_) push_device(sub.get());
    push_device(slice_op_.get());
    push_device(add_op_.get());

    // ── cv1: conv → bn [→ silu] → x0（GPU 驻留）──
    auto r0 = cv1_conv_->forward_device(in);
    if (!r0.ok()) return mylib::result<gpu::ComputeOutput>::failure(r0.error(),
        "SPPF GPU: cv1 conv 失败: " + r0.message());
    auto r1 = cv1_bn_->forward_device(gpu::ComputeInput::from_gpu(r0.value().gpu, r0.value().layout));
    if (!r1.ok()) return mylib::result<gpu::ComputeOutput>::failure(r1.error(),
        "SPPF GPU: cv1 bn 失败: " + r1.message());
    if (cv1_act_) {
        auto x0 = cv1_silu_->forward_device(gpu::ComputeInput::from_gpu(r1.value().gpu, r1.value().layout));
        if (!x0.ok()) return mylib::result<gpu::ComputeOutput>::failure(x0.error(),
            "SPPF GPU: cv1 silu 失败: " + x0.message());
        gpu_x0_ = x0.value();
    } else {
        // cv1_act=false：cv1 的最后一个子算子是 BN ⇒ 直接驻留其输出（不调 silu）。
        gpu_x0_ = r1.value();
    }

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
// GPU 张量反向：cv2 逆序 → grad_cat 拆分 → 逆序 MaxPool backward + 梯度累加 → cv1 逆序
// ==============================================================================

mylib::result<gpu::GpuTensor> SPPFOperator::backward_gpu_tensor(
    const gpu::GpuTensor& grad_output) {
    auto& ctx = compute::compute_context::instance();
    // 前置条件：GPU 上下文 + 编排原语 + 本轮 GPU 前向驻留
    if (!ctx.available() || !slice_op_ || !add_op_ || !gpu_forward_valid_) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable,
            "SPPF GPU 反向不可用（缺 GPU 上下文 / 编排原语 / 本轮前向驻留）");
    }
    if (!grad_output.has_gpu_buffer() || grad_output.element_count() == 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument, "SPPF GPU 反向: grad_output 无有效 GPU 缓冲");
    }
    if (!grad_output.has_shape() || grad_output.shape().size() != 4) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "SPPF GPU 反向: 梯度缺少 4D shape（无法解析 B/OC/H/W）");
    }
    const size_t B = grad_output.shape()[0];
    const size_t H = grad_output.shape()[2];
    const size_t W = grad_output.shape()[3];
    const size_t HW = H * W;
    const size_t oc = static_cast<size_t>(out_channels_);
    const size_t mid = static_cast<size_t>(mid_channels_);
    if (grad_output.shape()[1] != oc) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "SPPF GPU 反向: 梯度通道数与 out_channels 不匹配");
    }
    if (B == 0 || HW == 0 || oc == 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument, "SPPF GPU 反向: 输入尺寸为 0");
    }

    // 1. cv2 逆序 backward → grad_cat [B, 4*mid, H, W]
    // 前向 cv2 = conv → bn → silu ⇒ 反向必须 silu → bn → conv（与 CPU `backward()` 同序）。
    // 旧码数组写 {silu,bn,conv} 却 k=2..0 倒走 ⇒ 实际 conv→bn→silu 误序，BN 收到 4*oc
    // 通道梯度触发「梯度形状与算子输出形状不匹配」。
    gpu::GpuTensor g = grad_output.share_buffer();
    {
        std::shared_ptr<OperatorBase> cv2_chain[] = {cv2_silu_, cv2_bn_, cv2_conv_};
        for (auto& sub : cv2_chain) {
            auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get());
            if (!gop) return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::unavailable, "SPPF GPU 反向: cv2 子算子不支持 GPU");
            auto r = gop->backward_gpu_tensor(g);
            if (!r.ok()) return mylib::result<gpu::GpuTensor>::failure(r.error(),
                "SPPF GPU 反向: cv2 backward 失败: " + r.message());
            if (!r.value().has_gpu_buffer()) return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::invalid_argument, "SPPF GPU 反向: cv2 返回非 GPU 张量");
            g = r.value().share_buffer();
        }
    }
    g.set_shape({B, 4 * mid, H, W});

    // 2. 拆分 grad_cat 为 4 份 [B, mid, H, W]
    std::vector<gpu::GpuTensor> grad_x(4);
    for (size_t i = 0; i < 4; ++i) {
        // P2：grad_x 存储随 c2f/sppf 入口梯度 g（与 copy_into_gpu 的 src/dst 守卫同轴）
        if (!ctx.allocate_gpu_tensor(grad_x[i], B * mid * HW, LayoutKind::image,
                                     g.dtype())) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error, ctx.last_error());
        }
        grad_x[i].set_shape({B, mid, H, W});
        auto w = slice_op_->copy_into_gpu(g, grad_x[i], /*src_off=*/i * mid, /*dst_off=*/0,
                                          /*count=*/mid, /*batch=*/B, /*hw=*/HW);
        if (!w.ok()) return mylib::result<gpu::GpuTensor>::failure(w.error(),
            "SPPF GPU 反向: grad 拆分第 " + std::to_string(i) + " 段失败: " + w.message());
    }

    // 3. 逆序 MaxPool backward + 梯度累加
    //    mp3(grad_x3) → add grad_x2; mp2(grad_x2) → add grad_x1; mp1(grad_x1) → add grad_x0
    struct MpGrad { std::shared_ptr<OperatorBase> mp; size_t idx; };
    MpGrad mp_chain[] = {{mp3_, 3}, {mp2_, 2}, {mp1_, 1}};
    for (auto& mg : mp_chain) {
        auto* gop = dynamic_cast<gpu::GpuOperator*>(mg.mp.get());
        if (!gop) return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "SPPF GPU 反向: MaxPool 子算子不支持 GPU");
        auto r = gop->backward_gpu_tensor(grad_x[mg.idx]);
        if (!r.ok()) return mylib::result<gpu::GpuTensor>::failure(r.error(),
            "SPPF GPU 反向: MaxPool backward 失败: " + r.message());
        if (!r.value().has_gpu_buffer()) return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument, "SPPF GPU 反向: MaxPool 返回非 GPU 张量");
        // 累加到上游梯度
        size_t target = mg.idx - 1;
        std::vector<gpu::ComputeInput> add_in = {
            gpu::ComputeInput::from_gpu(grad_x[target], LayoutKind::image),
            gpu::ComputeInput::from_gpu(r.value(), LayoutKind::image)
        };
        auto add_r = add_op_->forward_multi_device(add_in);
        if (!add_r.ok()) return mylib::result<gpu::GpuTensor>::failure(add_r.error(),
            "SPPF GPU 反向: 梯度累加失败: " + add_r.message());
        if (!add_r.value().has_gpu()) return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument, "SPPF GPU 反向: 梯度累加返回 CPU 结果");
        grad_x[target] = add_r.value().gpu.share_buffer();
        grad_x[target].set_shape({B, mid, H, W});
    }

    // 4. cv1 逆序 backward → grad_input [B, in_channels, H, W]
    // 同 cv2：前向 cv1 = conv → bn [→ silu] ⇒ 反向按同一结构逆序；
    // cv1_act=false 时链上**没有** silu 段（cv1_silu_ 为 nullptr，不得入链）。
    gpu::GpuTensor gc = grad_x[0].share_buffer();
    {
        std::vector<std::shared_ptr<OperatorBase>> cv1_chain;
        if (cv1_act_ && cv1_silu_) cv1_chain.push_back(cv1_silu_);
        cv1_chain.push_back(cv1_bn_);
        cv1_chain.push_back(cv1_conv_);
        for (auto& sub : cv1_chain) {
            auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get());
            if (!gop) return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::unavailable, "SPPF GPU 反向: cv1 子算子不支持 GPU");
            auto r = gop->backward_gpu_tensor(gc);
            if (!r.ok()) return mylib::result<gpu::GpuTensor>::failure(r.error(),
                "SPPF GPU 反向: cv1 backward 失败: " + r.message());
            if (!r.value().has_gpu_buffer()) return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::invalid_argument, "SPPF GPU 反向: cv1 返回非 GPU 张量");
            gc = r.value().share_buffer();
        }
    }
    // 形状守卫
    if (gc.element_count() != B * static_cast<size_t>(in_channels_) * HW) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument, "SPPF GPU 反向: grad_input 元素数不匹配");
    }
    gc.set_shape({B, static_cast<size_t>(in_channels_), H, W});
    return mylib::result<gpu::GpuTensor>::success(std::move(gc));
}

// ==============================================================================
// 回退 CPU backward 前惰性取回：下载驻留 x0..x3 + 遍历子算子重建 CPU 反向缓存
// ==============================================================================

bool SPPFOperator::sync_cpu_backward_cache_from_gpu() {
    // CPU 反向缓存已就绪（CPU 前向，或本轮已重建）→ 无需取回
    // ⚠️ 本早退**不是一次性闩锁**：`forward_device` 每轮入口已无条件清空 cached_x0_..x3_
    //（A4），故只要本轮前向走的是 GPU，就必然走到下面的完整重建。
    // 实测（P4 探针，临时打印后已还原）：关掉 GPU 上下文、再对一个**已做 CPU forward** 的
    // 实例调用本函数 ⇒ 返回 true。而越过本早退后第一道检查就是 `!ctx.available()`（下行）⇒
    // 返回 true 只可能来自本早退 ⇒ 该早退确实覆盖「本轮走 CPU」这一情形（而不是靠下载成功）。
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

    // ── A4（P4）：三段池化的 **argmax 索引** 必须由 CPU 重放重建 ──
    // 机理：P3 的 D3 语义规定 `MaxPoolOperator` 的 GPU 前向清空 `cached_max_indices_`，
    // 且其 `sync_cpu_backward_cache_from_gpu()` **只取回输入镜像、不产索引**（GPU 缓冲无法
    // 反推 argmax；该 override 的既有契约就是让「GPU 前向 → CPU 反向」在 MaxPool 上**响亮失败**，
    // 并已被 `test_gpu_pooling_backward.cpp` 的 `maxpool_gpu_forward_cpu_backward_fails_loudly`
    // 钉住）。但 SPPF 的 CPU backward **必然**经 `mp3/mp2/mp1_->backward(...)`
    //（见上方 `backward()` 步骤 3/4/5）⇒ 索引为空则整层反向失败（甚至静默丢梯度）。
    // 处置：在**刚下载回来的分支输入**上重放一次池化 CPU forward（同一「窗口内取首个严格更大者」
    // 语义、只依赖 x），由它重建 `cached_input_` + `cached_max_indices_` + `out_h_/out_w_`。
    // 输入来源与被重放的算子是配套的：mp1←x0、mp2←x1、mp3←x2（与 forward 的分支拓扑一致）。
    // 代价与触发面：只在「本轮前向走了 GPU → 回退 CPU 反向」这一条链上（`sync` 只在
    // `dag_trainer.cpp:706-722` 的「GPU backward 失败 → 精确 CPU backward」之前被调用）。
    // ⚠️ **P4 起这条链在生产链上是「每轮都走」**（A1–A3 让 SPPF 的前向真的落在 GPU 上，而
    // SPPF 不实现 `backward_gpu_tensor` ⇒ 反向必然回退 CPU）。实测证据：`test_gpu_cpu_benchmark`
    //（GL）与 `_dx12` 的日志每轮都出现 `算子=sppf 类别=backward_once: run_gpu_backward 失败 →
    // 精确 CPU backward`（计数 1→2→4→8→16，本仓按 2 的幂次提示）。故本重放**不是**「罕见回退
    // 分支」，而是训练热路径的一部分：三次**同尺寸**池化重放（输入与输出同为 `[1,8,8,8]`，
    // 见 `rebuild_argmax` 下方三处调用），量级远小于一次整链 CPU 前向（同轮次还要做 4 次分支下载
    // + 叶子算子的 sync）。
    // 〔**2026-09-19 补正（P4 修复轮）**：原文写「三次**小尺寸**池化重放（8×8×8 输入 → 4×4 → 2×2）」，
    //   与代码事实不符 —— 三个 mp 恒按 `(kernel_size, stride=1, padding=kernel_size/2)` 构造
    //（`sppf_operator.cpp:156/160/164`），k=5（默认值 `:108`）时 `out = (H + 2*(k/2) - k)/1 + 1 = H`
    //   ⇒ **保尺寸**，x0/x1/x2/x3 恒为同一 `[1,8,8,8]`，不存在 8→4→2 的降采样。同一错误在计划台账
    //   §⑦ 第 5 条被复述，已**成组**勘误。〕
    auto rebuild_argmax = [](const std::shared_ptr<OperatorBase>& mp, const Tensor& x) -> bool {
        auto* pool = dynamic_cast<MaxPoolOperator*>(mp.get());
        if (pool == nullptr) return false;   // SPPF 自建，恒为 MaxPoolOperator；防御式判定
        return pool->forward(x).ok();
    };
    if (!rebuild_argmax(mp1_, cached_x0_) ||
        !rebuild_argmax(mp2_, cached_x1_) ||
        !rebuild_argmax(mp3_, cached_x2_)) {
        return false;
    }
    return true;
}

} // namespace AI::neural_network::operators
