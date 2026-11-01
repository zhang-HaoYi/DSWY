// onnx_selfdesc.cpp - ONNX 图自描述实现（属性映射表 + 属性采集 + 形状推断）
//
// 取值纪律（T1 硬约束，勿改）：
// - **活算子实例是权威来源**：导出产出的 attribute 描述的是"真正会被执行的那份算子"。
//   例：DAGBuilder 对 upsample/concat/pooling 走默认构造（config 参数不会下发），
//   此时 attribute 必须是活算子的实际 scale/dim/kernel，而不是 config 里写的值；
// - 只有活算子**没有公开访问器**的字段才回落到同名 OperatorConfig：
//   c2f.shortcut / detect_head.strides / detect_head.block_order / 激活 alpha。
//   这类字段登记为 required=false：无 config 上下文时省略（记入 ctx.omitted），
//   绝不臆造默认值；
// - 活算子层面的必填字段读不出来（未 setup / 形状不符）→ 返回错误，不写半套属性。

#include "AI/neural_network/versioning/onnx/onnx_selfdesc.h"

#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/layout.h"
#include "AI/neural_network/operators/activation_operator.h"
#include "AI/neural_network/operators/attention_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/operators/composite_operator.h"
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/conv_bn_silu_operator.h"
#include "AI/neural_network/operators/dense_operator.h"
#include "AI/neural_network/operators/detect_head_operator.h"
#include "AI/neural_network/operators/layout_adaptor_operator.h"
#include "AI/neural_network/operators/pooling_operator.h"
#include "AI/neural_network/operators/sppf_operator.h"
#include "AI/neural_network/operators/upsample_operator.h"

#include <algorithm>
#include <any>
#include <map>

namespace AI::neural_network::versioning::onnx {

namespace {

// ==============================================================================
// OperatorConfig（std::any）读取助手
// ==============================================================================

// 读数值型参数为 double（兼容 int / double / float / bool 等常见 any 写法）
bool cfg_number(const OperatorConfig* cfg, const char* key, double& out) {
    if (!cfg) return false;
    auto it = cfg->params.find(key);
    if (it == cfg->params.end()) return false;
    const std::any& v = it->second;
    if (auto* p = std::any_cast<int>(&v)) { out = static_cast<double>(*p); return true; }
    if (auto* p = std::any_cast<double>(&v)) { out = *p; return true; }
    if (auto* p = std::any_cast<float>(&v)) { out = static_cast<double>(*p); return true; }
    if (auto* p = std::any_cast<bool>(&v)) { out = *p ? 1.0 : 0.0; return true; }
    return false;
}

// 读 int 序列参数（config 数组统一存 std::vector<int>）
bool cfg_ints(const OperatorConfig* cfg, const char* key, std::vector<int64_t>& out) {
    if (!cfg) return false;
    auto it = cfg->params.find(key);
    if (it == cfg->params.end()) return false;
    if (auto* p = std::any_cast<std::vector<int>>(&it->second)) {
        out.assign(p->begin(), p->end());
        return true;
    }
    return false;
}

// 读 bool 型参数
bool cfg_bool(const OperatorConfig* cfg, const char* key, bool& out) {
    if (!cfg) return false;
    auto it = cfg->params.find(key);
    if (it == cfg->params.end()) return false;
    const std::any& v = it->second;
    if (auto* p = std::any_cast<bool>(&v)) return out = *p, true;
    if (auto* p = std::any_cast<int>(&v)) return out = (*p) != 0, true;
    return false;
}

// 读 string 型参数
bool cfg_string(const OperatorConfig* cfg, const char* key, std::string& out) {
    if (!cfg) return false;
    auto it = cfg->params.find(key);
    if (it == cfg->params.end()) return false;
    if (auto* p = std::any_cast<std::string>(&it->second)) return out = *p, true;
    return false;
}

// ==============================================================================
// ONNX attribute 构造助手（类型字段必须与被写入的字段同源，parser 据此分流）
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

// 生成方形核的形状/步长/补边序列（仓内算子全部是正方形核 + 对称补边）
std::vector<int64_t> square_shape(size_t k) {
    return {static_cast<int64_t>(k), static_cast<int64_t>(k)};
}
std::vector<int64_t> sym_pads(size_t p) {
    return {static_cast<int64_t>(p), static_cast<int64_t>(p),
            static_cast<int64_t>(p), static_cast<int64_t>(p)};
}

// ==============================================================================
// 活算子结构读取助手
// ==============================================================================

// 卷积几何（conv2d 的公开访问器）
struct conv_geom {
    size_t in_channels = 0;
    size_t out_channels = 0;
    size_t kernel = 0;
    size_t stride = 0;
    size_t padding = 0;
    bool valid() const { return in_channels != 0 && out_channels != 0 && kernel != 0; }
};

bool conv_geom_of(OperatorBase& op, conv_geom& g) {
    auto* conv = dynamic_cast<operators::Conv2dOperator*>(&op);
    if (!conv) return false;
    g.in_channels = conv->get_in_channels();
    g.out_channels = conv->get_out_channels();
    g.kernel = conv->get_kernel_size();
    g.stride = conv->get_stride();
    g.padding = conv->get_padding();
    return g.valid();
}

const operators::CompositeOperator* as_composite(OperatorBase& op) {
    return dynamic_cast<const operators::CompositeOperator*>(&op);
}

// 复合算子子算子序列里的全部 Conv2d（按注册序）
std::vector<operators::Conv2dOperator*> sub_convs(OperatorBase& op) {
    std::vector<operators::Conv2dOperator*> out;
    const auto* comp = as_composite(op);
    if (!comp) return out;
    for (const auto& sub : comp->sub_operators()) {
        if (auto* c = dynamic_cast<operators::Conv2dOperator*>(sub.get())) out.push_back(c);
    }
    return out;
}

// 复合算子子算子序列里的第一个 BatchNorm
operators::BatchNormOperator* first_sub_bn(OperatorBase& op) {
    const auto* comp = as_composite(op);
    if (!comp) return nullptr;
    for (const auto& sub : comp->sub_operators()) {
        if (auto* b = dynamic_cast<operators::BatchNormOperator*>(sub.get())) return b;
    }
    return nullptr;
}

// 张量元素数（BatchNorm 的 num_features / 参数形状派生用）
size_t param_elements(Parameter* p) {
    return p ? p->value().values().size() : 0;
}

// 取第 idx 个 Parameter 的维度（形状不足返回空）
std::vector<int64_t> param_dims(OperatorBase& op, size_t idx) {
    std::vector<int64_t> out;
    const auto& params = op.parameters();
    if (idx >= params.size() || !params[idx]) return out;
    for (auto d : params[idx]->value().shape()) out.push_back(static_cast<int64_t>(d));
    return out;
}

mylib::result<void> fail(mylib::error_code code, const std::string& msg) {
    return mylib::result<void>::failure(code, msg);
}

// ==============================================================================
// 各算子类型的业务属性采集（写入 got；是否 required 由映射表统一校验）
// ==============================================================================

mylib::result<void> collect_body(OperatorBase& op, const std::string& type,
                                 attr_context& ctx,
                                 std::map<std::string, parser::onnx::attribute>& got) {
    // ── 卷积几何类：conv2d 与推理态融合算子 conv_bn_silu ──
    if (type == "conv2d" || type == "conv_bn_silu") {
        conv_geom g;
        bool ok = false;
        if (type == "conv2d") {
            ok = conv_geom_of(op, g);
        } else {
            auto convs = sub_convs(op);
            if (!convs.empty()) {
                g.in_channels = convs.front()->get_in_channels();
                g.out_channels = convs.front()->get_out_channels();
                g.kernel = convs.front()->get_kernel_size();
                g.stride = convs.front()->get_stride();
                g.padding = convs.front()->get_padding();
                ok = g.valid();
            }
        }
        if (!ok) {
            return fail(mylib::error_code::serialization_error,
                        "onnx_selfdesc: 无法读取卷积结构参数（节点类型 " + type +
                        "，算子可能未 setup）");
        }
        got["in_channels"] = make_int_attr("in_channels", static_cast<int64_t>(g.in_channels));
        got["out_channels"] = make_int_attr("out_channels", static_cast<int64_t>(g.out_channels));
        got["kernel_shape"] = make_ints_attr("kernel_shape", square_shape(g.kernel));
        got["strides"] = make_ints_attr("strides", square_shape(g.stride));
        got["pads"] = make_ints_attr("pads", sym_pads(g.padding));
        // 仓内卷积实现只有单组、无膨胀（Conv2dOperator 无 dilation/groups 字段）：
        // 恒等语义如实写出，供外部工具按标准语义还原
        got["dilations"] = make_ints_attr("dilations", {1, 1});
        got["groups"] = make_int_attr("groups", 1);
        if (type == "conv_bn_silu") {
            auto* bn = first_sub_bn(op);
            if (!bn) {
                return fail(mylib::error_code::serialization_error,
                            "onnx_selfdesc: conv_bn_silu 内部缺少 BatchNorm 子算子");
            }
            got["epsilon"] = make_float_attr("epsilon", bn->eps());
            got["momentum"] = make_float_attr("momentum", bn->momentum());
        }
        return mylib::result<void>::success();
    }

    // ── 批归一化 ──
    if (type == "batch_norm") {
        auto* bn = dynamic_cast<operators::BatchNormOperator*>(&op);
        if (!bn) return fail(mylib::error_code::serialization_error,
                             "onnx_selfdesc: batch_norm 类型与实例不匹配");
        const auto& params = op.parameters();
        const size_t features = params.empty() ? 0 : param_elements(params[0]);
        if (features == 0) {
            return fail(mylib::error_code::serialization_error,
                        "onnx_selfdesc: batch_norm 的 gamma 参数为空（算子可能未 setup）");
        }
        got["num_features"] = make_int_attr("num_features", static_cast<int64_t>(features));
        got["epsilon"] = make_float_attr("epsilon", bn->eps());
        got["momentum"] = make_float_attr("momentum", bn->momentum());
        return mylib::result<void>::success();
    }

    // ── 激活：silu 单独一类；relu/sigmoid/leaky_relu 共用 "activation"（type() 恒为
    //    "activation"，具体种类经 activation 属性自描述）──
    if (type == "silu") {
        return mylib::result<void>::success();   // 无结构超参（仅通用 layout）
    }
    if (type == "activation") {
        auto* act = dynamic_cast<operators::ActivationOperator*>(&op);
        if (!act) {
            return fail(mylib::error_code::serialization_error,
                        "onnx_selfdesc: activation 类型与实例不匹配");
        }
        const char* kind = "unknown";
        bool leaky = false;
        switch (act->activation_type()) {
            case operators::ActivationType::RELU: kind = "relu"; break;
            case operators::ActivationType::SIGMOID: kind = "sigmoid"; break;
            case operators::ActivationType::TANH: kind = "tanh"; break;
            case operators::ActivationType::LEAKY_RELU:
                kind = "leaky_relu";
                leaky = true;
                break;
        }
        got["activation"] = make_string_attr("activation", kind);
        if (leaky) {
            // negative_slope 无公开访问器 ⇒ 取同名 OperatorConfig；缺失则省略（required=false）
            double alpha = 0.0;
            if (cfg_number(ctx.config_op, "negative_slope", alpha)) {
                got["alpha"] = make_float_attr("alpha", static_cast<float>(alpha));
            }
        }
        return mylib::result<void>::success();
    }

    // ── 池化 ──
    if (type == "max_pool2d" || type == "avg_pool2d") {
        size_t kernel = 0, stride = 0, padding = 0;
        if (auto* mp = dynamic_cast<operators::MaxPoolOperator*>(&op)) {
            kernel = mp->kernel_size();
            stride = mp->stride();
            padding = mp->padding();
        } else if (auto* ap = dynamic_cast<operators::AvgPoolOperator*>(&op)) {
            kernel = ap->kernel_size();
            stride = ap->stride();
            padding = ap->padding();
        } else {
            return fail(mylib::error_code::serialization_error,
                        "onnx_selfdesc: 池化算子类型与实例不匹配（" + type + "）");
        }
        if (kernel == 0 || stride == 0) {
            return fail(mylib::error_code::serialization_error,
                        "onnx_selfdesc: 池化算子几何参数为 0（" + type + "）");
        }
        got["kernel_shape"] = make_ints_attr("kernel_shape", square_shape(kernel));
        got["strides"] = make_ints_attr("strides", square_shape(stride));
        got["pads"] = make_ints_attr("pads", sym_pads(padding));
        // 仓内池化输出几何恒为 floor 口径（derive_out_hw: (H+2p-k)/s+1）
        got["ceil_mode"] = make_int_attr("ceil_mode", 0);
        if (type == "avg_pool2d") {
            // AvgPool 分母取窗口内**有效元素数**（count>0 才除），即 count_include_pad=0 语义
            got["count_include_pad"] = make_int_attr("count_include_pad", 0);
        }
        return mylib::result<void>::success();
    }

    // ── 拼接 ──
    if (type == "concat") {
        auto* co = dynamic_cast<operators::ConcatOperator*>(&op);
        if (!co) return fail(mylib::error_code::serialization_error,
                             "onnx_selfdesc: concat 类型与实例不匹配");
        got["axis"] = make_int_attr("axis", static_cast<int64_t>(co->dim()));
        return mylib::result<void>::success();
    }

    // ── 上采样 ──
    if (type == "upsample") {
        auto* up = dynamic_cast<operators::UpsampleOperator*>(&op);
        if (!up) return fail(mylib::error_code::serialization_error,
                             "onnx_selfdesc: upsample 类型与实例不匹配");
        if (up->scale_factor() <= 0) {
            return fail(mylib::error_code::serialization_error,
                        "onnx_selfdesc: upsample 的 scale_factor 非正");
        }
        got["scale"] = make_float_attr("scale", static_cast<float>(up->scale_factor()));
        got["mode"] = make_string_attr("mode", up->mode());
        return mylib::result<void>::success();
    }

    // ── 全连接 ──
    if (type == "dense") {
        // 实现无 in/out_features 公开访问器：weight 形状 [out, in] 是唯一权威来源
        const auto dims = param_dims(op, 0);
        if (dims.size() != 2 || dims[0] <= 0 || dims[1] <= 0) {
            return fail(mylib::error_code::serialization_error,
                        "onnx_selfdesc: dense 的 weight 形状非法（算子可能未 setup）");
        }
        got["in_features"] = make_int_attr("in_features", dims[1]);
        got["out_features"] = make_int_attr("out_features", dims[0]);
        // Dense 恒按最后一维收缩（[batch, in] × W^T），无配置开关 ⇒ axis = -1 为固定契约
        got["axis"] = make_int_attr("axis", -1);
        return mylib::result<void>::success();
    }

    // ── C2f ──
    if (type == "c2f") {
        auto convs = sub_convs(op);
        // 子链 conv 数 = cv1(1) + n×bottleneck(2n) + cv2(1) = 2n + 2
        if (convs.size() < 2 || (convs.size() - 2) % 2 != 0) {
            return fail(mylib::error_code::serialization_error,
                        "onnx_selfdesc: c2f 子算子卷积数不符合结构（" +
                        std::to_string(convs.size()) + "）");
        }
        const size_t n = (convs.size() - 2) / 2;
        got["in_channels"] = make_int_attr("in_channels",
            static_cast<int64_t>(convs.front()->get_in_channels()));
        got["out_channels"] = make_int_attr("out_channels",
            static_cast<int64_t>(convs.front()->get_out_channels()));
        got["n"] = make_int_attr("n", static_cast<int64_t>(n));
        if (ctx.config_op) {
            bool shortcut = false;
            if (cfg_bool(ctx.config_op, "shortcut", shortcut)) {
                got["shortcut"] = make_int_attr("shortcut", shortcut ? 1 : 0);
            }
        }
        return mylib::result<void>::success();
    }

    // ── SPPF ──
    if (type == "sppf") {
        auto convs = sub_convs(op);
        if (convs.size() < 2) {
            return fail(mylib::error_code::serialization_error,
                        "onnx_selfdesc: sppf 子算子卷积数不足（" +
                        std::to_string(convs.size()) + "）");
        }
        got["in_channels"] = make_int_attr("in_channels",
            static_cast<int64_t>(convs.front()->get_in_channels()));
        got["mid_channels"] = make_int_attr("mid_channels",
            static_cast<int64_t>(convs.front()->get_out_channels()));
        got["out_channels"] = make_int_attr("out_channels",
            static_cast<int64_t>(convs.back()->get_out_channels()));
        // 池化几何取内部第一个池化子算子（mp1/mp2/mp3 共用同一组参数）
        const auto* comp = as_composite(op);
        bool have_pool = false;
        if (comp) {
            for (const auto& sub : comp->sub_operators()) {
                size_t k = 0, s = 0, p = 0;
                if (auto* mp = dynamic_cast<operators::MaxPoolOperator*>(sub.get())) {
                    k = mp->kernel_size(); s = mp->stride(); p = mp->padding();
                } else if (auto* ap = dynamic_cast<operators::AvgPoolOperator*>(sub.get())) {
                    k = ap->kernel_size(); s = ap->stride(); p = ap->padding();
                } else {
                    continue;
                }
                got["kernel_shape"] = make_ints_attr("kernel_shape", square_shape(k));
                got["strides"] = make_ints_attr("strides", square_shape(s));
                got["pads"] = make_ints_attr("pads", sym_pads(p));
                have_pool = true;
                break;
            }
        }
        if (!have_pool) {
            return fail(mylib::error_code::serialization_error,
                        "onnx_selfdesc: sppf 内部缺少池化子算子");
        }
        return mylib::result<void>::success();
    }

    // ── 检测头 ──
    if (type == "detect_head") {
        auto* dh = dynamic_cast<operators::DetectHeadOperator*>(&op);
        if (!dh) return fail(mylib::error_code::serialization_error,
                             "onnx_selfdesc: detect_head 类型与实例不匹配");
        const size_t scales = dh->num_scales();
        if (scales == 0 || dh->num_classes() <= 0 || dh->reg_max() <= 0) {
            return fail(mylib::error_code::serialization_error,
                        "onnx_selfdesc: detect_head 结构参数不完整（算子可能未 setup）");
        }
        got["num_classes"] = make_int_attr("num_classes",
            static_cast<int64_t>(dh->num_classes()));
        got["reg_max"] = make_int_attr("reg_max", static_cast<int64_t>(dh->reg_max()));
        got["num_scales"] = make_int_attr("num_scales", static_cast<int64_t>(scales));
        std::vector<int64_t> in_list;
        in_list.reserve(dh->in_channels_list().size());
        for (int ch : dh->in_channels_list()) in_list.push_back(static_cast<int64_t>(ch));
        got["in_channels_list"] = make_ints_attr("in_channels_list", std::move(in_list));
        // branch_depth 无访问器：按"每个头分支的 Parameter 数"判定结构
        //   depth=1 → 单层 1x1 Conv（weight+bias = 2）
        //   depth=3 → CBS(conv w/b + bn gamma/beta = 4)×2 + 末层 Conv(w,b = 2) = 10
        const auto* comp = as_composite(op);
        size_t per_head = 0;
        if (comp && !comp->sub_operators().empty() && comp->sub_operators().front()) {
            per_head = comp->sub_operators().front()->parameters().size();
        }
        int depth = 0;
        if (per_head == 2) depth = 1;
        else if (per_head == 10) depth = 3;
        if (depth == 0) {
            return fail(mylib::error_code::serialization_error,
                        "onnx_selfdesc: detect_head 分支结构与 depth=1/3 均不符（每头参数数 " +
                        std::to_string(per_head) + "）");
        }
        got["branch_depth"] = make_int_attr("branch_depth", depth);
        if (ctx.config_op) {
            std::vector<int64_t> strides;
            if (cfg_ints(ctx.config_op, "strides", strides)) {
                got["strides"] = make_ints_attr("strides", std::move(strides));
            }
            std::string block_order;
            if (cfg_string(ctx.config_op, "block_order", block_order)) {
                got["block_order"] = make_string_attr("block_order", block_order);
            }
        }
        return mylib::result<void>::success();
    }

    // ── 裸复合算子（库内容器，无结构超参）──
    if (type == "composite") {
        const auto* comp = as_composite(op);
        const size_t count = comp ? comp->sub_operators().size() : 0;
        got["sub_operator_count"] = make_int_attr("sub_operator_count",
                                                  static_cast<int64_t>(count));
        return mylib::result<void>::success();
    }

    // ── 多头注意力 ──
    if (type == "attention") {
        auto* at = dynamic_cast<operators::AttentionOperator*>(&op);
        if (!at) return fail(mylib::error_code::serialization_error,
                             "onnx_selfdesc: attention 类型与实例不匹配");
        if (at->embed_dim() == 0 || at->num_heads() == 0) {
            return fail(mylib::error_code::serialization_error,
                        "onnx_selfdesc: attention 结构参数不完整（算子可能未 setup）");
        }
        got["embed_dim"] = make_int_attr("embed_dim", static_cast<int64_t>(at->embed_dim()));
        got["num_heads"] = make_int_attr("num_heads", static_cast<int64_t>(at->num_heads()));
        got["head_dim"] = make_int_attr("head_dim", static_cast<int64_t>(at->head_dim()));
        return mylib::result<void>::success();
    }

    // ── 布局适配器（DAGBuilder 自动插入的内部算子）──
    if (type == "_layout_adaptor_image_to_seq" || type == "_layout_adaptor_seq_to_image") {
        auto* la = dynamic_cast<operators::LayoutAdaptorOperator*>(&op);
        if (!la) return fail(mylib::error_code::serialization_error,
                             "onnx_selfdesc: layout adaptor 类型与实例不匹配");
        got["kind"] = make_string_attr("kind",
            la->kind() == operators::LayoutAdaptorKind::IMAGE_TO_SEQ
                ? "image_to_seq" : "seq_to_image");
        return mylib::result<void>::success();
    }

    // ── 内部原语：无结构超参（仅通用 layout）──
    if (type == "_channel_slice" || type == "_elementwise_add") {
        return mylib::result<void>::success();
    }

    return fail(mylib::error_code::unsupported,
                "onnx_selfdesc: 算子类型未登记属性映射表: " + type);
}

// ==============================================================================
// 形状推断助手
// ==============================================================================

// 符号维度名（未定秩/未定值时使用）
const char* kSymChannels = "channels";
const char* kSymHeight = "height";
const char* kSymWidth = "width";

bool is_4d(const shape_hint& s) { return s.dims.size() == 4; }
bool is_3d(const shape_hint& s) { return s.dims.size() == 3; }

// floor((in + 2p - k) / s) + 1（与 pooling 的 derive_out_hw 同口径；负数按 0 处理）
dim_desc out_spatial(const dim_desc& in, size_t kernel, size_t stride, size_t padding) {
    if (kernel == 0 || stride == 0) return dim_symbol("spatial_out");
    if (!in.known) return dim_symbol(in.param.empty() ? "spatial_out" : in.param + "_out");
    const int64_t v = in.value + static_cast<int64_t>(padding) * 2 -
                      static_cast<int64_t>(kernel);
    if (v < 0) return dim_value(0);
    return dim_value(v / static_cast<int64_t>(stride) + 1);
}

shape_hint p4(const dim_desc& n, const dim_desc& c, const dim_desc& h, const dim_desc& w) {
    shape_hint s;
    s.dims = {n, c, h, w};
    return s;
}

// 逐节点输出形状：data 输入按 connections（无名字上下文时退化为线性链）
shape_hint infer_node_shape(OperatorBase& op, const std::string& type,
                            const std::vector<shape_hint>& data_inputs) {
    const shape_hint in = data_inputs.empty() ? shape_hint{} : data_inputs.front();

    if (type == "conv2d" || type == "conv_bn_silu" || type == "c2f" || type == "sppf") {
        if (!is_4d(in)) return {};
        size_t out_ch = 0, kernel = 0, stride = 1, padding = 0;
        if (type == "conv2d") {
            conv_geom g;
            if (!conv_geom_of(op, g)) return {};
            out_ch = g.out_channels; kernel = g.kernel; stride = g.stride; padding = g.padding;
        } else {
            auto convs = sub_convs(op);
            if (convs.empty()) return {};
            if (type == "conv_bn_silu") {
                out_ch = convs.front()->get_out_channels();
                kernel = convs.front()->get_kernel_size();
                stride = convs.front()->get_stride();
                padding = convs.front()->get_padding();
            } else if (type == "c2f") {
                out_ch = convs.front()->get_out_channels();
                // C2f 内部恒为 same 卷积（1x1 与 3x3/s1/p1），空间尺寸不变
                return p4(in.dims[0], dim_value(static_cast<int64_t>(out_ch)),
                          in.dims[2], in.dims[3]);
            } else {  // sppf：cv2 输出通道，池化为 same padding、stride=1 ⇒ 空间不变
                out_ch = convs.back()->get_out_channels();
                return p4(in.dims[0], dim_value(static_cast<int64_t>(out_ch)),
                          in.dims[2], in.dims[3]);
            }
        }
        return p4(in.dims[0], dim_value(static_cast<int64_t>(out_ch)),
                  out_spatial(in.dims[2], kernel, stride, padding),
                  out_spatial(in.dims[3], kernel, stride, padding));
    }

    if (type == "max_pool2d" || type == "avg_pool2d") {
        if (!is_4d(in)) return {};
        size_t kernel = 0, stride = 0, padding = 0;
        if (auto* mp = dynamic_cast<operators::MaxPoolOperator*>(&op)) {
            kernel = mp->kernel_size(); stride = mp->stride(); padding = mp->padding();
        } else if (auto* ap = dynamic_cast<operators::AvgPoolOperator*>(&op)) {
            kernel = ap->kernel_size(); stride = ap->stride(); padding = ap->padding();
        } else {
            return {};
        }
        return p4(in.dims[0], in.dims[1],
                  out_spatial(in.dims[2], kernel, stride, padding),
                  out_spatial(in.dims[3], kernel, stride, padding));
    }

    if (type == "upsample") {
        if (!is_4d(in)) return {};
        auto* up = dynamic_cast<operators::UpsampleOperator*>(&op);
        if (!up || up->scale_factor() <= 0) return {};
        const int64_t s = static_cast<int64_t>(up->scale_factor());
        if (s == 1) return in;
        auto scale_dim = [s](const dim_desc& d) -> dim_desc {
            return d.known ? dim_value(d.value * s)
                           : dim_symbol(d.param.empty() ? "spatial_out" : d.param + "_out");
        };
        return p4(in.dims[0], in.dims[1], scale_dim(in.dims[2]), scale_dim(in.dims[3]));
    }

    if (type == "concat") {
        if (data_inputs.empty()) return {};
        auto* co = dynamic_cast<operators::ConcatOperator*>(&op);
        const int axis = co ? co->dim() : 1;
        shape_hint out = data_inputs.front();
        if (out.dims.empty()) return {};
        size_t pos = 0;
        if (axis < 0) {
            pos = out.dims.size() >= static_cast<size_t>(-axis)
                ? out.dims.size() - static_cast<size_t>(-axis) : 0;
        } else {
            pos = static_cast<size_t>(axis);
        }
        if (pos >= out.dims.size()) return {};
        int64_t sum = 0;
        bool all_known = true;
        for (const auto& s : data_inputs) {
            if (s.dims.size() != out.dims.size()) return {};
            if (pos >= s.dims.size() || !s.dims[pos].known) { all_known = false; break; }
            sum += s.dims[pos].value;
        }
        out.dims[pos] = all_known ? dim_value(sum) : dim_symbol("concat_" + std::to_string(pos));
        return out;
    }

    if (type == "dense") {
        const auto dims = param_dims(op, 0);
        if (dims.size() != 2 || dims[0] <= 0) return {};
        shape_hint out;
        out.dims = {dim_value(1), dim_value(dims[0])};
        return out;
    }

    if (type == "detect_head") {
        // 1D flat 输出：Σ_scale (4*reg_max + num_classes) × H_s × W_s
        auto* dh = dynamic_cast<operators::DetectHeadOperator*>(&op);
        if (!dh || dh->num_classes() <= 0 || dh->reg_max() <= 0) return {};
        const int64_t per_scale = static_cast<int64_t>(dh->reg_max()) * 4 + dh->num_classes();
        int64_t total = 0;
        bool known = !data_inputs.empty();
        for (const auto& s : data_inputs) {
            if (!is_4d(s) || !s.dims[2].known || !s.dims[3].known) { known = false; break; }
            total += per_scale * s.dims[2].value * s.dims[3].value;
        }
        shape_hint out;
        out.dims.push_back(known ? dim_value(total) : dim_symbol("detect_output"));
        return out;
    }

    if (type == "attention") {
        auto* at = dynamic_cast<operators::AttentionOperator*>(&op);
        if (!at || at->embed_dim() == 0) return {};
        shape_hint out;
        out.dims = {dim_value(1), dim_symbol("sequence_length"),
                    dim_value(static_cast<int64_t>(at->embed_dim()))};
        return out;
    }

    if (type == "_layout_adaptor_image_to_seq") {
        if (!is_4d(in)) return {};
        auto mul = [](const dim_desc& a, const dim_desc& b) -> dim_desc {
            return (a.known && b.known) ? dim_value(a.value * b.value) : dim_symbol("sequence_length");
        };
        shape_hint out;
        out.dims = {in.dims[0], mul(in.dims[2], in.dims[3]), in.dims[1]};
        return out;
    }
    if (type == "_layout_adaptor_seq_to_image") {
        if (!is_3d(in)) return {};
        return p4(in.dims[0], in.dims[2], dim_symbol(kSymHeight), dim_symbol(kSymWidth));
    }

    if (type == "_channel_slice") {
        if (!is_4d(in)) return {};
        return p4(in.dims[0], dim_symbol(kSymChannels), in.dims[2], in.dims[3]);
    }

    // 逐元素 / 裸复合 / 激活 / batch_norm / silu：形状透传
    if (type == "_elementwise_add" || type == "composite" || type == "silu" ||
        type == "activation" || type == "batch_norm") {
        return in;
    }

    // 未登记形状规则：秩未知（调用方不得据此写 dims）
    return {};
}

// 由名称/连接收集某节点的数据输入（无 names 时按线性链处理）
std::vector<size_t> data_input_indices(size_t idx, const std::vector<std::string>& names,
                                       const std::vector<Connection>& connections,
                                       bool have_context) {
    std::vector<size_t> out;
    const size_t kGraphInput = static_cast<size_t>(-1);
    if (!have_context) {
        if (idx > 0) out.push_back(idx - 1);   // 旧版线性链
        return out;
    }
    const std::string& self = names[idx];
    // 按 input_index 稳定排序（-1 排最后、同值保持出现序），与 DAGBuilder::get_dependencies 同口径
    std::vector<int> order;
    std::vector<std::string> froms;
    for (const auto& c : connections) {
        if (c.to == self) { order.push_back(c.input_index); froms.push_back(c.from); }
    }
    std::vector<size_t> stable(froms.size());
    for (size_t i = 0; i < froms.size(); ++i) stable[i] = i;
    std::stable_sort(stable.begin(), stable.end(), [&](size_t a, size_t b) {
        const int ia = order[a], ib = order[b];
        if (ia == -1 && ib == -1) return false;
        if (ia == -1) return false;
        if (ib == -1) return true;
        return ia < ib;
    });
    for (size_t k : stable) {
        const std::string& from = froms[k];
        if (from == "input") { out.push_back(kGraphInput); continue; }
        auto it = std::find(names.begin(), names.end(), from);
        if (it == names.end()) continue;   // 非导出的上游：形状未知，跳过
        out.push_back(static_cast<size_t>(it - names.begin()));
    }
    return out;
}

} // namespace

// ==============================================================================
// 属性映射表（覆盖 builtin_registry 注册的全部可导出算子类型）
// ==============================================================================

const std::vector<op_attr_mapping>& op_attr_table() {
    static const std::vector<op_attr_mapping> table = {
        {"conv2d", {
            {"in_channels", attr_kind::int_, attr_source::live, true, "输入通道数（conv weight 的 in）"},
            {"out_channels", attr_kind::int_, attr_source::live, true, "输出通道数（conv weight 的 out）"},
            {"kernel_shape", attr_kind::ints, attr_source::live, true, "[kH,kW]（实现仅正方形核）"},
            {"strides", attr_kind::ints, attr_source::live, true, "[sH,sW]（实现仅等步长）"},
            {"pads", attr_kind::ints, attr_source::live, true, "[pT,pL,pB,pR]（对称补边）"},
            {"dilations", attr_kind::ints, attr_source::live, true, "[1,1]：实现无膨胀卷积"},
            {"groups", attr_kind::int_, attr_source::live, true, "1：实现无分组卷积"},
        }, "仓内 Conv2dOperator 只有单组、无膨胀；dilations/groups 恒等语义如实写出"},
        {"conv_bn_silu", {
            {"in_channels", attr_kind::int_, attr_source::live, true, "融合 conv 的输入通道"},
            {"out_channels", attr_kind::int_, attr_source::live, true, "融合 conv 的输出通道"},
            {"kernel_shape", attr_kind::ints, attr_source::live, true, "[kH,kW]"},
            {"strides", attr_kind::ints, attr_source::live, true, "[sH,sW]"},
            {"pads", attr_kind::ints, attr_source::live, true, "[pT,pL,pB,pR]"},
            {"dilations", attr_kind::ints, attr_source::live, true, "[1,1]"},
            {"groups", attr_kind::int_, attr_source::live, true, "1"},
            {"epsilon", attr_kind::float_, attr_source::live, true, "内部 BN 数值稳定项"},
            {"momentum", attr_kind::float_, attr_source::live, true, "内部 BN running 动量"},
        }, "推理态 conv→BN→SiLU 融合算子；结构取自子链 conv，eps/momentum 取子链 BN"},
        {"batch_norm", {
            {"num_features", attr_kind::int_, attr_source::live, true, "通道数（gamma 元数）"},
            {"epsilon", attr_kind::float_, attr_source::live, true, "数值稳定项"},
            {"momentum", attr_kind::float_, attr_source::live, true, "running 统计动量"},
        }, "running_mean/running_var 走 initializer（op_{i}_bn_{k}_running_*），不进属性"},
        {"dense", {
            {"in_features", attr_kind::int_, attr_source::live, true, "weight 形状 [out,in] 的 in"},
            {"out_features", attr_kind::int_, attr_source::live, true, "weight 形状 [out,in] 的 out"},
            {"axis", attr_kind::int_, attr_source::live, true, "-1：实现恒按最后一维收缩（无配置开关）"},
        }, "实现无 in/out_features 访问器，形状以 weight Parameter 为准"},
        {"max_pool2d", {
            {"kernel_shape", attr_kind::ints, attr_source::live, true, "[kH,kW]"},
            {"strides", attr_kind::ints, attr_source::live, true, "[sH,sW]"},
            {"pads", attr_kind::ints, attr_source::live, true, "[pT,pL,pB,pR]"},
            {"ceil_mode", attr_kind::int_, attr_source::live, true, "0：输出几何恒为 floor 口径"},
        }, "输出几何 derive_out_hw: (H+2p-k)/s+1"},
        {"avg_pool2d", {
            {"kernel_shape", attr_kind::ints, attr_source::live, true, "[kH,kW]"},
            {"strides", attr_kind::ints, attr_source::live, true, "[sH,sW]"},
            {"pads", attr_kind::ints, attr_source::live, true, "[pT,pL,pB,pR]"},
            {"ceil_mode", attr_kind::int_, attr_source::live, true, "0：floor 口径"},
            {"count_include_pad", attr_kind::int_, attr_source::live, true, "0：分母只计窗口内有效元素"},
        }, "AvgPool 分母为窗口内有效元素数（count>0 才除）"},
        {"concat", {
            {"axis", attr_kind::int_, attr_source::live, true, "拼接维（实现配置键为 dim）"},
        }, "ConcatOperator::dim()"},
        {"upsample", {
            {"scale", attr_kind::float_, attr_source::live, true, "放大倍数（scale_factor）"},
            {"mode", attr_kind::string_, attr_source::live, true, "\"nearest\" 等插值模式"},
        }, "结构参数无 setup 通路，构造即定；attribute 取活算子实际值"},
        {"c2f", {
            {"in_channels", attr_kind::int_, attr_source::live, true, "cv1 输入通道"},
            {"out_channels", attr_kind::int_, attr_source::live, true, "cv2 输出通道"},
            {"n", attr_kind::int_, attr_source::live, true, "Bottleneck 重复数（子链 conv 数 2n+2）"},
            {"shortcut", attr_kind::int_, attr_source::config, false, "1/0：bottleneck 残差开关（活算子无访问器）"},
        }, "子链 = cv1 + n×Bottleneck + cv2；shortcut 需 config 上下文"},
        {"sppf", {
            {"in_channels", attr_kind::int_, attr_source::live, true, "cv1 输入通道"},
            {"mid_channels", attr_kind::int_, attr_source::live, true, "cv1 输出 / cv2 输入基数"},
            {"out_channels", attr_kind::int_, attr_source::live, true, "cv2 输出通道"},
            {"kernel_shape", attr_kind::ints, attr_source::live, true, "串行 MaxPool 核形状"},
            {"strides", attr_kind::ints, attr_source::live, true, "MaxPool 步长（仓内恒 1）"},
            {"pads", attr_kind::ints, attr_source::live, true, "MaxPool 对称补边"},
        }, "子链 = cv1 + mp×3 + cv2；池化几何取内部首个池化子算子"},
        {"detect_head", {
            {"num_classes", attr_kind::int_, attr_source::live, true, "类别数（resolved nc）"},
            {"reg_max", attr_kind::int_, attr_source::live, true, "DFL 分布上限"},
            {"num_scales", attr_kind::int_, attr_source::live, true, "输入尺度数"},
            {"in_channels_list", attr_kind::ints, attr_source::live, true, "逐尺度输入通道"},
            {"branch_depth", attr_kind::int_, attr_source::live, true, "1=单层1x1 / 3=官方三层分支"},
            {"strides", attr_kind::ints, attr_source::config, false, "逐尺度步长（活算子无访问器）"},
            {"block_order", attr_kind::string_, attr_source::config, false, "raw 块顺序 cls_first/reg_first"},
        }, "branch_depth 由每头参数数（2/10）反推；strides/block_order 需 config 上下文"},
        {"attention", {
            {"embed_dim", attr_kind::int_, attr_source::live, true, "嵌入维 E"},
            {"num_heads", attr_kind::int_, attr_source::live, true, "头数"},
            {"head_dim", attr_kind::int_, attr_source::live, true, "每头维度 E/heads"},
        }, "sequence 布局锚点算子"},
        {"silu", {}, "无结构超参（仅通用 layout）"},
        {"activation", {
            {"activation", attr_kind::string_, attr_source::live, true,
             "\"relu\"/\"sigmoid\"/\"tanh\"/\"leaky_relu\"（ActivationOperator 的具体种类）"},
            {"alpha", attr_kind::float_, attr_source::config, false,
             "负斜率（仅 leaky_relu；活算子无访问器）"},
        }, "ActivationOperator::type() 恒为 \"activation\"，具体激活种类经 activation 属性自描述"},
        {"composite", {
            {"sub_operator_count", attr_kind::int_, attr_source::live, true, "容器内子算子个数"},
        }, "裸 CompositeOperator 容器（无自身结构超参）"},
        {"_layout_adaptor_image_to_seq", {
            {"kind", attr_kind::string_, attr_source::live, true, "\"image_to_seq\""},
        }, "DAGBuilder 自动插入的布局桥接"},
        {"_layout_adaptor_seq_to_image", {
            {"kind", attr_kind::string_, attr_source::live, true, "\"seq_to_image\""},
        }, "DAGBuilder 自动插入的布局桥接"},
        {"_channel_slice", {}, "内部原语：切片参数每次 set_slice 下发，不进属性"},
        {"_elementwise_add", {}, "内部原语：无状态，不进属性"},
    };
    return table;
}

const op_attr_mapping* find_op_attr_mapping(const std::string& op_type) {
    const auto& table = op_attr_table();
    for (const auto& m : table) {
        if (op_type == m.op_type) return &m;
    }
    return nullptr;
}

// ==============================================================================
// 属性采集
// ==============================================================================

mylib::result<std::vector<parser::onnx::attribute>>
collect_attributes(OperatorBase& op, attr_context& ctx) {
    const std::string type = op.type();
    const op_attr_mapping* mapping = find_op_attr_mapping(type);
    if (!mapping) {
        return mylib::result<std::vector<parser::onnx::attribute>>::failure(
            mylib::error_code::unsupported,
            "onnx_selfdesc: 算子类型未登记属性映射表，拒绝静默导出空属性: " + type +
            "（请先在 versioning/onnx/onnx_selfdesc.cpp 的 op_attr_table() 登记其属性集）");
    }

    std::map<std::string, parser::onnx::attribute> got;
    // 通用属性：布局（所有节点必写，保证节点至少有一条自描述属性）
    got[kLayoutAttrName] = make_string_attr(kLayoutAttrName, layout_name(op.layout()));

    auto body = collect_body(op, type, ctx, got);
    if (!body.ok()) return mylib::result<std::vector<parser::onnx::attribute>>::failure(
        body.error(), body.message());

    std::vector<parser::onnx::attribute> out;
    out.reserve(mapping->attrs.size() + 1);
    out.push_back(got.at(kLayoutAttrName));
    for (const auto& spec : mapping->attrs) {
        auto it = got.find(spec.name);
        if (it == got.end()) {
            if (spec.required) {
                return mylib::result<std::vector<parser::onnx::attribute>>::failure(
                    mylib::error_code::serialization_error,
                    "onnx_selfdesc: 必填属性缺失（op_type=" + type + " attribute=" +
                    spec.name + "）");
            }
            ctx.omitted.push_back(spec.name);
            continue;
        }
        out.push_back(it->second);
    }
    return mylib::result<std::vector<parser::onnx::attribute>>::success(std::move(out));
}

// ==============================================================================
// 图输入/输出维度推断
// ==============================================================================

shape_hint shape_from_dims(const std::vector<int64_t>& dims) {
    shape_hint s;
    s.dims.reserve(dims.size());
    for (int64_t d : dims) {
        if (d > 0) s.dims.push_back(dim_value(d));
        else s.dims.push_back(dim_symbol("dynamic"));   // <=0 视为符号维度
    }
    return s;
}

size_t first_op_in_channels(const std::shared_ptr<OperatorBase>& op) {
    if (!op) return 0;
    const std::string type = op->type();
    if (type == "conv2d") {
        conv_geom g;
        if (conv_geom_of(*op, g)) return g.in_channels;
        return 0;
    }
    if (type == "conv_bn_silu" || type == "c2f" || type == "sppf") {
        auto convs = sub_convs(*op);
        if (!convs.empty()) return convs.front()->get_in_channels();
        return 0;
    }
    if (type == "batch_norm") {
        const auto& params = op->parameters();
        return params.empty() ? 0 : param_elements(params[0]);
    }
    if (type == "dense") {
        const auto dims = param_dims(*op, 0);
        return dims.size() == 2 && dims[1] > 0 ? static_cast<size_t>(dims[1]) : 0;
    }
    if (type == "attention") {
        auto* at = dynamic_cast<operators::AttentionOperator*>(op.get());
        return at ? at->embed_dim() : 0;
    }
    return 0;
}

shape_hint infer_graph_input_shape(const std::vector<std::shared_ptr<OperatorBase>>& ops,
                                   const NetworkConfig* config) {
    shape_hint out;
    if (ops.empty() || !ops.front()) return out;   // 秩未知：保持旧行为（不写 shape）

    const std::string type = ops.front()->type();
    const size_t channels = first_op_in_channels(ops.front());

    if (type == "dense") {
        out.dims = {dim_value(1),
                    channels ? dim_value(static_cast<int64_t>(channels))
                             : dim_symbol("in_features")};
        return out;
    }
    if (type == "attention") {
        out.dims = {dim_value(1), dim_symbol("sequence_length"),
                    channels ? dim_value(static_cast<int64_t>(channels))
                             : dim_symbol("embed_dim")};
        return out;
    }

    // image 布局：4D [N, C, H, W]
    const int img_size = config ? config->dataset.img_size : 0;
    dim_desc h = img_size > 0 ? dim_value(img_size) : dim_symbol(kSymHeight);
    dim_desc w = img_size > 0 ? dim_value(img_size) : dim_symbol(kSymWidth);
    out.dims = {dim_value(1),
                channels ? dim_value(static_cast<int64_t>(channels))
                         : dim_symbol("in_channels"),
                h, w};
    return out;
}

mylib::result<std::vector<shape_hint>> infer_graph_shapes(
    const std::vector<std::shared_ptr<OperatorBase>>& ops,
    const std::vector<std::string>& names,
    const std::vector<Connection>& connections,
    const shape_hint& graph_input,
    const NetworkConfig* /*config*/) {
    std::vector<shape_hint> hints(ops.size());
    const bool have_context = names.size() == ops.size() && !names.empty();

    for (size_t i = 0; i < ops.size(); ++i) {
        if (!ops[i]) continue;
        std::vector<shape_hint> data_inputs;
        if (have_context) {
            for (size_t src : data_input_indices(i, names, connections, true)) {
                if (src == static_cast<size_t>(-1)) data_inputs.push_back(graph_input);
                else if (src < i) data_inputs.push_back(hints[src]);
                else return mylib::result<std::vector<shape_hint>>::failure(
                    mylib::error_code::invalid_argument,
                    "onnx_selfdesc: 连接引用了非前序节点（op_" + std::to_string(i) +
                    " ← " + names[src] + "），无法做形状传播");
            }
        } else if (i > 0) {
            data_inputs.push_back(hints[i - 1]);   // 旧版线性链
        } else {
            data_inputs.push_back(graph_input);    // 线性链首节点吃图输入
        }
        if (data_inputs.empty() && have_context) data_inputs.push_back(graph_input);
        hints[i] = infer_node_shape(*ops[i], ops[i]->type(), data_inputs);
    }
    return mylib::result<std::vector<shape_hint>>::success(std::move(hints));
}

parser::onnx::value_info make_value_info(const std::string& name,
                                         const shape_hint& shape,
                                         int32_t elem_type) {
    parser::onnx::value_info vi;
    vi.name = name;
    vi.type = std::make_shared<parser::onnx::type_proto>();
    vi.type->tensor = std::make_shared<parser::onnx::type_tensor>();
    vi.type->tensor->elem_type = elem_type;
    for (const auto& d : shape.dims) {
        parser::onnx::shape_dimension sd;
        if (d.known) {
            sd.dim_value = d.value;
            sd.dim_value_set = true;
        } else if (!d.param.empty()) {
            sd.dim_param = d.param;
        } else {
            sd.dim_param = "dynamic";
        }
        vi.type->tensor->shape.dim.push_back(std::move(sd));
    }
    return vi;
}

} // namespace AI::neural_network::versioning::onnx
