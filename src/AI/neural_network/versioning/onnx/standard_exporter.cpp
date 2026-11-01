// standard_exporter.cpp - 内部融合算子 → 标准 ONNX 算子子图展开与导出实现
//
// 取值纪律（T2 硬约束，勿改）：
// - **只读算子**：全部结构参数取活算子的公开访问器，权重/统计取 `Parameter` 与
//   `running_mean()/running_var()`；不调用 forward/backward，不写任何算子成员
//   ⇒ 对融合图与推理数值行为零影响（方案 C1）；
// - **活算子拿不到、只能从 config 拿的字段**（`c2f.shortcut`、`activation.alpha`）：
//   缺 config 上下文时**拒绝导出**（invalid_argument），绝不臆造默认值——写错 shortcut
//   会让标准图与融合图拓扑不同（多/少一个 Add），这种"看起来成功"的产物比报错更危险；
// - **未登记/不可静态展开的内部算子**：一律走 `graph_ir::expand_sequence()` 的确定性
//   错误（unsupported），不静默丢弃节点、不写半张图；
// - **标准算子序列由 graph_ir 统一规定**：本文件的每个展开分支都必须产出
//   `expand_sequence(type, shape)` 的算子名序列（`test_onnx_standard_export` 的
//   `expand_sequence_matches_emitted_nodes` 逐内部算子比对，漂移即红）。

#include "AI/neural_network/versioning/onnx/standard_exporter.h"

#include "AI/neural_network/versioning/onnx/onnx_selfdesc.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/basic/parameter.h"
#include "AI/neural_network/operators/activation_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/composite_operator.h"
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/dense_operator.h"
#include "AI/neural_network/operators/detect_head_operator.h"
#include "AI/neural_network/operators/pooling_operator.h"
#include "AI/neural_network/operators/upsample_operator.h"
#include "AI/neural_network/runtime/dag_builder.h"
#include "parser/onnx/onnx_writer.h"

#include <algorithm>
#include <any>
#include <cmath>
#include <cstdint>
#include <map>

namespace AI::neural_network::versioning::onnx {

namespace {

namespace nn_ops = AI::neural_network::operators;

mylib::result<void> fail(mylib::error_code code, const std::string& msg) {
    return mylib::result<void>::failure(code, msg);
}

// core::aligned_vector<float> → std::vector<float>
std::vector<float> to_vec(const core::aligned_vector<float>& v) {
    return std::vector<float>(v.begin(), v.end());
}

// ==============================================================================
// ONNX attribute 构造助手（type 字段取官方枚举值，与 T1 同一套）
// ==============================================================================

parser::onnx::attribute make_int_attr(const char* name, int64_t v) {
    parser::onnx::attribute a;
    a.name = name;
    a.type = static_cast<int32_t>(parser::onnx::attribute_type::int_);
    a.i = v;
    return a;
}

parser::onnx::attribute make_ints_attr(const char* name, std::vector<int64_t> v) {
    parser::onnx::attribute a;
    a.name = name;
    a.type = static_cast<int32_t>(parser::onnx::attribute_type::ints);
    a.ints = std::move(v);
    return a;
}

parser::onnx::attribute make_float_attr(const char* name, float v) {
    parser::onnx::attribute a;
    a.name = name;
    a.type = static_cast<int32_t>(parser::onnx::attribute_type::float_);
    a.f = v;
    return a;
}

parser::onnx::attribute make_string_attr(const char* name, const std::string& v) {
    parser::onnx::attribute a;
    a.name = name;
    a.type = static_cast<int32_t>(parser::onnx::attribute_type::string_);
    a.s = v;
    return a;
}

std::vector<int64_t> square(size_t v) {
    return {static_cast<int64_t>(v), static_cast<int64_t>(v)};
}

std::vector<int64_t> sym_pads(size_t p) {
    return {static_cast<int64_t>(p), static_cast<int64_t>(p),
            static_cast<int64_t>(p), static_cast<int64_t>(p)};
}

// ==============================================================================
// 发射器：持有正在构造的标准图
// ==============================================================================

struct emitter {
    std_graph g;
    bn_export_policy bn = bn_export_policy::as_is;

    // 追加节点（自动命名 + 溯源）
    void add_node(const char* op_type, std::vector<std::string> in,
                  std::vector<std::string> out,
                  std::vector<parser::onnx::attribute> attrs,
                  const std::string& origin_name, const std::string& origin_type) {
        std_node n;
        n.op_type = op_type;
        n.name = std::string(op_type) + "_" + std::to_string(g.nodes.size());
        n.inputs = std::move(in);
        n.outputs = std::move(out);
        n.attributes = std::move(attrs);
        n.origin_name = origin_name;
        n.origin_type = origin_type;
        g.nodes.push_back(std::move(n));
    }

    void add_init(std_tensor t) { g.initializers.push_back(std::move(t)); }

    // 生成本作用域内的张量名
    static std::string t(const std::string& scope, const char* role, size_t index = std_naming::kNoIndex) {
        return std_naming::tensor(scope, role, index);
    }
};

// ==============================================================================
// 算子取值助手
// ==============================================================================

mylib::result<std::vector<float>> param_values(OperatorBase& op, size_t idx) {
    const auto& ps = op.parameters();
    if (idx >= ps.size() || !ps[idx]) {
        return mylib::result<std::vector<float>>::failure(
            mylib::error_code::serialization_error,
            "standard_exporter: 算子参数不足（type=" + op.type() + " 需要第 " +
            std::to_string(idx) + " 个 Parameter，实际上限 " + std::to_string(ps.size()) + "）");
    }
    return mylib::result<std::vector<float>>::success(to_vec(ps[idx]->value().values()));
}

// 复合算子的子算子列表（非复合算子返回空）
const std::vector<std::shared_ptr<OperatorBase>>* sub_ops_of(OperatorBase& op) {
    auto* comp = dynamic_cast<nn_ops::CompositeOperator*>(&op);
    return comp ? &comp->sub_operators() : nullptr;
}

// ==============================================================================
// 单节点展开：Conv / BN / SiLU / CBS / Pool / Resize / Gemm / Activation
// ==============================================================================

mylib::result<void> emit_conv(emitter& e, OperatorBase& op, const std::string& scope,
                              const std::string& in, const std::string& out,
                              const std::string& origin_name,
                              const std::string& origin_type) {
    auto* conv = dynamic_cast<nn_ops::Conv2dOperator*>(&op);
    if (!conv) {
        return fail(mylib::error_code::serialization_error,
                    "standard_exporter: conv2d 类型与实例不匹配（" + scope + "）");
    }
    const size_t out_c = conv->get_out_channels();
    const size_t in_c = conv->get_in_channels();
    const size_t k = conv->get_kernel_size();
    const size_t s = conv->get_stride();
    const size_t p = conv->get_padding();
    if (out_c == 0 || in_c == 0 || k == 0) {
        return fail(mylib::error_code::serialization_error,
                    "standard_exporter: 卷积结构参数为 0，算子可能未 setup（" + scope + "）");
    }

    auto w = param_values(op, 0);
    auto b = param_values(op, 1);
    if (!w.ok()) return fail(w.error(), w.message());
    if (!b.ok()) return fail(b.error(), b.message());

    auto w4 = conv_weight_to_onnx(w.value(), out_c, in_c, k);
    if (!w4.ok()) return fail(w4.error(), w4.message());
    if (b.value().size() != out_c) {
        return fail(mylib::error_code::serialization_error,
                    "standard_exporter: 卷积偏置元数与输出通道不符（" + scope + "，" +
                    std::to_string(b.value().size()) + " vs " + std::to_string(out_c) + "）");
    }

    const std::string wn = emitter::t(scope, std_naming::kWeight);
    const std::string bn = emitter::t(scope, std_naming::kBias);
    e.add_init(make_float_tensor(wn, {static_cast<int64_t>(out_c), static_cast<int64_t>(in_c),
                                      static_cast<int64_t>(k), static_cast<int64_t>(k)},
                                 std::move(w4.value())));
    e.add_init(make_float_tensor(bn, {static_cast<int64_t>(out_c)}, std::move(b.value())));

    std::vector<parser::onnx::attribute> attrs;
    attrs.push_back(make_ints_attr(std_attr::kKernelShape, square(k)));
    attrs.push_back(make_ints_attr(std_attr::kStrides, square(s)));
    attrs.push_back(make_ints_attr(std_attr::kPads, sym_pads(p)));
    attrs.push_back(make_ints_attr(std_attr::kDilations, {1, 1}));
    attrs.push_back(make_int_attr(std_attr::kGroup, 1));
    e.add_node("Conv", {in, wn, bn}, {out}, std::move(attrs), origin_name, origin_type);
    return mylib::result<void>::success();
}

mylib::result<void> emit_bn(emitter& e, OperatorBase& op, const std::string& scope,
                            const std::string& in, const std::string& out,
                            const std::string& origin_name, const std::string& origin_type) {
    auto* bnop = dynamic_cast<nn_ops::BatchNormOperator*>(&op);
    if (!bnop) {
        return fail(mylib::error_code::serialization_error,
                    "standard_exporter: batch_norm 类型与实例不匹配（" + scope + "）");
    }
    auto gamma = param_values(op, 0);
    auto beta = param_values(op, 1);
    if (!gamma.ok()) return fail(gamma.error(), gamma.message());
    if (!beta.ok()) return fail(beta.error(), beta.message());
    const size_t c = gamma.value().size();
    if (c == 0 || beta.value().size() != c) {
        return fail(mylib::error_code::serialization_error,
                    "standard_exporter: BN 的 γ/β 元数非法（" + scope + "）");
    }

    std::vector<float> scale;
    std::vector<float> shift;
    std::vector<float> mean;
    std::vector<float> var;
    if (e.bn == bn_export_policy::identity) {
        scale = bn_identity_scale(c, bnop->eps());
        shift = bn_zeros(c);
        mean = bn_zeros(c);
        var = bn_ones(c);
    } else {
        scale = std::move(gamma.value());
        shift = std::move(beta.value());
        mean = to_vec(bnop->running_mean());
        var = to_vec(bnop->running_var());
        if (mean.size() != c || var.size() != c) {
            return fail(mylib::error_code::serialization_error,
                        "standard_exporter: BN 的 running 统计元数与通道数不符（" + scope + "）");
        }
    }

    const std::string sn = emitter::t(scope, std_naming::kScale);
    const std::string tn = emitter::t(scope, std_naming::kShift);
    const std::string mn = emitter::t(scope, std_naming::kMean);
    const std::string vn = emitter::t(scope, std_naming::kVar);
    const std::vector<int64_t> dims = {static_cast<int64_t>(c)};
    e.add_init(make_float_tensor(sn, dims, std::move(scale)));
    e.add_init(make_float_tensor(tn, dims, std::move(shift)));
    e.add_init(make_float_tensor(mn, dims, std::move(mean)));
    e.add_init(make_float_tensor(vn, dims, std::move(var)));

    std::vector<parser::onnx::attribute> attrs;
    attrs.push_back(make_float_attr(std_attr::kEpsilon, bnop->eps()));
    attrs.push_back(make_float_attr(std_attr::kMomentum, bnop->momentum()));
    e.add_node("BatchNormalization", {in, sn, tn, mn, vn}, {out}, std::move(attrs),
               origin_name, origin_type);
    return mylib::result<void>::success();
}

// SiLU：Sigmoid 得 σ(x)，再与原输入 Mul
void emit_silu(emitter& e, const std::string& scope, const std::string& in,
               const std::string& out, const std::string& origin_name,
               const std::string& origin_type) {
    const std::string act = emitter::t(scope, std_naming::kAct);
    e.add_node("Sigmoid", {in}, {act}, {}, origin_name, origin_type);
    e.add_node("Mul", {in, act}, {out}, {}, origin_name, origin_type);
}

// CBS：conv → batch_norm → silu
mylib::result<void> emit_cbs(emitter& e, OperatorBase& conv, OperatorBase& bn,
                             const std::string& scope, const std::string& in,
                             const std::string& out, const std::string& origin_name,
                             const std::string& origin_type) {
    const std::string conv_out = emitter::t(scope, "convout");
    const std::string bn_out = emitter::t(scope, "bnout");
    auto r = emit_conv(e, conv, scope, in, conv_out, origin_name, origin_type);
    if (!r.ok()) return r;
    r = emit_bn(e, bn, scope, conv_out, bn_out, origin_name, origin_type);
    if (!r.ok()) return r;
    emit_silu(e, scope, bn_out, out, origin_name, origin_type);
    return mylib::result<void>::success();
}

// 池化（MaxPool / AveragePool）
mylib::result<void> emit_pool(emitter& e, OperatorBase& op, const std::string& scope,
                              const std::string& in, const std::string& out,
                              const std::string& origin_name,
                              const std::string& origin_type) {
    const std::string type = op.type();
    size_t k = 0, s = 0, p = 0;
    if (auto* mp = dynamic_cast<nn_ops::MaxPoolOperator*>(&op)) {
        k = mp->kernel_size(); s = mp->stride(); p = mp->padding();
    } else if (auto* ap = dynamic_cast<nn_ops::AvgPoolOperator*>(&op)) {
        k = ap->kernel_size(); s = ap->stride(); p = ap->padding();
    } else {
        return fail(mylib::error_code::serialization_error,
                    "standard_exporter: 池化算子类型与实例不匹配（" + scope + ":" + type + "）");
    }
    if (k == 0 || s == 0) {
        return fail(mylib::error_code::serialization_error,
                    "standard_exporter: 池化几何参数为 0（" + scope + "）");
    }
    std::vector<parser::onnx::attribute> attrs;
    attrs.push_back(make_ints_attr(std_attr::kKernelShape, square(k)));
    attrs.push_back(make_ints_attr(std_attr::kStrides, square(s)));
    attrs.push_back(make_ints_attr(std_attr::kPads, sym_pads(p)));
    attrs.push_back(make_int_attr(std_attr::kCeilMode, 0));
    const bool is_avg = (type == "avg_pool2d");
    if (is_avg) attrs.push_back(make_int_attr(std_attr::kCountIncludePad, 0));
    e.add_node(is_avg ? "AveragePool" : "MaxPool", {in}, {out}, std::move(attrs),
               origin_name, origin_type);
    return mylib::result<void>::success();
}

// 上采样：Resize（opset 13：X, roi="", scales）
mylib::result<void> emit_resize(emitter& e, OperatorBase& op, const std::string& scope,
                                const std::string& in, const std::string& out,
                                const std::string& origin_name,
                                const std::string& origin_type) {
    auto* up = dynamic_cast<nn_ops::UpsampleOperator*>(&op);
    if (!up) {
        return fail(mylib::error_code::serialization_error,
                    "standard_exporter: upsample 类型与实例不匹配（" + scope + "）");
    }
    if (up->scale_factor() <= 0) {
        return fail(mylib::error_code::serialization_error,
                    "standard_exporter: upsample 的 scale_factor 非正（" + scope + "）");
    }
    const std::string sn = emitter::t(scope, std_naming::kScaleIn);
    {
        // scales 的形状不变量由 graph_ir 与识别侧共用（`upsample_scales`）
        const auto dims = upsample_scales(static_cast<size_t>(up->scale_factor()));
        std::vector<float> scales_f;
        scales_f.reserve(dims.size());
        for (int64_t v : dims) scales_f.push_back(static_cast<float>(v));
        e.add_init(make_float_tensor(sn, dims, std::move(scales_f)));
    }
    std::vector<parser::onnx::attribute> attrs;
    attrs.push_back(make_string_attr(std_attr::kMode, up->mode()));
    // 与库内最近邻「取 (int)(x / scale)」口径对齐的坐标变换：asymmetric
    attrs.push_back(make_string_attr(std_attr::kCoordTransform, "asymmetric"));
    if (up->mode() == "nearest") {
        attrs.push_back(make_string_attr(std_attr::kNearestMode, "floor"));
    }
    e.add_node("Resize", {in, "", sn}, {out}, std::move(attrs), origin_name, origin_type);
    return mylib::result<void>::success();
}

// 全连接：Gemm（transB=1：库内 weight [out,in] 恰为标准 B 形状）
mylib::result<void> emit_gemm(emitter& e, OperatorBase& op, const std::string& scope,
                              const std::string& in, const std::string& out,
                              const std::string& origin_name,
                              const std::string& origin_type) {
    auto* dense = dynamic_cast<nn_ops::DenseOperator*>(&op);
    if (!dense) {
        return fail(mylib::error_code::serialization_error,
                    "standard_exporter: dense 类型与实例不匹配（" + scope + "）");
    }
    auto w = param_values(op, 0);
    auto b = param_values(op, 1);
    if (!w.ok()) return fail(w.error(), w.message());
    if (!b.ok()) return fail(b.error(), b.message());
    const auto& ps = op.parameters();
    const auto& shape = ps[0]->value().shape();
    if (shape.size() != 2 || shape[0] == 0 || shape[1] == 0) {
        return fail(mylib::error_code::serialization_error,
                    "standard_exporter: dense 的 weight 形状非法（" + scope + "）");
    }
    const size_t out_f = shape[0];
    const size_t in_f = shape[1];
    if (w.value().size() != out_f * in_f || b.value().size() != out_f) {
        return fail(mylib::error_code::serialization_error,
                    "standard_exporter: dense 权重/偏置元数不符（" + scope + "）");
    }
    const std::string wn = emitter::t(scope, std_naming::kWeight);
    const std::string bn = emitter::t(scope, std_naming::kBias);
    e.add_init(make_float_tensor(wn, {static_cast<int64_t>(out_f), static_cast<int64_t>(in_f)},
                                 std::move(w.value())));
    e.add_init(make_float_tensor(bn, {static_cast<int64_t>(out_f)}, std::move(b.value())));
    std::vector<parser::onnx::attribute> attrs;
    attrs.push_back(make_float_attr(std_attr::kAlpha, 1.0f));
    attrs.push_back(make_float_attr(std_attr::kBeta, 1.0f));
    attrs.push_back(make_int_attr(std_attr::kTransB, 1));
    e.add_node("Gemm", {in, wn, bn}, {out}, std::move(attrs), origin_name, origin_type);
    return mylib::result<void>::success();
}

// 激活：relu/sigmoid/tanh/leaky_relu → 同名标准算子
mylib::result<void> emit_activation(emitter& e, OperatorBase& op, const std::string& scope,
                                    const std::string& in, const std::string& out,
                                    const attr_context& actx, const std::string& origin_name,
                                    const std::string& origin_type) {
    auto* act = dynamic_cast<nn_ops::ActivationOperator*>(&op);
    if (!act) {
        return fail(mylib::error_code::serialization_error,
                    "standard_exporter: activation 类型与实例不匹配（" + scope + "）");
    }
    activation_kind kind = activation_kind::none;
    switch (act->activation_type()) {
        case nn_ops::ActivationType::RELU: kind = activation_kind::relu; break;
        case nn_ops::ActivationType::SIGMOID: kind = activation_kind::sigmoid; break;
        case nn_ops::ActivationType::TANH: kind = activation_kind::tanh; break;
        case nn_ops::ActivationType::LEAKY_RELU: kind = activation_kind::leaky_relu; break;
    }
    const char* std_op = std_op_of_activation(kind);
    if (!std_op) {
        return fail(mylib::error_code::unsupported,
                    "standard_exporter: activation 的具体种类未登记标准算子（" + scope + "）");
    }
    std::vector<parser::onnx::attribute> attrs;
    if (kind == activation_kind::leaky_relu) {
        // negative_slope 活算子无访问器 ⇒ 必须由同名 config 提供；缺失即拒绝（不臆造 0.01）
        double alpha = 0.0;
        bool found = false;
        if (actx.config_op) {
            auto it = actx.config_op->params.find("negative_slope");
            if (it != actx.config_op->params.end()) {
                const std::any& v = it->second;
                if (auto* p = std::any_cast<float>(&v)) { alpha = *p; found = true; }
                else if (auto* p = std::any_cast<double>(&v)) { alpha = *p; found = true; }
                else if (auto* p = std::any_cast<int>(&v)) { alpha = *p; found = true; }
            }
        }
        if (!found) {
            return fail(mylib::error_code::invalid_argument,
                        "standard_exporter: leaky_relu 的 negative_slope 无法从活算子获得，"
                        "且同名 OperatorConfig 未提供（node=" + origin_name +
                        "）——拒绝猜默认值，否则标准图与库内前向不一致");
        }
        attrs.push_back(make_float_attr(std_attr::kAlpha, static_cast<float>(alpha)));
    }
    e.add_node(std_op, {in}, {out}, std::move(attrs), origin_name, origin_type);
    return mylib::result<void>::success();
}

// ==============================================================================
// 复合算子展开：C2f / SPPF / DetectHead
// ==============================================================================

// C2f：cv1 CBS → Split(2) → n×[Bottleneck CBS×2 (+Add)] → Concat → cv2 CBS
// shape.blocks / shape.shortcut 由 derive_expand_shape() 统一派生（导出与校验同一来源）
mylib::result<void> expand_c2f(emitter& e, OperatorBase& op, const std::string& prefix,
                               const std::string& in, const std::string& out,
                               const expand_shape& shape, const std::string& origin_name) {
    const auto* subs = sub_ops_of(op);
    if (!subs) {
        return fail(mylib::error_code::serialization_error,
                    "standard_exporter: c2f 不是复合算子（" + prefix + "）");
    }
    if (subs->size() < 6 || (subs->size() - 6) % 6 != 0) {
        return fail(mylib::error_code::serialization_error,
                    "standard_exporter: c2f 子算子数不符合 cv1+6n+cv2 结构（" + prefix + "，" +
                    std::to_string(subs->size()) + "）");
    }
    const size_t n = (subs->size() - 6) / 6;
    if (n != shape.blocks) {
        return fail(mylib::error_code::serialization_error,
                    "standard_exporter: c2f 的 blocks 派生值与子算子结构不一致（" + prefix + "）");
    }
    const bool shortcut = shape.shortcut;

    // 子算子类型守卫（顺序契约：cv1 三项 / 每 block 六项 / cv2 三项）
    auto expect_type = [&](size_t idx, const char* want) -> mylib::result<void> {
        if ((*subs)[idx]->type() != want) {
            return fail(mylib::error_code::serialization_error,
                        "standard_exporter: c2f 子算子顺序不符（" + prefix + "，第 " +
                        std::to_string(idx) + " 项期望 " + want + "，实际 " +
                        (*subs)[idx]->type() + "）");
        }
        return mylib::result<void>::success();
    };

    // cv1
    const std::string cv1 = prefix + ".cv1";
    const std::string cv1_out = emitter::t(cv1, std_naming::kOut);
    auto r = expect_type(0, "conv2d");
    if (!r.ok()) return r;
    r = expect_type(1, "batch_norm");
    if (!r.ok()) return r;
    r = expect_type(2, "silu");
    if (!r.ok()) return r;
    r = emit_cbs(e, *(*subs)[0], *(*subs)[1], cv1, in, cv1_out, origin_name, "c2f");
    if (!r.ok()) return r;

    // chunk(2)
    const std::string c0 = emitter::t(prefix, "split", 0);
    const std::string c1 = emitter::t(prefix, "split", 1);
    e.add_node("Split", {cv1_out}, {c0, c1}, {make_int_attr(std_attr::kAxis, 1)}, origin_name, "c2f");

    std::vector<std::string> flows = {c0, c1};
    for (size_t j = 0; j < n; ++j) {
        const size_t base = 3 + j * 6;
        const std::string bscope = prefix + ".m" + std::to_string(j);
        for (size_t k = 0; k < 6; ++k) {
            const char* want = (k % 3 == 0) ? "conv2d" : ((k % 3 == 1) ? "batch_norm" : "silu");
            r = expect_type(base + k, want);
            if (!r.ok()) return r;
        }
        const std::string residual = flows.back();
        const std::string b1 = emitter::t(bscope + ".cv1", std_naming::kOut);
        const std::string b2 = emitter::t(bscope + ".cv2", std_naming::kOut);
        r = emit_cbs(e, *(*subs)[base + 0], *(*subs)[base + 1], bscope + ".cv1", residual, b1,
                     origin_name, "c2f");
        if (!r.ok()) return r;
        r = emit_cbs(e, *(*subs)[base + 3], *(*subs)[base + 4], bscope + ".cv2", b1, b2,
                     origin_name, "c2f");
        if (!r.ok()) return r;
        if (shortcut) {
            const std::string add_out = emitter::t(bscope, "addout");
            e.add_node("Add", {b2, residual}, {add_out}, {}, origin_name, "c2f");
            flows.push_back(add_out);
        } else {
            flows.push_back(b2);
        }
    }

    // Concat((n+2) 路, axis=1)
    const std::string cat = emitter::t(prefix, "cat");
    e.add_node("Concat", flows, {cat}, {make_int_attr(std_attr::kAxis, 1)}, origin_name, "c2f");

    // cv2
    const size_t cv2_base = subs->size() - 3;
    const std::string cv2 = prefix + ".cv2";
    r = expect_type(cv2_base + 0, "conv2d");
    if (!r.ok()) return r;
    r = expect_type(cv2_base + 1, "batch_norm");
    if (!r.ok()) return r;
    r = expect_type(cv2_base + 2, "silu");
    if (!r.ok()) return r;
    return emit_cbs(e, *(*subs)[cv2_base + 0], *(*subs)[cv2_base + 1], cv2, cat, out,
                    origin_name, "c2f");
}

// SPPF：cv1 CBS → MaxPool×3 串 → Concat(x0..x3) → cv2 CBS
mylib::result<void> expand_sppf(emitter& e, OperatorBase& op, const std::string& prefix,
                                const std::string& in, const std::string& out,
                                const std::string& origin_name) {
    const auto* subs = sub_ops_of(op);
    if (!subs) {
        return fail(mylib::error_code::serialization_error,
                    "standard_exporter: sppf 不是复合算子（" + prefix + "）");
    }
    // 顺序契约：cv1 conv/bn/silu + mp1/mp2/mp3 + cv2 conv/bn/silu
    const char* want[9] = {"conv2d", "batch_norm", "silu", "max_pool2d", "max_pool2d",
                           "max_pool2d", "conv2d", "batch_norm", "silu"};
    if (subs->size() != 9) {
        return fail(mylib::error_code::serialization_error,
                    "standard_exporter: sppf 子算子数应为 9（实际 " +
                    std::to_string(subs->size()) + "，" + prefix + "）");
    }
    for (size_t i = 0; i < 9; ++i) {
        if ((*subs)[i]->type() != want[i]) {
            return fail(mylib::error_code::serialization_error,
                        "standard_exporter: sppf 子算子顺序不符（" + prefix + "，第 " +
                        std::to_string(i) + " 项期望 " + want[i] + "，实际 " +
                        (*subs)[i]->type() + "）");
        }
    }

    const std::string cv1 = prefix + ".cv1";
    const std::string x0 = emitter::t(cv1, std_naming::kOut);
    auto r = emit_cbs(e, *(*subs)[0], *(*subs)[1], cv1, in, x0, origin_name, "sppf");
    if (!r.ok()) return r;

    std::vector<std::string> cat_inputs = {x0};
    std::string prev = x0;
    for (size_t m = 0; m < 3; ++m) {
        const std::string xn = emitter::t(prefix, "mp", m);
        r = emit_pool(e, *(*subs)[3 + m], prefix + ".mp" + std::to_string(m), prev, xn,
                      origin_name, "sppf");
        if (!r.ok()) return r;
        cat_inputs.push_back(xn);
        prev = xn;
    }

    const std::string cat = emitter::t(prefix, "cat");
    e.add_node("Concat", cat_inputs, {cat}, {make_int_attr(std_attr::kAxis, 1)}, origin_name, "sppf");

    return emit_cbs(e, *(*subs)[6], *(*subs)[7], prefix + ".cv2", cat, out,
                    origin_name, "sppf");
}

// 检测头单条分支（depth=1：单层 1x1 Conv；depth=3：CBS×2 + 1x1 Conv）
mylib::result<void> emit_detect_branch(emitter& e, OperatorBase& head,
                                       const std::string& scope, const std::string& in,
                                       const std::string& out,
                                       const std::string& origin_name) {
    const std::string type = head.type();
    if (type == "conv2d") {
        return emit_conv(e, head, scope, in, out, origin_name, "detect_head");
    }
    if (type == "detect_branch") {
        const auto* bsubs = sub_ops_of(head);
        if (!bsubs || bsubs->size() != 3) {
            return fail(mylib::error_code::serialization_error,
                        "standard_exporter: detect_branch 子层数应为 3（" + scope + "）");
        }
        const char* want[3] = {"conv_bn_silu", "conv_bn_silu", "conv2d"};
        for (size_t i = 0; i < 3; ++i) {
            if ((*bsubs)[i]->type() != want[i]) {
                return fail(mylib::error_code::serialization_error,
                            "standard_exporter: detect_branch 子层顺序不符（" + scope +
                            "，第 " + std::to_string(i) + " 项期望 " + want[i] + "，实际 " +
                            (*bsubs)[i]->type() + "）");
            }
        }
        // 两个 CBS
        for (size_t i = 0; i < 2; ++i) {
            const auto* cbs_subs = sub_ops_of(*(*bsubs)[i]);
            if (!cbs_subs || cbs_subs->size() != 3) {
                return fail(mylib::error_code::serialization_error,
                            "standard_exporter: conv_bn_silu 子算子数应为 3（" + scope + "）");
            }
            const std::string cscope = scope + ".c" + std::to_string(i);
            const std::string c_in = (i == 0) ? in : emitter::t(scope + ".c0", std_naming::kOut);
            const std::string c_out = emitter::t(cscope, std_naming::kOut);
            auto r = emit_cbs(e, *(*cbs_subs)[0], *(*cbs_subs)[1], cscope, c_in, c_out,
                              origin_name, "detect_head");
            if (!r.ok()) return r;
        }
        // 末层 1x1（无激活）
        return emit_conv(e, *(*bsubs)[2], scope + ".tail",
                         emitter::t(scope + ".c1", std_naming::kOut), out,
                         origin_name, "detect_head");
    }
    return fail(mylib::error_code::unsupported,
                "standard_exporter: 检测头分支类型未登记标准展开（" + scope + ":" + type + "）");
}

// DetectHead：三尺度 cls/reg 分支 + 逐尺度 DFL 表达 + cls Sigmoid + 三次 Concat
mylib::result<void> expand_detect_head(emitter& e, OperatorBase& op, const std::string& prefix,
                                      const std::vector<std::string>& data_inputs,
                                      const std::string& out, const std::string& origin_name) {
    auto* dh = dynamic_cast<nn_ops::DetectHeadOperator*>(&op);
    if (!dh) {
        return fail(mylib::error_code::serialization_error,
                    "standard_exporter: detect_head 类型与实例不匹配（" + prefix + "）");
    }
    const size_t scales = dh->num_scales();
    const size_t nc = static_cast<size_t>(dh->num_classes());
    const size_t reg_max = static_cast<size_t>(dh->reg_max());
    if (scales == 0 || nc == 0 || reg_max == 0) {
        return fail(mylib::error_code::serialization_error,
                    "standard_exporter: detect_head 结构参数不完整（" + prefix + "）");
    }
    if (data_inputs.size() < scales) {
        return fail(mylib::error_code::invalid_argument,
                    "standard_exporter: detect_head 的数据输入数不足以覆盖全部尺度（" +
                    prefix + "，" + std::to_string(data_inputs.size()) + " < " +
                    std::to_string(scales) + "）");
    }
    const auto* subs = sub_ops_of(op);
    if (!subs || subs->size() != scales * 2) {
        return fail(mylib::error_code::serialization_error,
                    "standard_exporter: detect_head 子头数应为 2×尺度数（" + prefix + "）");
    }

    // ── 1) 逐尺度：cls 分支、reg 分支 ──
    std::vector<std::string> cls_raw(scales);
    std::vector<std::string> reg_raw(scales);
    for (size_t s = 0; s < scales; ++s) {
        const std::string sscope = prefix + ".s" + std::to_string(s);
        const std::string cscope = sscope + ".cls";
        const std::string rscope = sscope + ".reg";
        cls_raw[s] = emitter::t(cscope, std_naming::kOut);
        reg_raw[s] = emitter::t(rscope, std_naming::kOut);
        auto r = emit_detect_branch(e, *(*subs)[s * 2 + 0], cscope, data_inputs[s],
                                    cls_raw[s], origin_name);
        if (!r.ok()) return r;
        r = emit_detect_branch(e, *(*subs)[s * 2 + 1], rscope, data_inputs[s], reg_raw[s],
                               origin_name);
        if (!r.ok()) return r;
    }

    // ── 2) 逐尺度展平：reg → [N,4*reg_max,-1]、cls → [N,nc,-1] ──
    // （4D 特征图的空间尺寸逐尺度不同，必须先展平才能跨尺度拼接，与官方导出同口径）
    std::vector<std::string> reg_flat(scales);
    std::vector<std::string> cls_flat(scales);
    const std::string reg_flat_shape = emitter::t(prefix, "regflat_shape");
    const std::string cls_flat_shape = emitter::t(prefix, "clsflat_shape");
    // 展平目标形状与识别侧的匹配常量同源（graph_ir::detect_*_flat_shape）
    e.add_init(make_int64_tensor(reg_flat_shape, {3}, detect_reg_flat_shape(reg_max)));
    e.add_init(make_int64_tensor(cls_flat_shape, {3}, detect_cls_flat_shape(nc)));
    for (size_t s = 0; s < scales; ++s) {
        const std::string sscope = prefix + ".s" + std::to_string(s);
        reg_flat[s] = emitter::t(sscope, "reg_flat");
        cls_flat[s] = emitter::t(sscope, "cls_flat");
        e.add_node("Reshape", {reg_raw[s], reg_flat_shape}, {reg_flat[s]}, {}, origin_name,
                   "detect_head");
        e.add_node("Reshape", {cls_raw[s], cls_flat_shape}, {cls_flat[s]}, {}, origin_name,
                   "detect_head");
    }

    // ── 3) reg 跨尺度拼接 → **单份** DFL（官方顺序：先拼再 DFL，故 Conv 只有一份）──
    // 官方 `DFL.forward` 的标准等价展开：
    //   [N,4*reg_max,ΣHW] → Reshape [N,4,reg_max,-1] → Transpose [N,reg_max,4,-1]
    //   → Softmax(axis=1) → Conv(1x1, weight = arange(0..reg_max-1) 形状 [1,reg_max,1,1])
    //   → [N,1,4,ΣHW] → Reshape [N,4,-1]（= dbox）
    const std::string reg_cat = emitter::t(prefix, "reg_cat");
    e.add_node("Concat", reg_flat, {reg_cat}, {make_int_attr(std_attr::kAxis, 2)}, origin_name,
               "detect_head");

    const std::string dscope = prefix + ".dfl";
    const std::string r1 = emitter::t(dscope, "reshape1");
    const std::string tr = emitter::t(dscope, "transpose");
    const std::string sm = emitter::t(dscope, "softmax");
    const std::string anchor_out = emitter::t(dscope, "anchor");
    const std::string dbox = emitter::t(dscope, std_naming::kOut);
    {
        const std::string shape1 = emitter::t(dscope, "shape1");
        e.add_init(make_int64_tensor(shape1, {4}, dfl_reshape_in_shape(reg_max)));
        e.add_node("Reshape", {reg_cat, shape1}, {r1}, {}, origin_name, "detect_head");
        e.add_node("Transpose", {r1}, {tr}, {make_ints_attr(std_attr::kPerm, {0, 2, 1, 3})},
                   origin_name, "detect_head");
        e.add_node("Softmax", {tr}, {sm}, {make_int_attr(std_attr::kAxis, 1)}, origin_name, "detect_head");

        const std::string wn = emitter::t(dscope, std_naming::kWeight);
        e.add_init(make_float_tensor(wn, {1, static_cast<int64_t>(reg_max), 1, 1},
                                     dfl_anchor(reg_max)));
        std::vector<parser::onnx::attribute> cattrs;
        cattrs.push_back(make_ints_attr(std_attr::kKernelShape, {1, 1}));
        cattrs.push_back(make_ints_attr(std_attr::kStrides, {1, 1}));
        cattrs.push_back(make_ints_attr(std_attr::kPads, {0, 0, 0, 0}));
        cattrs.push_back(make_ints_attr(std_attr::kDilations, {1, 1}));
        cattrs.push_back(make_int_attr(std_attr::kGroup, 1));
        e.add_node("Conv", {sm, wn}, {anchor_out}, std::move(cattrs), origin_name, "detect_head");

        const std::string shape2 = emitter::t(dscope, "shape2");
        e.add_init(make_int64_tensor(shape2, {3}, dfl_reshape_out_shape()));
        e.add_node("Reshape", {anchor_out, shape2}, {dbox}, {}, origin_name, "detect_head");
    }

    // ── 4) cls 跨尺度拼接 → Sigmoid → [dbox ; cls] ──
    const std::string cls_cat = emitter::t(prefix, "cls_cat");
    const std::string cls_prob = emitter::t(prefix, "cls_prob");
    e.add_node("Concat", cls_flat, {cls_cat}, {make_int_attr(std_attr::kAxis, 2)}, origin_name,
               "detect_head");
    e.add_node("Sigmoid", {cls_cat}, {cls_prob}, {}, origin_name, "detect_head");
    e.add_node("Concat", {dbox, cls_prob}, {out}, {make_int_attr(std_attr::kAxis, 1)}, origin_name,
               "detect_head");
    return mylib::result<void>::success();
}

// ==============================================================================
// 按内部类型分派展开
// ==============================================================================

mylib::result<void> expand_one(emitter& e, OperatorBase& op, const std::string& prefix,
                               const std::vector<std::string>& data_inputs,
                               const std::string& out, const attr_context& actx) {
    const std::string type = op.type();

    // 映射表是唯一门禁：未登记 / unsupported 一律走 graph_ir 的确定性错误
    const op_expand_rule* rule = find_op_expand_rule(type);
    if (!rule || rule->form == expand_form::unsupported) {
        auto r = expand_sequence(type, expand_shape{});
        return fail(r.error(), r.message());
    }

    // 结构参数统一由 derive_expand_shape() 派生（导出、序列比对、T3 识别同一来源）
    auto shape_res = derive_expand_shape(op, actx);
    if (!shape_res.ok()) return fail(shape_res.error(), shape_res.message());
    const expand_shape shape = shape_res.value();

    const std::string& in0 = data_inputs.empty() ? std::string() : data_inputs.front();

    switch (rule->form) {
        case expand_form::conv_bn_silu: {
            const auto* subs = sub_ops_of(op);
            if (!subs || subs->size() != 3) {
                return fail(mylib::error_code::serialization_error,
                            "standard_exporter: conv_bn_silu 子算子数应为 3（" + prefix + "）");
            }
            if ((*subs)[0]->type() != "conv2d" || (*subs)[1]->type() != "batch_norm" ||
                (*subs)[2]->type() != "silu") {
                return fail(mylib::error_code::serialization_error,
                            "standard_exporter: conv_bn_silu 子算子顺序不符（" + prefix + "）");
            }
            return emit_cbs(e, *(*subs)[0], *(*subs)[1], prefix, in0, out, prefix, type);
        }
        case expand_form::silu_pair:
            emit_silu(e, prefix, in0, out, prefix, type);
            return mylib::result<void>::success();
        case expand_form::c2f:
            return expand_c2f(e, op, prefix, in0, out, shape, prefix);
        case expand_form::sppf:
            return expand_sppf(e, op, prefix, in0, out, prefix);
        case expand_form::detect_head:
            return expand_detect_head(e, op, prefix, data_inputs, out, prefix);
        case expand_form::internal_primitive:
            // `_elementwise_add` → Add（两输入原语）
            e.add_node("Add", data_inputs, {out}, {}, prefix, type);
            return mylib::result<void>::success();
        case expand_form::direct: {
            if (type == "conv2d") {
                return emit_conv(e, op, prefix, in0, out, prefix, type);
            }
            if (type == "batch_norm") {
                return emit_bn(e, op, prefix, in0, out, prefix, type);
            }
            if (type == "max_pool2d" || type == "avg_pool2d") {
                return emit_pool(e, op, prefix, in0, out, prefix, type);
            }
            if (type == "concat") {
                auto* co = dynamic_cast<nn_ops::ConcatOperator*>(&op);
                if (!co) {
                    return fail(mylib::error_code::serialization_error,
                                "standard_exporter: concat 类型与实例不匹配（" + prefix + "）");
                }
                if (data_inputs.empty()) {
                    return fail(mylib::error_code::invalid_argument,
                                "standard_exporter: concat 没有数据输入（" + prefix + "）");
                }
                e.add_node("Concat", data_inputs, {out},
                           {make_int_attr("axis", static_cast<int64_t>(co->dim()))},
                           prefix, type);
                return mylib::result<void>::success();
            }
            if (type == "upsample") {
                return emit_resize(e, op, prefix, in0, out, prefix, type);
            }
            if (type == "dense") {
                return emit_gemm(e, op, prefix, in0, out, prefix, type);
            }
            if (type == "activation") {
                return emit_activation(e, op, prefix, in0, out, actx, prefix, type);
            }
            if (type == "_elementwise_add") {
                e.add_node("Add", data_inputs, {out}, {}, prefix, type);
                return mylib::result<void>::success();
            }
            return fail(mylib::error_code::unsupported,
                        "standard_exporter: direct 形态的内部类型未实现展开分支: " + type);
        }
        case expand_form::unsupported:
        default:
            return fail(mylib::error_code::unsupported,
                        "standard_exporter: 内部算子类型不支持标准图展开: " + type);
    }
}

} // namespace

// ==============================================================================
// 对外接口
// ==============================================================================

const char* bn_export_policy_name(bn_export_policy p) {
    return p == bn_export_policy::identity ? "identity" : "as_is";
}

std::string standard_form_path(const std::string& fused_path) {
    const std::string suffix = ".onnx";
    if (fused_path.size() > suffix.size() &&
        fused_path.compare(fused_path.size() - suffix.size(), suffix.size(), suffix) == 0) {
        return fused_path.substr(0, fused_path.size() - suffix.size()) + "_standard.onnx";
    }
    return fused_path + "_standard.onnx";
}

mylib::result<expand_shape> derive_expand_shape(OperatorBase& op, const attr_context& actx) {
    expand_shape shape;
    const std::string type = op.type();

    // 激活：具体种类决定标准算子名
    if (auto* act = dynamic_cast<nn_ops::ActivationOperator*>(&op)) {
        switch (act->activation_type()) {
            case nn_ops::ActivationType::RELU: shape.activation = static_cast<int>(activation_kind::relu); break;
            case nn_ops::ActivationType::SIGMOID: shape.activation = static_cast<int>(activation_kind::sigmoid); break;
            case nn_ops::ActivationType::TANH: shape.activation = static_cast<int>(activation_kind::tanh); break;
            case nn_ops::ActivationType::LEAKY_RELU: shape.activation = static_cast<int>(activation_kind::leaky_relu); break;
        }
        return mylib::result<expand_shape>::success(shape);
    }

    if (type == "c2f") {
        const auto* subs = sub_ops_of(op);
        if (!subs || subs->size() < 6 || (subs->size() - 6) % 6 != 0) {
            return mylib::result<expand_shape>::failure(
                mylib::error_code::serialization_error,
                "standard_exporter: c2f 子算子数不符合 cv1+6n+cv2 结构（blocks 无法派生）");
        }
        shape.blocks = (subs->size() - 6) / 6;
        // shortcut 活算子无访问器 ⇒ 只认同名 config；缺失即拒绝（否则多/少一个 Add）
        bool shortcut = false;
        bool have_shortcut = false;
        if (actx.config_op) {
            auto it = actx.config_op->params.find("shortcut");
            if (it != actx.config_op->params.end()) {
                const std::any& v = it->second;
                if (auto* p = std::any_cast<bool>(&v)) { shortcut = *p; have_shortcut = true; }
                else if (auto* p = std::any_cast<int>(&v)) { shortcut = (*p) != 0; have_shortcut = true; }
            }
        }
        if (!have_shortcut) {
            return mylib::result<expand_shape>::failure(
                mylib::error_code::invalid_argument,
                "standard_exporter: c2f 的 shortcut 无法从活算子获得，且同名 OperatorConfig "
                "未提供——拒绝猜默认值（会多/少一个 Add，标准图拓扑与融合图不一致）");
        }
        shape.shortcut = shortcut;
        return mylib::result<expand_shape>::success(shape);
    }

    if (type == "detect_head") {
        auto* dh = dynamic_cast<nn_ops::DetectHeadOperator*>(&op);
        if (!dh) {
            return mylib::result<expand_shape>::failure(
                mylib::error_code::serialization_error,
                "standard_exporter: detect_head 类型与实例不匹配");
        }
        shape.scales = dh->num_scales();
        const auto* subs = sub_ops_of(op);
        const size_t per_head =
            (subs && !subs->empty() && (*subs)[0]) ? (*subs)[0]->parameters().size() : 0;
        if (per_head == 2) shape.branch_depth = 1;
        else if (per_head == 10) shape.branch_depth = 3;
        if (shape.branch_depth == 0) {
            return mylib::result<expand_shape>::failure(
                mylib::error_code::serialization_error,
                "standard_exporter: detect_head 分支结构与 depth=1/3 均不符（每头参数数 " +
                std::to_string(per_head) + "）");
        }
        return mylib::result<expand_shape>::success(shape);
    }

    // 其余类型：无结构参数
    return mylib::result<expand_shape>::success(shape);
}

mylib::result<std_graph> build_standard_graph(
    const std::vector<std::shared_ptr<OperatorBase>>& ops,
    const OnnxSaveContext* ctx,
    const StandardExportOptions& opt) {
    if (ops.empty()) {
        return mylib::result<std_graph>::failure(mylib::error_code::invalid_argument,
                                                 "standard_exporter: 算子列表为空，无可展开内容");
    }

    emitter e;
    e.bn = opt.bn;
    e.g.name = opt.graph_name;

    // 名称上下文（缺省用 op_i，与融合图节点名一致）
    std::vector<std::string> names(ops.size());
    for (size_t i = 0; i < ops.size(); ++i) {
        if (ctx && ctx->operator_names && i < ctx->operator_names->size()) {
            names[i] = (*ctx->operator_names)[i];
        }
        if (names[i].empty()) names[i] = "op_" + std::to_string(i);
    }
    const bool have_edges = ctx && ctx->operator_names && ctx->connections;

    // 同名 OperatorConfig（c2f.shortcut / activation.negative_slope 的回落来源）
    std::map<std::string, const OperatorConfig*> config_ops;
    if (ctx && ctx->config) {
        for (const auto& oc : ctx->config->operators) {
            if (!oc.name.empty()) config_ops.emplace(oc.name, &oc);
        }
    }

    // 图输入：沿用 T1 的推断（首算子输入通道 + config->dataset.img_size）
    shape_hint in_shape;
    if (ctx && ctx->input_dims) {
        in_shape = shape_from_dims(*ctx->input_dims);
    } else {
        in_shape = infer_graph_input_shape(ops, ctx ? ctx->config : nullptr);
    }
    e.g.inputs.push_back(make_value_info("input", in_shape,
                                         static_cast<int32_t>(parser::onnx::data_type::float_)));

    const std::string kGraphInput = "input";
    for (size_t i = 0; i < ops.size(); ++i) {
        if (!ops[i]) {
            return mylib::result<std_graph>::failure(
                mylib::error_code::invalid_argument,
                "standard_exporter: 算子列表含空指针（index " + std::to_string(i) + "）");
        }
        OperatorBase& op = *ops[i];
        const std::string& prefix = names[i];
        const bool is_terminal = (i + 1 == ops.size());
        const std::string out = is_terminal ? std::string("output0")
                                            : emitter::t(prefix, std_naming::kOut);

        // 数据输入：按真实父边（口径与 checkpoint_io::save_onnx 完全一致）
        std::vector<std::string> data_inputs;
        if (have_edges) {
            const auto deps = runtime::DAGBuilder::get_dependencies(prefix, *ctx->connections);
            if (deps.empty()) {
                data_inputs.push_back(kGraphInput);
            } else {
                for (const auto& parent : deps) {
                    if (parent == kGraphInput) {
                        data_inputs.push_back(kGraphInput);
                        continue;
                    }
                    auto it = std::find(names.begin(), names.end(), parent);
                    if (it == names.end()) {
                        return mylib::result<std_graph>::failure(
                            mylib::error_code::invalid_argument,
                            "standard_exporter: 连接引用的父算子不在导出算子列表（" + prefix +
                            " ← " + parent + "）");
                    }
                    data_inputs.push_back(emitter::t(*it, std_naming::kOut));
                }
            }
        } else {
            data_inputs.push_back(i == 0 ? kGraphInput
                                         : emitter::t(names[i - 1], std_naming::kOut));
        }

        attr_context actx;
        actx.config = ctx ? ctx->config : nullptr;
        actx.operator_names = ctx ? ctx->operator_names : nullptr;
        if (ctx && ctx->operator_names) {
            auto cit = config_ops.find(prefix);
            if (cit != config_ops.end()) actx.config_op = cit->second;
        }

        const size_t node_begin = e.g.nodes.size();
        auto r = expand_one(e, op, prefix, data_inputs, out, actx);
        if (!r.ok()) {            return mylib::result<std_graph>::failure(
                r.error(), "standard_exporter: 内部算子展开失败（" + prefix + " type=" +
                           op.type() + "）: " + r.message());
        }

        // ── 序列自证（防「导出」与「映射表」两套规则漂移）──
        // 本次展开实际产出的标准算子序列必须与 graph_ir::expand_sequence 逐项相同：
        // T3 反向识别按同一张表匹配，导出侧一旦偏离，识别必然失配 ⇒ 此处硬失败。
        {
            const op_expand_rule* rule = find_op_expand_rule(op.type());
            if (rule && rule->form != expand_form::unsupported) {
                auto shape_res = derive_expand_shape(op, actx);
                if (!shape_res.ok()) {
                    return mylib::result<std_graph>::failure(
                        shape_res.error(), "standard_exporter: 结构参数派生失败（" + prefix +
                                               "）: " + shape_res.message());
                }
                auto want = expand_sequence(op.type(), shape_res.value());
                if (!want.ok()) {
                    return mylib::result<std_graph>::failure(
                        want.error(), "standard_exporter: 展开序列查询失败（" + prefix +
                                          "）: " + want.message());
                }
                std::vector<std::string> got;
                for (size_t k = node_begin; k < e.g.nodes.size(); ++k) {
                    got.push_back(e.g.nodes[k].op_type);
                }
                if (got != want.value()) {
                    auto join = [](const std::vector<std::string>& v) {
                        std::string s;
                        for (size_t i = 0; i < v.size(); ++i) {
                            if (i) s += ",";
                            s += v[i];
                        }
                        return s;
                    };
                    return mylib::result<std_graph>::failure(
                        mylib::error_code::serialization_error,
                        "standard_exporter: 展开序列与映射表不一致（node=" + prefix +
                            " type=" + op.type() + "）期望=[" + join(want.value()) +
                            "] 实际=[" + join(got) + "]——导出与识别不得各写一套规则");
                }
            }
        }
    }

    // 图输出：检测头按官方语义 [1, 4+nc, Σanchors]；其余沿用 T1 逐节点形状传播的末项
    shape_hint out_shape;
    const std::string last_type = ops.back()->type();
    if (last_type == "detect_head") {
        auto* dh = dynamic_cast<nn_ops::DetectHeadOperator*>(ops.back().get());
        if (!dh) {
            return mylib::result<std_graph>::failure(
                mylib::error_code::serialization_error,
                "standard_exporter: detect_head 类型与实例不匹配（图末节点）");
        }
        out_shape.dims = {dim_value(1),
                          dim_value(static_cast<int64_t>(dh->num_classes()) + 4),
                          dim_symbol("anchors")};
    } else {
        const std::vector<std::string> no_names;
        const std::vector<Connection> no_conns;
        const std::vector<std::string>& names_ref =
            have_edges ? *ctx->operator_names : no_names;
        const std::vector<Connection>& conns_ref = have_edges ? *ctx->connections : no_conns;
        auto hints = infer_graph_shapes(ops, names_ref, conns_ref, in_shape,
                                        ctx ? ctx->config : nullptr);
        if (!hints.ok()) {
            return mylib::result<std_graph>::failure(hints.error(), hints.message());
        }
        if (!hints.value().empty()) out_shape = hints.value().back();
    }
    e.g.outputs.push_back(make_value_info("output0", out_shape,
                                          static_cast<int32_t>(parser::onnx::data_type::float_)));

    // metadata：标准形态自证（键名与融合图侧区分明确）
    e.g.metadata.emplace_back("format", "mylib_ckpt");
    e.g.metadata.emplace_back("mylib_graph_form", kGraphFormStandard);
    e.g.metadata.emplace_back("mylib_std_schema", std::to_string(kStdExportSchemaVersion));
    e.g.metadata.emplace_back("mylib_attr_schema", std::to_string(kAttrSchemaVersion));
    e.g.metadata.emplace_back("mylib_operator_count", std::to_string(ops.size()));
    e.g.metadata.emplace_back("mylib_std_node_count", std::to_string(e.g.nodes.size()));
    e.g.metadata.emplace_back("mylib_bn_policy", bn_export_policy_name(opt.bn));
    e.g.metadata.emplace_back("mylib_conv_weight_layout", "OIHW");
    e.g.metadata.emplace_back("mylib_dfl_anchor", "arange(0,reg_max)");

    auto ok = validate_standard_graph(e.g);
    if (!ok.ok()) {
        return mylib::result<std_graph>::failure(mylib::error_code::serialization_error,
                                                 "standard_exporter: 标准图自证失败: " +
                                                 ok.message());
    }
    return mylib::result<std_graph>::success(std::move(e.g));
}

mylib::result<std::string> export_standard_graph(
    const std::vector<std::shared_ptr<OperatorBase>>& ops,
    const std::string& fused_path,
    const OnnxSaveContext* ctx,
    const StandardExportOptions& opt) {
    auto built = build_standard_graph(ops, ctx, opt);
    if (!built.ok()) {
        return mylib::result<std::string>::failure(built.error(), built.message());
    }
    const std::string path = standard_form_path(fused_path);
    auto wr = write_standard_graph(built.value(), path);
    if (!wr.ok()) {
        return mylib::result<std::string>::failure(wr.error(), wr.message());
    }
    return mylib::result<std::string>::success(path);
}

} // namespace AI::neural_network::versioning::onnx
