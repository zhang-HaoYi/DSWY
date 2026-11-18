// builtin_rules.cpp - T3 内置规则：CBS 融合规则 + ONNX 图级展开规则
//
// 设计口径（见 builtin_rules.h）：
// - 独立入口，不并入 ensure_builtin_registered（保护 T1/T2 的 RuleSetVersion 基线）
// - 规则与 v1 graph_ir::op_expand_table 的展开形态同源；识别本身由 v1 参考识别器
//   完成，本文件只登记 v3 前端的接受契约（识别结果 → IR 的 op_key 集合）。
// - 参数按名字 + 形状校验（fusion validate 读 num_features / out_channels），
//   不做下标配对（规避 ultralytics_recognizer 按索引配对的错位风险，方案 §5）。

#include "AI/neural_network/v3/registry/builtin_rules.h"

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace AI::neural_network::v3::registry {

namespace {

bool has_int_param(const Params& p, const char* key, std::int64_t& out) {
    auto it = p.find(key);
    if (it == p.end()) return false;
    if (const auto* v = std::get_if<std::int64_t>(&it->second)) {
        out = *v;
        return true;
    }
    return false;
}

// CBS 链参数校验：链首 conv 的 out_channels 必须等于 BN num_features；
// silu 无结构参数可校验（空参数即合法）。任一不满足 ⇒ 确定性拒绝（V3C1014）。
mylib::result<void> validate_conv_bn_silu(const std::vector<Params>& chain) {
    if (chain.size() != 3) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "CBS 融合需要 3 段参数（conv/bn/silu），实际 " +
                std::to_string(chain.size()));
    }
    std::int64_t conv_out = 0;
    if (!has_int_param(chain[0], "out_channels", conv_out)) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "CBS 融合链首 conv 缺少 int64 参数 out_channels");
    }
    std::int64_t bn_features = 0;
    if (!has_int_param(chain[1], "num_features", bn_features)) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "CBS 融合中段 batch_norm 缺少 int64 参数 num_features");
    }
    if (conv_out != bn_features) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "CBS 融合通道不一致：conv.out_channels=" +
                std::to_string(conv_out) + " vs bn.num_features=" +
                std::to_string(bn_features));
    }
    return mylib::result<void>::success();
}

mylib::result<Params> copy_conv_params(const std::vector<Params>& chain) {
    if (chain.empty()) {
        return mylib::result<Params>::failure(
            mylib::error_code::invalid_argument, "CBS 融合链无参数可变换");
    }
    return mylib::result<Params>::success(chain.front());
}

// ── T9 前置 D：CBS 三源权重合成（conv(w,b) + BN(γ,β,μ,σ²,eps) + silu） ──────
//
// 数学口径（与 docs/开发手册/ai/neural_network/v3/parity.md 同源）：
//   scale_o = γ_o / sqrt(σ²_o + eps)      —— 逐通道，double 计算（一次除法）
//   w'_o    = w_o * scale_o               —— double 乘后**最后一次**舍入到 float
//   b'_o    = (b_o - μ_o) * scale_o + β_o —— double 运算（先减后乘再加），最后舍入
// 展开式与未融合三连等价（y = silu(γ(z-μ)/sqrt(σ²+eps)+β)，z = conv(x;w,b)），
// 但**不保证 FP32 位级相等**：未融合路径对 z 逐元素做 BN，融合路径改的是卷积
// 的乘加输入，两者舍入点不同。实测差异见 parity.md（ULP 分布，非位级）。
//
// 残差恒等 BN（位级口径）：融合后的 conv_bn_silu 内部仍有一个 BN 子算子
// （ConvBnSiLUOperator::setup 只给 num_features ⇒ 其 eps 恒为 batch_norm 缺省
// 1e-5f，v1 生产路径不可注入 0）。因此本合成输出 γ=1、β=0、μ=0、σ²=1-eps 的
// 残差 BN：所选 float σ² 满足 (σ² + 1e-5f) 在 FP32 下恰为 1.0f ⇒ inv_std==1.0f、
// u = 1*((z-0)*1)+0 = z 位级恒等（乘法/加减 0 在 FP32 下无舍入）。这样融合节点
// 的数值差异只来自「权重折叠」本身，不被 1e-5 的归一化缩放污染（否则恒等 BN 会
// 引入 ~5e-6 相对误差 ≈ 几十 ULP，掩盖折叠差异）。
//
// 失败一律确定性拒绝（V3C1015 由调用方加前缀）：通道数不符 / 张量槽不足 /
// 元素数不整除 / 找不到使残差 BN 位级恒等的 float σ²。
namespace {

constexpr float kCbsInnerBnEps = 1e-5f;  // ConvBnSiLUOperator 内部 BN 的 eps 缺省

bool read_double_param(const Params& p, const char* key, double& out) {
    auto it = p.find(key);
    if (it == p.end()) return false;
    if (const auto* d = std::get_if<double>(&it->second)) {
        out = *d;
        return true;
    }
    if (const auto* i = std::get_if<std::int64_t>(&it->second)) {
        out = static_cast<double>(*i);
        return true;
    }
    return false;
}

mylib::result<void> require_op(const FoldSourceNode& n, const char* expect, std::size_t idx) {
    if (n.op_key != expect) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "CBS 权重合成第 " + std::to_string(idx) + " 段应为 " + expect + "，实际 " +
                n.op_key);
    }
    return mylib::result<void>::success();
}

// 求 float σ²：使 FP32 的 (σ² + kCbsInnerBnEps) 恰为 1.0f（⇒ inv_std == 1.0f）。
// 候选序确定：1-eps 的 float 近似，再按 ±1..±4 ULP 交替搜索；选首个命中。
bool resolve_identity_var(float& out) {
    const float base = static_cast<float>(1.0 - static_cast<double>(kCbsInnerBnEps));
    float cands[9];
    cands[0] = base;
    for (int k = 1; k <= 4; ++k) {
        cands[static_cast<std::size_t>(2 * k - 1)] =
            std::nextafter(cands[static_cast<std::size_t>(2 * k - 3)], -1.0f);
        cands[static_cast<std::size_t>(2 * k)] =
            std::nextafter(cands[static_cast<std::size_t>(2 * k - 2)], 2.0f);
    }
    for (float c : cands) {
        if (static_cast<float>(c + kCbsInnerBnEps) == 1.0f) {
            out = c;
            return true;
        }
    }
    return false;
}

}  // namespace

mylib::result<FoldResult> fold_cbs_conv_bn_silu(const std::vector<FoldSourceNode>& chain) {
    if (chain.size() != 3) {
        return mylib::result<FoldResult>::failure(
            mylib::error_code::invalid_argument,
            "CBS 权重合成需要 3 个源节点（conv/bn/silu），实际 " +
                std::to_string(chain.size()));
    }
    for (std::size_t i = 0; i < 3; ++i) {
        const char* expect = (i == 0 ? "conv2d" : (i == 1 ? "batch_norm" : "silu"));
        auto r = require_op(chain[i], expect, i);
        if (!r.ok()) return mylib::result<FoldResult>::failure(r.error(), r.message());
    }
    const FoldSourceNode& conv = chain[0];
    const FoldSourceNode& bn = chain[1];
    if (conv.param_tensors.size() < 2) {
        return mylib::result<FoldResult>::failure(
            mylib::error_code::invalid_argument,
            "CBS 权重合成：conv 权重槽不足 2 个（需 weight/bias），实际 " +
                std::to_string(conv.param_tensors.size()));
    }
    if (bn.param_tensors.size() < 2 || bn.running_mean.empty() || bn.running_var.empty()) {
        return mylib::result<FoldResult>::failure(
            mylib::error_code::invalid_argument,
            "CBS 权重合成：bn 参数/running 统计不完整（params=" +
                std::to_string(bn.param_tensors.size()) + " mean=" +
                std::to_string(bn.running_mean.size()) + " var=" +
                std::to_string(bn.running_var.size()) + "）");
    }

    const FoldTensor& w = conv.param_tensors[0];
    const FoldTensor& b = conv.param_tensors[1];
    const FoldTensor& gamma = bn.param_tensors[0];
    const FoldTensor& beta = bn.param_tensors[1];
    const FoldTensor& mean = bn.running_mean[0];
    const FoldTensor& var = bn.running_var[0];

    // 通道数：优先取 conv.out_channels（IR 结构参数），并与 BN num_features 交叉校验
    std::int64_t conv_out = 0;
    std::int64_t bn_features = 0;
    const bool has_conv_out = has_int_param(conv.params, "out_channels", conv_out);
    const bool has_bn_feat = has_int_param(bn.params, "num_features", bn_features);
    if (has_conv_out && has_bn_feat && conv_out != bn_features) {
        return mylib::result<FoldResult>::failure(
            mylib::error_code::invalid_argument,
            "CBS 权重合成通道不一致：conv.out_channels=" + std::to_string(conv_out) +
                " vs bn.num_features=" + std::to_string(bn_features));
    }
    const std::size_t C = b.values.size();
    if (C == 0) {
        return mylib::result<FoldResult>::failure(
            mylib::error_code::invalid_argument, "CBS 权重合成：conv bias 为空");
    }
    if (has_conv_out && static_cast<std::size_t>(conv_out) != C) {
        return mylib::result<FoldResult>::failure(
            mylib::error_code::invalid_argument,
            "CBS 权重合成：conv.out_channels=" + std::to_string(conv_out) +
                " 与 bias 元素数 " + std::to_string(C) + " 不符");
    }
    if (gamma.values.size() != C || beta.values.size() != C ||
        mean.values.size() != C || var.values.size() != C) {
        return mylib::result<FoldResult>::failure(
            mylib::error_code::invalid_argument,
            "CBS 权重合成：BN 张量元素数与通道数 " + std::to_string(C) + " 不符（γ=" +
                std::to_string(gamma.values.size()) + " β=" +
                std::to_string(beta.values.size()) + " μ=" +
                std::to_string(mean.values.size()) + " σ²=" +
                std::to_string(var.values.size()) + "）");
    }
    if (w.values.empty() || w.values.size() % C != 0) {
        return mylib::result<FoldResult>::failure(
            mylib::error_code::invalid_argument,
            "CBS 权重合成：conv weight 元素数 " + std::to_string(w.values.size()) +
                " 不能被通道数 " + std::to_string(C) + " 整除");
    }

    // 源 BN 的 eps：IR 结构参数，缺省 = batch_norm 缺省 1e-5
    double src_eps = 1e-5;
    (void)read_double_param(bn.params, "eps", src_eps);
    if (!(src_eps >= 0.0) || !std::isfinite(src_eps)) {
        return mylib::result<FoldResult>::failure(
            mylib::error_code::invalid_argument,
            "CBS 权重合成：BN eps 非法（须为非负有限值）");
    }

    // scale_o = γ_o / sqrt(σ²_o + eps)：double 计算
    std::vector<double> scale(C);
    for (std::size_t c = 0; c < C; ++c) {
        const double denom = std::sqrt(static_cast<double>(var.values[c]) + src_eps);
        if (!(denom > 0.0) || !std::isfinite(denom)) {
            return mylib::result<FoldResult>::failure(
                mylib::error_code::invalid_argument,
                "CBS 权重合成：通道 " + std::to_string(c) + " 的 sqrt(σ²+eps) 非法（" +
                    std::to_string(denom) + "）");
        }
        scale[c] = static_cast<double>(gamma.values[c]) / denom;
    }

    // w'_o = w_o * scale_o（double 乘、一次舍入）；b'_o = (b_o-μ_o)*scale_o+β_o
    FoldTensor w_folded;
    w_folded.shape = w.shape;
    w_folded.values.resize(w.values.size());
    const std::size_t per_channel = w.values.size() / C;
    for (std::size_t i = 0; i < w.values.size(); ++i) {
        const std::size_t oc = i / per_channel;
        w_folded.values[i] =
            static_cast<float>(static_cast<double>(w.values[i]) * scale[oc]);
    }
    FoldTensor b_folded;
    b_folded.shape = b.shape;
    b_folded.values.resize(C);
    for (std::size_t oc = 0; oc < C; ++oc) {
        b_folded.values[oc] = static_cast<float>(
            (static_cast<double>(b.values[oc]) - static_cast<double>(mean.values[oc])) *
                scale[oc] +
            static_cast<double>(beta.values[oc]));
    }

    // 残差恒等 BN：γ=1、β=0、μ=0、σ²=1-eps（FP32 下 σ²+eps 恰为 1.0f）
    float identity_var = 0.0f;
    if (!resolve_identity_var(identity_var)) {
        return mylib::result<FoldResult>::failure(
            mylib::error_code::invalid_argument,
            "CBS 权重合成：无法求使残差 BN 位级恒等的 σ²（σ²+eps==1 的 float 不存在）");
    }
    FoldTensor gamma_one;
    gamma_one.shape = {C};
    gamma_one.values.assign(C, 1.0f);
    FoldTensor beta_zero;
    beta_zero.shape = {C};
    beta_zero.values.assign(C, 0.0f);
    FoldTensor mean_zero;
    mean_zero.shape = {C};
    mean_zero.values.assign(C, 0.0f);
    FoldTensor var_identity;
    var_identity.shape = {C};
    var_identity.values.assign(C, identity_var);

    FoldResult out;
    out.param_tensors = {std::move(w_folded), std::move(b_folded), std::move(gamma_one),
                         std::move(beta_zero)};
    out.running_mean = {std::move(mean_zero)};
    out.running_var = {std::move(var_identity)};
    return mylib::result<FoldResult>::success(std::move(out));
}

void add_onnx_rule(Registry& reg, const char* name, const char* internal_op,
                   std::vector<std::string> pattern, const char* desc) {
    if (reg.find_onnx_rule(internal_op)) return;  // 幂等
    OnnxRuleDesc d;
    d.name = name;
    d.internal_op = internal_op;
    d.pattern = std::move(pattern);
    d.description = desc;
    // T5：matcher/expander 实现键（v3 frontend/onnx/matcher.cpp 解析；进快照）
    d.matcher = std::string("v3.match.") + internal_op;
    d.expander = std::string("v3.expand.") + internal_op;
    (void)reg.register_onnx_rule(std::move(d));
}

}  // namespace

void ensure_builtin_fusion_rules(Registry& reg) {
    if (reg.find_fusion("fold_cbs_conv_bn_silu")) return;

    FusionRule r;
    r.name = "fold_cbs_conv_bn_silu";
    r.pattern = {"conv2d", "batch_norm", "silu"};
    r.replacement = "conv_bn_silu";
    r.weight_transform = &copy_conv_params;
    r.validate = &validate_conv_bn_silu;
    r.weight_fold = &fold_cbs_conv_bn_silu;  // T9 前置 D：三源权重合成
    r.description =
        "CBS 三连折叠：conv2d→batch_norm→silu ⇒ conv_bn_silu（v1 fuse_conv_bn_silu 的"
        "注册表化等价；JSON/ONNX 两前端共用，不需要翻 operator_fusion 布尔）";
    (void)reg.register_fusion(std::move(r));
}

void ensure_builtin_onnx_rules(Registry& reg) {
    // 单算子规则：pattern 即标准 ONNX 展开序列
    add_onnx_rule(reg, "onnx_conv2d", "conv2d", {"Conv"},
                  "Conv → conv2d（OIHW 权重按 conv_weight_from_onnx 搬到库内布局）");
    add_onnx_rule(reg, "onnx_batch_norm", "batch_norm", {"BatchNormalization"},
                  "BatchNormalization → batch_norm（gamma/beta 参数 + running 统计）");
    add_onnx_rule(reg, "onnx_silu", "silu", {"Sigmoid", "Mul"},
                  "SiLU = x·σ(x)：Sigmoid 再与 x 逐元素乘 → silu");
    add_onnx_rule(reg, "onnx_concat", "concat", {"Concat"},
                  "Concat(axis=1) → concat(dim=1)");
    add_onnx_rule(reg, "onnx_upsample", "upsample", {"Resize"},
                  "Resize(nearest, ×2, asymmetric) → upsample(scale_factor=2)");

    // 复合规则：pattern 为标准子图涉及的 ONNX 算子集合（拓扑随 n / shortcut / 尺度
    // 变化，识别器按结构判定；此处声明「该内部算子可由哪些标准算子构成」）
    add_onnx_rule(reg, "onnx_c2f", "c2f",
                  {"Conv", "BatchNormalization", "Sigmoid", "Mul", "Split",
                   "Concat", "Add"},
                  "C2f：cv1 CBS → Split(2) → n×Bottleneck(CBS [+Add]) → Concat → cv2 "
                  "CBS；n/shortcut 进 c2f 参数");
    add_onnx_rule(reg, "onnx_sppf", "sppf",
                  {"Conv", "BatchNormalization", "Sigmoid", "Mul", "MaxPool",
                   "Concat"},
                  "SPPF：cv1 CBS → MaxPool×3 串 → Concat(4) → cv2 CBS");
    add_onnx_rule(reg, "onnx_detect_head", "detect_head",
                  {"Conv", "Sigmoid", "Concat", "Reshape", "Transpose", "Softmax"},
                  "Detect head：3 尺度 cls/reg 分支 + DFL(Reshape/Transpose/Softmax/"
                  "Conv/Reshape) + 跨尺度 Concat + 出口 Concat；DFL anchor 作为常量入 IR");
}

}  // namespace AI::neural_network::v3::registry
