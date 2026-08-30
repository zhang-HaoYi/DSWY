// c2f_operator.cpp - C2f 复合算子实现
// 实现 C2fOperator 的 setup、forward 和注册
//
// 实现要点（YOLOv8 C2f 模块）：
// - setup: 从 OperatorConfig 读取 in_channels/out_channels/n/shortcut，
//          创建 cv1(Conv2d+BN+SiLU)、n 个 Bottleneck、cv2(Conv2d+BN+SiLU)
// - forward: 统一 4D [N,C,H,W] 整批处理（子算子 Conv2d/BN/SiLU 原生支持 4D）：
//   1. cv1 → [N, out_channels, H, W]
//   2. chunk(2) 沿通道维 → 2 个 [N, hidden, H, W]（hidden = out_channels/2）
//   3. n 个 Bottleneck 各自处理 + shortcut（如有）
//   4. cat 沿通道维 → [N, (n+2)*hidden, H, W]
//   5. cv2 → [N, out_channels, H, W]
// - backward: 接收 4D 梯度并回传 4D 梯度，经 cv2 → 拆分 → bottleneck 分支 → merge → cv1
// - Split/Concat 在 forward/backward 中用 Tensor 数据操作实现
// - 全程 mylib::result，不抛异常

#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/silu_operator.h"

#include <any>
#include <cmath>
#include <random>
#include <string>

namespace AI::neural_network::operators {

// ==============================================================================
// 参数读取辅助
// ==============================================================================

namespace {

size_t get_uint_param(const OperatorConfig& config, const std::string& key, size_t default_val) {
    auto it = config.params.find(key);
    if (it == config.params.end()) return default_val;
    try {
        if (auto p = std::any_cast<int>(&it->second))    return static_cast<size_t>(*p);
        if (auto p = std::any_cast<double>(&it->second))  return static_cast<size_t>(*p);
        if (auto p = std::any_cast<float>(&it->second))   return static_cast<size_t>(*p);
    } catch (...) {}
    return default_val;
}

bool get_bool_param(const OperatorConfig& config, const std::string& key, bool default_val) {
    auto it = config.params.find(key);
    if (it == config.params.end()) return default_val;
    try {
        if (auto p = std::any_cast<bool>(&it->second))   return *p;
        if (auto p = std::any_cast<int>(&it->second))    return (*p) != 0;
    } catch (...) {}
    return default_val;
}

} // anonymous namespace

// ==============================================================================
// setup: 构建 cv1 + n × Bottleneck + cv2 子算子链
// ==============================================================================

mylib::result<void> C2fOperator::setup(const OperatorConfig& config) {
    in_channels_  = get_uint_param(config, "in_channels", 0);
    out_channels_ = get_uint_param(config, "out_channels", 0);
    n_            = get_uint_param(config, "n", 0);
    shortcut_     = get_bool_param(config, "shortcut", false);

    if (in_channels_ == 0 || out_channels_ == 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "C2fOperator::setup: in_channels 和 out_channels 不能为 0");
    }
    if (out_channels_ % 2 != 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "C2fOperator::setup: out_channels 必须为偶数（chunk(2) 需要等分）");
    }

    const size_t hidden = out_channels_ / 2;

    // ── cv1: Conv2d(in_channels, out_channels, 1, 1, 0) + BN + SiLU ──
    {
        OperatorConfig conv_cfg;
        conv_cfg.type = "conv2d";
        conv_cfg.params["in_channels"]  = static_cast<int>(in_channels_);
        conv_cfg.params["out_channels"] = static_cast<int>(out_channels_);
        conv_cfg.params["kernel_size"]  = 1;
        conv_cfg.params["stride"]       = 1;
        conv_cfg.params["padding"]      = 0;
        auto r = create_sub("conv2d", conv_cfg);
        if (!r.ok()) return mylib::result<void>::failure(r.error(),
            "C2fOperator::setup: cv1 conv2d 创建失败: " + r.error_string());
        cv1_ops_.push_back(r.value());
        add_sub_operator(r.value());
    }
    {
        OperatorConfig bn_cfg;
        bn_cfg.type = "batch_norm";
        bn_cfg.params["num_features"] = static_cast<int>(out_channels_);
        auto r = create_sub("batch_norm", bn_cfg);
        if (!r.ok()) return mylib::result<void>::failure(r.error(),
            "C2fOperator::setup: cv1 batch_norm 创建失败: " + r.error_string());
        cv1_ops_.push_back(r.value());
        add_sub_operator(r.value());
    }
    {
        auto r = create_sub("silu", OperatorConfig{});
        if (!r.ok()) return mylib::result<void>::failure(r.error(),
            "C2fOperator::setup: cv1 silu 创建失败: " + r.error_string());
        cv1_ops_.push_back(r.value());
        add_sub_operator(r.value());
    }

    // ── n 个 Bottleneck: 每个 = Conv2d(hidden,hidden,3,1,1)+BN+SiLU+Conv2d(hidden,hidden,3,1,1)+BN+SiLU ──
    bottleneck_ops_.resize(n_);
    for (size_t i = 0; i < n_; ++i) {
        auto& bops = bottleneck_ops_[i];

        // 第一个 Conv2d + BN + SiLU
        {
            OperatorConfig conv_cfg;
            conv_cfg.type = "conv2d";
            conv_cfg.params["in_channels"]  = static_cast<int>(hidden);
            conv_cfg.params["out_channels"] = static_cast<int>(hidden);
            conv_cfg.params["kernel_size"]  = 3;
            conv_cfg.params["stride"]       = 1;
            conv_cfg.params["padding"]      = 1;
            auto r = create_sub("conv2d", conv_cfg);
            if (!r.ok()) return mylib::result<void>::failure(r.error(),
                "C2fOperator::setup: bottleneck conv1 创建失败: " + r.error_string());
            bops.push_back(r.value());
            add_sub_operator(r.value());
        }
        {
            OperatorConfig bn_cfg;
            bn_cfg.type = "batch_norm";
            bn_cfg.params["num_features"] = static_cast<int>(hidden);
            auto r = create_sub("batch_norm", bn_cfg);
            if (!r.ok()) return mylib::result<void>::failure(r.error(),
                "C2fOperator::setup: bottleneck bn1 创建失败: " + r.error_string());
            bops.push_back(r.value());
            add_sub_operator(r.value());
        }
        {
            auto r = create_sub("silu", OperatorConfig{});
            if (!r.ok()) return mylib::result<void>::failure(r.error(),
                "C2fOperator::setup: bottleneck silu1 创建失败: " + r.error_string());
            bops.push_back(r.value());
            add_sub_operator(r.value());
        }

        // 第二个 Conv2d + BN + SiLU
        {
            OperatorConfig conv_cfg;
            conv_cfg.type = "conv2d";
            conv_cfg.params["in_channels"]  = static_cast<int>(hidden);
            conv_cfg.params["out_channels"] = static_cast<int>(hidden);
            conv_cfg.params["kernel_size"]  = 3;
            conv_cfg.params["stride"]       = 1;
            conv_cfg.params["padding"]      = 1;
            auto r = create_sub("conv2d", conv_cfg);
            if (!r.ok()) return mylib::result<void>::failure(r.error(),
                "C2fOperator::setup: bottleneck conv2 创建失败: " + r.error_string());
            bops.push_back(r.value());
            add_sub_operator(r.value());
        }
        {
            OperatorConfig bn_cfg;
            bn_cfg.type = "batch_norm";
            bn_cfg.params["num_features"] = static_cast<int>(hidden);
            auto r = create_sub("batch_norm", bn_cfg);
            if (!r.ok()) return mylib::result<void>::failure(r.error(),
                "C2fOperator::setup: bottleneck bn2 创建失败: " + r.error_string());
            bops.push_back(r.value());
            add_sub_operator(r.value());
        }
        {
            auto r = create_sub("silu", OperatorConfig{});
            if (!r.ok()) return mylib::result<void>::failure(r.error(),
                "C2fOperator::setup: bottleneck silu2 创建失败: " + r.error_string());
            bops.push_back(r.value());
            add_sub_operator(r.value());
        }
    }

    // ── cv2: Conv2d((n+2)*hidden, out_channels, 1, 1, 0) + BN + SiLU ──
    const size_t cv2_in = (n_ + 2) * hidden;
    {
        OperatorConfig conv_cfg;
        conv_cfg.type = "conv2d";
        conv_cfg.params["in_channels"]  = static_cast<int>(cv2_in);
        conv_cfg.params["out_channels"] = static_cast<int>(out_channels_);
        conv_cfg.params["kernel_size"]  = 1;
        conv_cfg.params["stride"]       = 1;
        conv_cfg.params["padding"]      = 0;
        auto r = create_sub("conv2d", conv_cfg);
        if (!r.ok()) return mylib::result<void>::failure(r.error(),
            "C2fOperator::setup: cv2 conv2d 创建失败: " + r.error_string());
        cv2_ops_.push_back(r.value());
        add_sub_operator(r.value());
    }
    {
        OperatorConfig bn_cfg;
        bn_cfg.type = "batch_norm";
        bn_cfg.params["num_features"] = static_cast<int>(out_channels_);
        auto r = create_sub("batch_norm", bn_cfg);
        if (!r.ok()) return mylib::result<void>::failure(r.error(),
            "C2fOperator::setup: cv2 batch_norm 创建失败: " + r.error_string());
        cv2_ops_.push_back(r.value());
        add_sub_operator(r.value());
    }
    {
        auto r = create_sub("silu", OperatorConfig{});
        if (!r.ok()) return mylib::result<void>::failure(r.error(),
            "C2fOperator::setup: cv2 silu 创建失败: " + r.error_string());
        cv2_ops_.push_back(r.value());
        add_sub_operator(r.value());
    }

    return mylib::result<void>::success();
}

// ==============================================================================
// 辅助函数: chunk_along_channels — 沿通道维（dim 1）将4D [N,C,H,W] 等分为 n_chunks 份
// ==============================================================================

std::vector<Tensor> C2fOperator::chunk_along_channels(const Tensor& t, size_t n_chunks) {
    const size_t N = t.dim(0);
    const size_t C = t.dim(1);
    const size_t H = t.dim(2);
    const size_t W = t.dim(3);
    const size_t spatial = H * W;
    const size_t chunk_c = C / n_chunks;

    std::vector<Tensor> result;
    result.reserve(n_chunks);
    for (size_t i = 0; i < n_chunks; ++i) {
        Tensor out({N, chunk_c, H, W});
        float* dst = out.data();
        // 每个样本内取连续 chunk_c 个通道（内存连续，可直接批量复制）
        for (size_t n = 0; n < N; ++n) {
            std::copy(t.data() + (n * C + i * chunk_c) * spatial,
                      t.data() + (n * C + (i + 1) * chunk_c) * spatial,
                      dst + n * chunk_c * spatial);
        }
        result.push_back(std::move(out));
    }
    return result;
}

// ==============================================================================
// 辅助函数: cat_along_channels — 沿通道维（dim 1）将多个4D [N,Ci,H,W] 拼接为一个
// ==============================================================================

Tensor C2fOperator::cat_along_channels(const std::vector<Tensor>& tensors) {
    if (tensors.empty()) return Tensor();

    const size_t N = tensors[0].dim(0);
    const size_t H = tensors[0].dim(2);
    const size_t W = tensors[0].dim(3);
    const size_t spatial = H * W;
    size_t total_c = 0;
    for (auto& t : tensors) total_c += t.dim(1);

    Tensor out({N, total_c, H, W});
    float* dst = out.data();
    // 逐样本拼接各张量的通道块
    for (size_t n = 0; n < N; ++n) {
        size_t offset = 0;
        for (auto& t : tensors) {
            const size_t ci = t.dim(1);
            std::copy(t.data() + n * ci * spatial,
                      t.data() + (n + 1) * ci * spatial,
                      dst + (n * total_c + offset) * spatial);
            offset += ci;
        }
    }
    return out;
}

// ==============================================================================
// 辅助函数: sanitize_grad — 梯度 NaN/inf 防护（原地置 0）
// ==============================================================================

void C2fOperator::sanitize_grad(Tensor& g) {
    float* d = g.data();
    for (size_t i = 0; i < g.size(); ++i) {
        if (!std::isfinite(d[i])) d[i] = 0.0f;
    }
}

// ==============================================================================
// 辅助函数: run_chain — 顺序执行算子链
// ==============================================================================

mylib::result<Tensor> C2fOperator::run_chain(
    const std::vector<std::shared_ptr<OperatorBase>>& ops,
    const Tensor& input)
{
    auto result = mylib::result<Tensor>::success(input);
    for (auto& op : ops) {
        result = op->forward(result.value());
        if (!result.ok()) {
            return mylib::result<Tensor>::failure(
                result.error(),
                "C2fOperator::run_chain: " + op->type() + " forward 失败: "
                + result.error_string());
        }
    }
    return result;
}

// ==============================================================================
// forward: C2f 前向传播（统一 4D [N,C,H,W] 整批处理）
// ==============================================================================

mylib::result<Tensor> C2fOperator::forward(const Tensor& input) {
    // 输入校验: 4D [N, C, H, W]
    if (input.ndim() != 4) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "C2fOperator::forward: 输入须为 4D [N,C,H,W]");
    }
    if (cv1_ops_.empty() || cv2_ops_.empty()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::not_initialized,
            "C2fOperator::forward: 未调用 setup 或子算子为空");
    }
    if (input.dim(1) != in_channels_) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "C2fOperator::forward: 输入通道数不匹配");
    }

    const size_t hidden = out_channels_ / 2;

    // 1. cv1: Conv2d + BN + SiLU，整批 4D 输入 → [N, out_channels, H, W]
    auto cv1_result = run_chain(cv1_ops_, input);
    if (!cv1_result.ok()) {
        return mylib::result<Tensor>::failure(
            cv1_result.error(),
            "C2fOperator::forward: cv1 失败: " + cv1_result.error_string());
    }
    Tensor cv1_out = std::move(cv1_result.value());

    // 2. chunk(2): 沿通道维等分 → 2 × [N, hidden, H, W]
    auto chunks = chunk_along_channels(cv1_out, 2);

    // 3. flows = [chunk[0], chunk[1]]
    std::vector<Tensor> flows;
    flows.push_back(std::move(chunks[0]));
    flows.push_back(std::move(chunks[1]));

    // 4. n 个 Bottleneck: 整批处理 flows[-1]，可选 shortcut
    for (size_t i = 0; i < n_; ++i) {
        const Tensor& residual = flows.back();

        auto bn_result = run_chain(bottleneck_ops_[i], residual);
        if (!bn_result.ok()) {
            return mylib::result<Tensor>::failure(
                bn_result.error(),
                "C2fOperator::forward: bottleneck[" + std::to_string(i) + "] 失败: "
                + bn_result.error_string());
        }
        Tensor bn_out = std::move(bn_result.value());

        // shortcut: 残差连接（4D 逐元素相加）
        if (shortcut_) {
            auto add_result = bn_out.add(residual);
            if (!add_result.ok()) {
                return mylib::result<Tensor>::failure(
                    add_result.error(),
                    "C2fOperator::forward: bottleneck shortcut add 失败: "
                    + add_result.error_string());
            }
            flows.push_back(std::move(add_result.value()));
        } else {
            flows.push_back(std::move(bn_out));
        }
    }

    // 缓存 flows（4D）供 backward 判定前向已完成
    cached_flows_ = flows;

    // 5. cat: 沿通道维拼接 (n+2) 个 [N, hidden, H, W] → [N, (n+2)*hidden, H, W]
    Tensor cat_result = cat_along_channels(flows);

    // 6. cv2: Conv2d + BN + SiLU → [N, out_channels, H, W]
    auto cv2_result = run_chain(cv2_ops_, cat_result);
    if (!cv2_result.ok()) {
        return mylib::result<Tensor>::failure(
            cv2_result.error(),
            "C2fOperator::forward: cv2 失败: " + cv2_result.error_string());
    }

    return cv2_result;
}

// ==============================================================================
// backward: C2f 反向传播（统一 4D 梯度，分支拓扑梯度正确实现）
// ==============================================================================

mylib::result<Tensor> C2fOperator::backward(const Tensor& grad_output) {
    // 需要前向缓存
    if (cached_flows_.empty() || cv2_ops_.empty() || cv1_ops_.empty()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::not_initialized,
            "C2fOperator::backward: 未执行前向或缓存失效");
    }
    // 上游梯度须为 4D [N, out_channels, H, W]
    if (grad_output.ndim() != 4) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "C2fOperator::backward: 期望 4D [N,C,H,W] 梯度");
    }

    // 1. cv2 逆序 backward: grad_output [N, out, H, W] → grad_cat [N, (n+2)*hidden, H, W]
    Tensor g = grad_output;
    for (auto it = cv2_ops_.rbegin(); it != cv2_ops_.rend(); ++it) {
        auto bwd = (*it)->backward(g);
        if (!bwd.ok()) {
            return mylib::result<Tensor>::failure(bwd.error(),
                "C2fOperator::backward: cv2 backward 失败: " + bwd.error_string());
        }
        g = std::move(bwd.value());
    }
    // g 现在是 grad_cat，4D [(n+2)*hidden, H, W]

    // 2. 拆分 grad_cat 为 (n+2) 个 [N, hidden, H, W]
    auto grad_chunks = chunk_along_channels(g, n_ + 2);
    std::vector<Tensor> grad_flows;
    grad_flows.reserve(n_ + 2);
    for (auto& gc : grad_chunks) grad_flows.push_back(std::move(gc));

    // 3. 逆序遍历 bottleneck，处理 shortcut 恒等分支梯度
    // flows = [flows[0], flows[1], ..., flows[n+1]]
    // flows[0], flows[1] = chunk 的两半
    // flows[i+2] = bottleneck[i](flows[i+1]) + flows[i+1]  (shortcut)
    //            = bottleneck[i](flows[i+1])              (no shortcut)
    // grad_flows[i+2] 是 flows[i+2] 的梯度；由下游（i+1..n-1）处理累积完整。
    // flows[i+1] 的梯度 = 经 bottleneck 路径反传 g_residual
    //                   + (shortcut 时) 经恒等分支直接等于 grad_flows[i+2]
    for (int i = static_cast<int>(n_) - 1; i >= 0; --i) {
        const Tensor& g_out = grad_flows[i + 2];   // flows[i+2] 的总梯度（下游累积完成）

        // 经 bottleneck 路径反传
        Tensor g_residual = g_out;
        for (auto it = bottleneck_ops_[i].rbegin(); it != bottleneck_ops_[i].rend(); ++it) {
            auto bwd = (*it)->backward(g_residual);
            if (!bwd.ok()) {
                return mylib::result<Tensor>::failure(bwd.error(),
                    "C2fOperator::backward: bottleneck[" + std::to_string(i) + "] backward 失败: "
                    + bwd.error_string());
            }
            g_residual = std::move(bwd.value());
        }
        auto add_bn = grad_flows[i + 1].add(g_residual);
        if (add_bn.ok()) grad_flows[i + 1] = std::move(add_bn.value());

        // shortcut 恒等分支：flows[i+1] 梯度还需累加 grad_flows[i+2]
        if (shortcut_) {
            auto add_id = grad_flows[i + 1].add(g_out);
            if (add_id.ok()) grad_flows[i + 1] = std::move(add_id.value());
        }
    }

    // 4. 合并 grad_flows[0] 和 grad_flows[1] → grad_cv1 [N, out_channels, H, W]
    std::vector<Tensor> merge_grads;
    merge_grads.push_back(std::move(grad_flows[0]));
    merge_grads.push_back(std::move(grad_flows[1]));
    Tensor grad_cv1 = cat_along_channels(merge_grads);

    // 5. cv1 逆序 backward: grad_cv1 → grad_input [N, C_in, H, W]
    Tensor g_cv1 = std::move(grad_cv1);
    for (auto it = cv1_ops_.rbegin(); it != cv1_ops_.rend(); ++it) {
        auto bwd = (*it)->backward(g_cv1);
        if (!bwd.ok()) {
            return mylib::result<Tensor>::failure(bwd.error(),
                "C2fOperator::backward: cv1 backward 失败: " + bwd.error_string());
        }
        g_cv1 = std::move(bwd.value());
    }

    // 6. 梯度 NaN/inf 防护
    sanitize_grad(g_cv1);
    return mylib::result<Tensor>::success(std::move(g_cv1));
}

// ==============================================================================
// type
// ==============================================================================

std::string C2fOperator::type() const { return "c2f"; }

// ==============================================================================
// 静态注册
// ==============================================================================

namespace {
struct C2fRelay {
    C2fRelay() {
        registry::OperatorRegistry::register_operator("c2f",
            []() -> std::unique_ptr<OperatorBase> {
                return std::make_unique<C2fOperator>();
            });
    }
};
static C2fRelay c2f_relay;
}

} // namespace AI::neural_network::operators
