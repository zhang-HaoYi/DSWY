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
#include "AI/neural_network/compute/compute_context.h"

#include <algorithm>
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

    // ── GPU 编排子算子：通道切片 + 逐元素加 ──
    // 经 registry 构造（配置驱动，不硬编码 new）：两者均无 setup 通路，
    // 配置入口分别是 set_slice() 与「恰好 2 输入」的 forward_multi_device。
    {
        auto r = create_sub("_channel_slice", OperatorConfig{});
        if (!r.ok()) {
            return mylib::result<void>::failure(r.error(),
                "C2fOperator::setup: _channel_slice 创建失败: " + r.error_string());
        }
        slice_op_ = std::dynamic_pointer_cast<ChannelSliceOperator>(r.value());
        if (!slice_op_) {
            return mylib::result<void>::failure(
                mylib::error_code::internal_error,
                "C2fOperator::setup: _channel_slice 类型转换失败");
        }
    }
    {
        auto r = create_sub("_elementwise_add", OperatorConfig{});
        if (!r.ok()) {
            return mylib::result<void>::failure(r.error(),
                "C2fOperator::setup: _elementwise_add 创建失败: " + r.error_string());
        }
        add_op_ = std::dynamic_pointer_cast<ElementwiseAddOperator>(r.value());
        if (!add_op_) {
            return mylib::result<void>::failure(
                mylib::error_code::internal_error,
                "C2fOperator::setup: _elementwise_add 类型转换失败");
        }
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
    size_t count = 0;
    for (size_t i = 0; i < g.size(); ++i) {
        if (!std::isfinite(d[i])) { d[i] = 0.0f; ++count; }
    }
    if (count > 0) {
        print(MES::_war, "C2fOperator::sanitize_grad: 梯度中存在 {} 个 NaN/inf，已置零", count);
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
// GPU 快路径：子链 forward_device 委托（分支驻留，零冗余传输）
// 对应 CPU 版 forward（本文件上方）的 GPU 镜像：
//   cv1(conv→bn→silu) → chunk 2 路 → n×(bottleneck + shortcut) → cat → cv2(conv→bn→silu)
// 所用原语：_channel_slice（chunk 拆分 / cat 逐段组装）、_elementwise_add（shortcut）
// ==============================================================================

mylib::result<gpu::ComputeOutput> C2fOperator::forward_device(
    const gpu::ComputeInput& in) {
    // ── C1：每轮前向重置回退判据（**不能**靠 cached_flows_ 做一次性闩锁）──
    // 叶子算子的 GPU 前向在「前层 GPU 共享、无 host 镜像」时会主动清空自身 CPU 反向缓存
    // （`conv2d_operator.cpp:655-661`、`silu_operator.cpp:164-168` 的 else 分支：
    // 本轮不填 cached_input_，以免上轮陈旧数据污染本轮回退/反向）。
    // 因此 sync_cpu_backward_cache_from_gpu 必须在**每一轮**前向之后真正重建；
    // 若保留上轮留下的非空 cached_flows_，sync 的早退（`if (!cached_flows_.empty()) return true;`）
    // 会让第 2 个 batch 起的「回退反向」读到已被清空的叶子缓存 →
    // SiluOperator::backward 报「缺少前向缓存」→ dag_trainer 整个 run() 中止。
    // 走下方 CPU 回退分支时 forward(in.cpu) 会自然重填 cached_flows_，语义不变。
    cached_flows_.clear();
    gpu_forward_valid_ = false;
    auto& ctx = compute::compute_context::instance();
    const bool want_gpu = (compute_device() == compute::compute_device::RHI)
        && ctx.available() && slice_op_ && add_op_
        && !cv1_ops_.empty() && !cv2_ops_.empty() && in_channels_ > 0;
    if (!want_gpu) {
        // 设备=RHI 但 GPU 不可用 / setup 未就绪 / 设备=CPU：本层回退 CPU 前向
        // （入口条件不满足才回退；**子链任一环节失败是整体 failure**，见下方各 dispatch）
        if (!in.has_cpu()) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::unavailable, "C2f GPU 回退缺少 CPU 输入");
        }
        auto r = forward(in.cpu);
        if (!r.ok()) {
            return mylib::result<gpu::ComputeOutput>::failure(r.error(), r.message());
        }
        return mylib::result<gpu::ComputeOutput>::success(
            gpu::ComputeOutput::cpu_result(r.value(), in.layout));
    }

    // 设备一致性 + 最少传输：将目标设备下发给真实子链与两个编排子算子
    // （后层自管理传输；这就是「gpu 算子假定前层为 gpu 算子、后传 gpu 数据」的落地）
    auto push_device = [this](OperatorBase* sub) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub)) {
            gop->set_compute_device(compute_device());
        }
    };
    for (auto& sub : subs_) push_device(sub.get());
    push_device(slice_op_.get());
    push_device(add_op_.get());

    // ── 输入形状解析（不得因「输入还在 CPU」而整体回退，见 spec S4 与先例
    //    channel_slice_operator.cpp:109-162 / elementwise_add_operator.cpp:153-242）──
    // 优先级：GPU 张量携带的 4D shape → CPU 张量的 ndim==4 shape → 两者皆无则失败。
    // 输入若不携带 GPU 数据，本层**不自行上传**：直接把原 in 交给 cv1 的
    // GpuOperator::run_gpu_forward，由它完成「前层 CPU → 本层上传一次」。
    std::vector<size_t> shape;
    if (in.has_gpu() && in.gpu.has_shape() && in.gpu.shape().size() == 4) {
        shape.assign(in.gpu.shape().begin(), in.gpu.shape().end());
    } else if (in.has_cpu() && in.cpu.ndim() == 4) {
        shape.assign(in.cpu.shape().begin(), in.cpu.shape().end());
    } else {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument,
            "C2f GPU: 输入缺少 4D shape（GPU 与 CPU 两侧均无法解析 B/C/H/W）");
    }
    if (shape[1] != in_channels_) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument,
            "C2f GPU: 输入通道数与 in_channels 不匹配（" + std::to_string(shape[1])
            + " != " + std::to_string(in_channels_) + "）");
    }
    const size_t B = shape[0];
    const size_t H = shape[2];
    const size_t W = shape[3];
    const size_t h = out_channels_ / 2;   // hidden：setup 已校验 out_channels_ 为偶数
    const size_t HW = H * W;
    if (B == 0 || HW == 0 || h == 0) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument, "C2f GPU: 输入尺寸为 0");
    }

    // ── I2：接力处校验子算子确实返回了 GPU 结果 ──
    // 子算子按自身契约允许「GPU 核失败但 in.has_cpu() → 降级返回 CPU 结果」
    // （`conv2d_operator.cpp:926-943`、`silu_operator.cpp:79-96` 的 forward_device；
    // `channel_slice_operator.cpp` 的 forward_device 同理）。此时 `.gpu` 是空张量、
    // cpu 侧数据被丢弃：若默默取 `.gpu` 往下传，下一站只会报 internal_error「无输入数据」，
    // 真正原因（上一级静默降级）在 C2f 层不可见。
    // 错误码取 invalid_argument：这是状态/契约问题，不是分配/调度失败。
    // 返回空串 = 通过；否则为失败消息（断言宏/异常均不使用，统一走 mylib::result）。
    auto relay_gpu_error = [](const gpu::ComputeOutput& out, const std::string& stage) {
        std::string e;
        if (!out.has_gpu()) {
            e = "C2f GPU: " + stage + " 返回 CPU 结果（子算子内部降级）";
        }
        return e;
    };

    // ── cv1: conv → bn → silu → cv1_out [B, out_channels, H, W]（GPU 驻留）──
    // 首个子算子负责「CPU 输入 → 本层上传一次」（GpuOperator::run_gpu_forward）
    auto r0 = cv1_ops_[0]->forward_device(in);
    if (!r0.ok()) return mylib::result<gpu::ComputeOutput>::failure(
        r0.error(), "C2f GPU: cv1 conv 失败: " + r0.message());
    if (auto e = relay_gpu_error(r0.value(), "cv1 conv"); !e.empty()) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument, e);
    }
    auto r1 = cv1_ops_[1]->forward_device(
        gpu::ComputeInput::from_gpu(r0.value().gpu, r0.value().layout));
    if (!r1.ok()) return mylib::result<gpu::ComputeOutput>::failure(
        r1.error(), "C2f GPU: cv1 bn 失败: " + r1.message());
    if (auto e = relay_gpu_error(r1.value(), "cv1 bn"); !e.empty()) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument, e);
    }
    auto r2 = cv1_ops_[2]->forward_device(
        gpu::ComputeInput::from_gpu(r1.value().gpu, r1.value().layout));
    if (!r2.ok()) return mylib::result<gpu::ComputeOutput>::failure(
        r2.error(), "C2f GPU: cv1 silu 失败: " + r2.message());
    if (auto e = relay_gpu_error(r2.value(), "cv1 silu"); !e.empty()) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument, e);
    }
    gpu_cv1_out_ = r2.value();
    gpu_cv1_out_.gpu.set_shape({B, out_channels_, H, W});

    // ── chunk(2)：f0 = 通道 [0, h)，f1 = [h, 2h)（GPU 驻留，各为独立缓冲）──
    gpu_flows_.clear();
    gpu_flows_.resize(n_ + 2);
    {
        slice_op_->set_slice(0, 0, h);
        auto f0 = slice_op_->forward_device(
            gpu::ComputeInput::from_gpu(gpu_cv1_out_.gpu, gpu_cv1_out_.layout));
        if (!f0.ok()) return mylib::result<gpu::ComputeOutput>::failure(
            f0.error(), "C2f GPU: chunk f0 失败: " + f0.message());
        if (auto e = relay_gpu_error(f0.value(), "chunk f0"); !e.empty()) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::invalid_argument, e);
        }
        gpu_flows_[0] = f0.value();
        gpu_flows_[0].gpu.set_shape({B, h, H, W});

        slice_op_->set_slice(h, 0, h);
        auto f1 = slice_op_->forward_device(
            gpu::ComputeInput::from_gpu(gpu_cv1_out_.gpu, gpu_cv1_out_.layout));
        if (!f1.ok()) return mylib::result<gpu::ComputeOutput>::failure(
            f1.error(), "C2f GPU: chunk f1 失败: " + f1.message());
        if (auto e = relay_gpu_error(f1.value(), "chunk f1"); !e.empty()) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::invalid_argument, e);
        }
        gpu_flows_[1] = f1.value();
        gpu_flows_[1].gpu.set_shape({B, h, H, W});
    }

    // ── n 个 Bottleneck：整批处理 flows[i+1]，可选 shortcut（与 CPU 版同构）──
    for (size_t i = 0; i < n_; ++i) {
        const auto& bops = bottleneck_ops_[i];
        gpu::ComputeInput cur = gpu::ComputeInput::from_gpu(
            gpu_flows_[i + 1].gpu, gpu_flows_[i + 1].layout);
        for (size_t k = 0; k < bops.size(); ++k) {
            auto r = bops[k]->forward_device(cur);
            if (!r.ok()) return mylib::result<gpu::ComputeOutput>::failure(
                r.error(), "C2f GPU: bottleneck[" + std::to_string(i) + "] 第"
                + std::to_string(k) + " 子算子失败: " + r.message());
            if (auto e = relay_gpu_error(r.value(), "bottleneck[" + std::to_string(i) + "] 第"
                                                     + std::to_string(k) + " 子算子");
                !e.empty()) {
                return mylib::result<gpu::ComputeOutput>::failure(
                    mylib::error_code::invalid_argument, e);
            }
            cur = gpu::ComputeInput::from_gpu(r.value().gpu, r.value().layout);
        }
        // cur.gpu = bottleneck 结果 t（= silu(bn(conv(silu(bn(conv(f_{i+1}))))))）
        if (shortcut_) {
            // shortcut: f_{i+2} = t + f_{i+1}（逐元素加，结果缓冲由 add 原语新分配）
            std::vector<gpu::ComputeInput> add_in = {
                gpu::ComputeInput::from_gpu(cur.gpu, cur.layout),
                gpu::ComputeInput::from_gpu(gpu_flows_[i + 1].gpu, gpu_flows_[i + 1].layout)
            };
            auto add_r = add_op_->forward_multi_device(add_in);
            if (!add_r.ok()) return mylib::result<gpu::ComputeOutput>::failure(
                add_r.error(), "C2f GPU: bottleneck[" + std::to_string(i)
                + "] shortcut add 失败: " + add_r.message());
            if (auto e = relay_gpu_error(add_r.value(), "bottleneck[" + std::to_string(i)
                                                         + "] shortcut add"); !e.empty()) {
                return mylib::result<gpu::ComputeOutput>::failure(
                    mylib::error_code::invalid_argument, e);
            }
            gpu_flows_[i + 2] = add_r.value();
        } else {
            // 无 shortcut：t 直接成为 f_{i+2}（共享同一 GPU 缓冲，零拷贝）
            gpu::ComputeOutput t;
            t.device = compute::compute_device::RHI;
            t.layout = cur.layout;
            t.gpu = cur.gpu;
            gpu_flows_[i + 2] = std::move(t);
        }
        gpu_flows_[i + 2].gpu.set_shape({B, h, H, W});
    }

    // ── cat：把 f0..f_{n+1} 逐段写入 cat 缓冲的通道区间 [i*h, (i+1)*h) ──
    // copy_into_gpu 是**部分写**（区间外保留原值），故各段偏移必须恰好铺满 [0, (n+2)*h)
    const size_t cat_c = (n_ + 2) * h;
    if (!ctx.allocate_gpu_tensor(gpu_cat_.gpu, B * cat_c * HW, in.layout)) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error,
            "C2f GPU: cat 缓冲分配失败: " + ctx.last_error());
    }
    gpu_cat_.device = compute::compute_device::RHI;
    gpu_cat_.layout = in.layout;
    gpu_cat_.gpu.set_shape({B, cat_c, H, W});
    for (size_t i = 0; i < n_ + 2; ++i) {
        auto w = slice_op_->copy_into_gpu(gpu_flows_[i].gpu, gpu_cat_.gpu,
                                          /*src_off=*/0, /*dst_off=*/i * h,
                                          /*count=*/h, /*batch=*/B, /*hw=*/HW);
        if (!w.ok()) return mylib::result<gpu::ComputeOutput>::failure(
            w.error(), "C2f GPU: cat 写入第 " + std::to_string(i) + " 段失败: " + w.message());
    }

    // ── cv2: conv → bn → silu → out [B, out_channels, H, W] ──
    auto c0 = cv2_ops_[0]->forward_device(
        gpu::ComputeInput::from_gpu(gpu_cat_.gpu, gpu_cat_.layout));
    if (!c0.ok()) return mylib::result<gpu::ComputeOutput>::failure(
        c0.error(), "C2f GPU: cv2 conv 失败: " + c0.message());
    if (auto e = relay_gpu_error(c0.value(), "cv2 conv"); !e.empty()) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument, e);
    }
    auto c1 = cv2_ops_[1]->forward_device(
        gpu::ComputeInput::from_gpu(c0.value().gpu, c0.value().layout));
    if (!c1.ok()) return mylib::result<gpu::ComputeOutput>::failure(
        c1.error(), "C2f GPU: cv2 bn 失败: " + c1.message());
    if (auto e = relay_gpu_error(c1.value(), "cv2 bn"); !e.empty()) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument, e);
    }
    auto c2 = cv2_ops_[2]->forward_device(
        gpu::ComputeInput::from_gpu(c1.value().gpu, c1.value().layout));
    if (!c2.ok()) return mylib::result<gpu::ComputeOutput>::failure(
        c2.error(), "C2f GPU: cv2 silu 失败: " + c2.message());
    if (auto e = relay_gpu_error(c2.value(), "cv2 silu"); !e.empty()) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument, e);
    }

    gpu_forward_valid_ = true;
    return c2;
}

// ==============================================================================
// 回退 CPU backward 前惰性取回：下载驻留 f0..f_{n+1} + 遍历子算子重建 CPU 反向缓存
//
// **契约（C1）**：本函数必须被**每一轮** forward_device 之后重新调用一次，判据由
//   ① forward_device 顶部无条件重置 `cached_flows_.clear(); gpu_forward_valid_ = false;`
//   ② 成功的 GPU 前向末尾置 `gpu_forward_valid_ = true`
// 共同保证。**这里的早退只能命中「本轮前向走的就是 CPU 回退分支」这一种情形**
// （此时 forward(in.cpu) 已填好 cached_flows_ 与叶子 CPU 缓存，无需取回）。
// 绝不能把 `!cached_flows_.empty()` 当成「本轮前向已就绪」的一次性闩锁：叶子算子的 GPU
// 前向会主动清空自身 CPU 反向缓存（conv2d_operator.cpp:655-661 / silu_operator.cpp:164-168），
// 若沿用上轮的 cached_flows_ 早退，第 2 个 batch 起本函数据将 no-op，而叶子缓存是空的 ⇒
// SiluOperator::backward 报「缺少前向缓存」，回退反向整段失败（生产链见 dag_trainer 中止 run()）。
// ==============================================================================

bool C2fOperator::sync_cpu_backward_cache_from_gpu() {
    // 本轮前向就是 CPU 路径（forward(in.cpu) 已填好本层与叶子的 CPU 缓存）→ 无需取回
    if (!cached_flows_.empty()) return true;
    // 本轮未走过 GPU 前向 → 无可取回的驻留缓冲（CPU 回退不安全）
    if (!gpu_forward_valid_ || gpu_flows_.size() != n_ + 2) return false;

    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) return false;

    // 下载分支缓冲 f0..f_{n+1}，重建本层 backward 的「前向已执行」判据
    // （CPU backward 只判 cached_flows_ 非空；数值仍由梯度链重算）
    std::vector<Tensor> flows;
    flows.reserve(gpu_flows_.size());
    for (auto& co : gpu_flows_) {
        if (!co.has_gpu()) return false;
        gpu::GpuTensor copy = co.gpu.share_buffer();   // 共享 GPU buffer，不拷贝 host
        if (!copy.has_shape() || copy.shape().empty()) return false;
        if (!ctx.download_from_gpu(copy)) return false;
        Tensor t(copy.shape());
        if (t.size() != copy.host_data().size()) return false;   // 长度守卫：形状与数据必须一致
        std::copy(copy.host_data().begin(), copy.host_data().end(), t.data());
        flows.push_back(std::move(t));
    }

    // 子算子 CPU 反向缓存重建：各子算子从自身 GPU 输入缓存惰性下载
    // （conv 重建 cached_input_/cached_col_，bn 从驻留统计重建 xhat/inv_std，silu 重建 sigmoid）
    for (auto& sub : subs_) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            if (!gop->sync_cpu_backward_cache_from_gpu()) return false;
        }
    }

    cached_flows_ = std::move(flows);
    return true;
}

// ==============================================================================
} // namespace AI::neural_network::operators
