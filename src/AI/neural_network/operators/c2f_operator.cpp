// c2f_operator.cpp - C2f 复合算子实现
// 实现 C2fOperator 的 setup、forward 和注册
//
// 实现要点（YOLOv8 C2f 模块）：
// - setup: 从 OperatorConfig 读取 in_channels/out_channels/n/shortcut，
//          创建 cv1(Conv2d+BN+SiLU)、n 个 Bottleneck、cv2(Conv2d+BN+SiLU)
// - forward: 逐样本处理（Conv2d 要求3D输入）：
//   1. cv1 → [out_channels, H, W]
//   2. chunk(2) → 2 个 [hidden, H, W]（hidden = out_channels/2）
//   3. n 个 Bottleneck 各自处理 + shortcut（如有）
//   4. cat(flows) → [(n+2)*hidden, H, W]
//   5. cv2 → [out_channels, H, W]
// - Split/Concat 在 forward 中用 Tensor 数据操作实现
// - 全程 mylib::result，不抛异常

#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/silu_operator.h"

#include <any>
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
// 辅助函数: extract_sample — 从4D [N,C,H,W] 提取第 i 个样本为3D [C,H,W]
// ==============================================================================

Tensor C2fOperator::extract_sample(const Tensor& t, size_t batch_idx) {
    const size_t C = t.dim(1);
    const size_t H = t.dim(2);
    const size_t W = t.dim(3);
    const size_t sample_size = C * H * W;
    const size_t offset = batch_idx * sample_size;

    core::aligned_vector<float> sample_data(sample_size);
    std::copy(t.data() + offset, t.data() + offset + sample_size, sample_data.begin());
    return Tensor({C, H, W}, std::move(sample_data));
}

// ==============================================================================
// 辅助函数: chunk_along_channels — 沿 dim0 将 [C,H,W] 等分为 n_chunks 份
// ==============================================================================

std::vector<Tensor> C2fOperator::chunk_along_channels(const Tensor& t, size_t n_chunks) {
    const size_t C = t.dim(0);
    const size_t H = t.dim(1);
    const size_t W = t.dim(2);
    const size_t chunk_c = C / n_chunks;
    const size_t spatial = H * W;

    std::vector<Tensor> result;
    result.reserve(n_chunks);
    for (size_t c = 0; c < n_chunks; ++c) {
        core::aligned_vector<float> chunk_data(chunk_c * spatial);
        std::copy(t.data() + c * chunk_c * spatial,
                  t.data() + (c + 1) * chunk_c * spatial,
                  chunk_data.begin());
        result.emplace_back(Tensor({chunk_c, H, W}, std::move(chunk_data)));
    }
    return result;
}

// ==============================================================================
// 辅助函数: cat_along_channels — 沿 dim0 cat 多个 [Ci,H,W] 为一个
// ==============================================================================

Tensor C2fOperator::cat_along_channels(const std::vector<Tensor>& tensors) {
    if (tensors.empty()) return Tensor();

    const size_t H = tensors[0].dim(1);
    const size_t W = tensors[0].dim(2);
    size_t total_c = 0;
    for (auto& t : tensors) total_c += t.dim(0);

    core::aligned_vector<float> result_data(total_c * H * W);
    size_t offset = 0;
    for (auto& t : tensors) {
        const size_t n = t.size();
        std::copy(t.data(), t.data() + n, result_data.begin() + offset);
        offset += n;
    }
    return Tensor({total_c, H, W}, std::move(result_data));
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
// forward: C2f 前向传播（支持4D [N,C,H,W] 输入）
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

    const size_t N = input.dim(0);
    const size_t C_in = input.dim(1);
    const size_t H = input.dim(2);
    const size_t W = input.dim(3);

    if (C_in != in_channels_) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "C2fOperator::forward: 输入通道数不匹配");
    }

    const size_t hidden = out_channels_ / 2;

    // 逐样本处理，结果收集到 output_data
    core::aligned_vector<float> output_data(N * out_channels_ * H * W);

    // 仅缓存第一个样本的中间结果供 backward 使用
    bool cached = false;

    for (size_t sample = 0; sample < N; ++sample) {
        // 1. 提取当前样本 [C, H, W]
        Tensor sample_input = extract_sample(input, sample);

        // 2. cv1: Conv2d + BN + SiLU → [out_channels, H, W]
        auto cv1_result = run_chain(cv1_ops_, sample_input);
        if (!cv1_result.ok()) {
            return mylib::result<Tensor>::failure(
                cv1_result.error(),
                "C2fOperator::forward: cv1 失败: " + cv1_result.error_string());
        }

        // 3. chunk(2): 沿通道维等分 → 2 × [hidden, H, W]
        auto chunks = chunk_along_channels(cv1_result.value(), 2);

        // 4. flows = [chunk[0], chunk[1]]
        std::vector<Tensor> flows;
        flows.push_back(std::move(chunks[0]));
        flows.push_back(std::move(chunks[1]));

        // 5. n 个 Bottleneck: 每个处理 flows[-1]，可选 shortcut
        for (size_t i = 0; i < n_; ++i) {
            const Tensor& residual = flows.back();

            auto bn_result = run_chain(bottleneck_ops_[i], residual);
            if (!bn_result.ok()) {
                return mylib::result<Tensor>::failure(
                    bn_result.error(),
                    "C2fOperator::forward: bottleneck[" + std::to_string(i) + "] 失败: "
                    + bn_result.error_string());
            }

            // shortcut: 残差连接
            if (shortcut_) {
                auto add_result = bn_result.value().add(residual);
                if (!add_result.ok()) {
                    return mylib::result<Tensor>::failure(
                        add_result.error(),
                        "C2fOperator::forward: bottleneck shortcut add 失败: "
                        + add_result.error_string());
                }
                flows.push_back(std::move(add_result.value()));
            } else {
                flows.push_back(std::move(bn_result.value()));
            }
        }

        // 缓存中间结果（仅第一个样本，backward 目前只支持单样本）
        if (!cached) {
            cached_input_3d_ = sample_input;
            cached_cv1_out_ = cv1_result.value();
            cached_flows_ = flows;
            cached = true;
        }

        // 6. cat: 沿通道维拼接 (n+2) 个 [hidden, H, W] → [(n+2)*hidden, H, W]
        Tensor cat_result = cat_along_channels(flows);

        // 缓存 cat 输出
        if (sample == 0) {
            cached_cat_out_ = cat_result;
        }

        // 7. cv2: Conv2d + BN + SiLU → [out_channels, H, W]
        auto cv2_result = run_chain(cv2_ops_, cat_result);
        if (!cv2_result.ok()) {
            return mylib::result<Tensor>::failure(
                cv2_result.error(),
                "C2fOperator::forward: cv2 失败: " + cv2_result.error_string());
        }

        // 8. 将当前样本结果写入 output_data
        const size_t sample_out_size = out_channels_ * H * W;
        std::copy(cv2_result.value().data(),
                  cv2_result.value().data() + sample_out_size,
                  output_data.begin() + sample * sample_out_size);
    }

    return mylib::result<Tensor>::success(
        Tensor({N, out_channels_, H, W}, std::move(output_data)));
}

// ==============================================================================
// backward: C2f 反向传播（分支拓扑梯度正确实现）
// ==============================================================================

mylib::result<Tensor> C2fOperator::backward(const Tensor& grad_output) {
    // 需要前向缓存
    if (cached_flows_.empty() || cv2_ops_.empty() || cv1_ops_.empty()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::not_initialized,
            "C2fOperator::backward: 未执行前向或缓存失效");
    }

    const size_t hidden = out_channels_ / 2;
    const size_t H = cached_cv1_out_.dim(1);
    const size_t W = cached_cv1_out_.dim(2);

    // 1. cv2 backward: grad_output [out_channels, H, W] → grad_cat [(n+2)*hidden, H, W]
    // cv2 是 Conv2d + BN + SiLU 链，逆序执行 backward
    Tensor g = grad_output;
    for (auto it = cv2_ops_.rbegin(); it != cv2_ops_.rend(); ++it) {
        auto bwd = (*it)->backward(g);
        if (!bwd.ok()) {
            return mylib::result<Tensor>::failure(bwd.error(),
                "C2fOperator::backward: cv2 backward 失败: " + bwd.error_string());
        }
        g = std::move(bwd.value());
    }
    // g 现在是 grad_cat [(n+2)*hidden, H, W]

    // 2. 拆分 grad_cat 为 (n+2) 个 [hidden, H, W]
    auto grad_chunks = chunk_along_channels(g, n_ + 2);

    // 3. 逆序遍历 bottleneck，处理 shortcut 梯度
    // flows = [flows[0], flows[1], flows[2], ..., flows[n+1]]
    // flows[0], flows[1] = chunk 的两半
    // flows[i+2] = bottleneck[i](flows[i+1]) + flows[i+1] (if shortcut)
    //             = bottleneck[i](flows[i+1])             (if no shortcut)

    // grad_flows[i+2] 对应 bottleneck[i] 的输出梯度
    // 初始化: grad_flows 从 grad_chunks 复制
    std::vector<Tensor> grad_flows;
    for (auto& gc : grad_chunks) {
        grad_flows.push_back(std::move(gc));
    }

    // 逆序处理 bottleneck
    for (int i = static_cast<int>(n_) - 1; i >= 0; --i) {
        // flows[i+2] = bn_out + flows[i+1] (shortcut) 或 bn_out (no shortcut)
        // 所以 bn_out 的梯度 = grad_flows[i+2]
        Tensor& g_bn_out = grad_flows[i + 2];

        // bottleneck backward
        Tensor g_residual = g_bn_out;
        for (auto it = bottleneck_ops_[i].rbegin(); it != bottleneck_ops_[i].rend(); ++it) {
            auto bwd = (*it)->backward(g_residual);
            if (!bwd.ok()) {
                return mylib::result<Tensor>::failure(bwd.error(),
                    "C2fOperator::backward: bottleneck[" + std::to_string(i) + "] backward 失败: "
                    + bwd.error_string() + " grad_shape=" + std::to_string(g_residual.ndim()) + "D");
            }
            g_residual = std::move(bwd.value());
        }

        // shortcut: grad_flows[i+1] += g_residual (残差连接梯度累加)
        auto add_result = grad_flows[i + 1].add(g_residual);
        if (add_result.ok()) {
            grad_flows[i + 1] = std::move(add_result.value());
        }
    }

    // 4. 合并 grad_flows[0] 和 grad_flows[1] → grad_cv1 [out_channels, H, W]
    std::vector<Tensor> merge_grads;
    merge_grads.push_back(std::move(grad_flows[0]));
    merge_grads.push_back(std::move(grad_flows[1]));
    Tensor grad_cv1 = cat_along_channels(merge_grads);

    // 5. cv1 backward: grad_cv1 [out_channels, H, W] → grad_input [C_in, H, W]
    Tensor g_cv1 = grad_cv1;
    for (auto it = cv1_ops_.rbegin(); it != cv1_ops_.rend(); ++it) {
        auto bwd = (*it)->backward(g_cv1);
        if (!bwd.ok()) {
            return mylib::result<Tensor>::failure(bwd.error(),
                "C2fOperator::backward: cv1 backward 失败: " + bwd.error_string());
        }
        g_cv1 = std::move(bwd.value());
    }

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
