// graph_ir.cpp - 标准算子图中间表示 + 内部算子 ⇄ 标准算子映射表实现
//
// 全部逻辑都是「纯 IR 变换」：不读算子、不碰 GPU、不调用 forward。
// 算子相关的取值在 standard_exporter.cpp；本文件只负责「规则 + 载体 + 校验」。

#include "AI/neural_network/versioning/onnx/graph_ir.h"

#include "parser/onnx/onnx_writer.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace AI::neural_network::versioning::onnx {

namespace {

mylib::result<void> fail(mylib::error_code code, const std::string& msg) {
    return mylib::result<void>::failure(code, msg);
}

// 把标准算子名追加 n 次（展开序列的构造小工具）
void push_n(std::vector<std::string>& seq, const char* op, size_t n) {
    for (size_t i = 0; i < n; ++i) seq.emplace_back(op);
}

// CBS（conv → batch_norm → silu）的展开序列
void push_cbs(std::vector<std::string>& seq) {
    seq.emplace_back("Conv");
    seq.emplace_back("BatchNormalization");
    seq.emplace_back("Sigmoid");
    seq.emplace_back("Mul");
}

} // namespace

// ==============================================================================
// 命名规范
// ==============================================================================

namespace std_naming {

std::string tensor(const std::string& scope, const char* role, size_t index) {
    std::string out = scope;
    out.push_back('.');
    out += (role ? role : "t");
    if (index != kNoIndex) out += std::to_string(index);
    return out;
}

} // namespace std_naming

// ==============================================================================
// std_graph 便捷查询
// ==============================================================================

std_tensor make_float_tensor(const std::string& name, std::vector<int64_t> dims,
                             std::vector<float> values) {
    std_tensor t;
    t.name = name;
    t.dims = std::move(dims);
    t.data_type = static_cast<int32_t>(parser::onnx::data_type::float_);
    t.values = std::move(values);
    return t;
}

std_tensor make_int64_tensor(const std::string& name, std::vector<int64_t> dims,
                             std::vector<int64_t> values) {
    std_tensor t;
    t.name = name;
    t.dims = std::move(dims);
    t.data_type = static_cast<int32_t>(parser::onnx::data_type::int64);
    t.int_values = std::move(values);
    return t;
}

const std_tensor* std_graph::find_initializer(const std::string& name) const {
    for (const auto& t : initializers) {
        if (t.name == name) return &t;
    }
    return nullptr;
}

size_t std_graph::initializer_element_count() const {
    size_t total = 0;
    for (const auto& t : initializers) total += t.element_count();
    return total;
}

std::map<std::string, size_t> std_graph::op_histogram() const {
    std::map<std::string, size_t> hist;
    for (const auto& n : nodes) ++hist[n.op_type];
    return hist;
}

// ==============================================================================
// 图级自证（拓扑序 + 单产者 + 引用完整性 + 输出可得）
// ==============================================================================

mylib::result<void> validate_standard_graph(const std_graph& g) {
    // 张量 → 产者（-1 = 图输入 / 初始值）
    std::map<std::string, int64_t> producer;
    for (const auto& vi : g.inputs) {
        if (vi.name.empty()) return fail(mylib::error_code::invalid_argument,
                                         "graph_ir: 图输入名为空");
        auto ins = producer.emplace(vi.name, static_cast<int64_t>(-1));
        if (!ins.second) {
            return fail(mylib::error_code::invalid_argument,
                        "graph_ir: 图输入重名: " + vi.name);
        }
    }
    for (const auto& t : g.initializers) {
        if (t.name.empty()) return fail(mylib::error_code::invalid_argument,
                                        "graph_ir: 初始值名为空");
        if (t.element_count() != t.payload_size()) {
            return fail(mylib::error_code::invalid_argument,
                        "graph_ir: 初始值元素数与 dims 不符: " + t.name + "（dims 元素 " +
                        std::to_string(t.element_count()) + " / 数据 " +
                        std::to_string(t.payload_size()) + "）");
        }
        auto ins = producer.emplace(t.name, static_cast<int64_t>(-1));
        if (!ins.second) {
            return fail(mylib::error_code::invalid_argument,
                        "graph_ir: 初始值/图输入重名: " + t.name);
        }
    }

    if (g.nodes.empty()) return fail(mylib::error_code::invalid_argument,
                                     "graph_ir: 标准图没有任何节点");

    for (size_t i = 0; i < g.nodes.size(); ++i) {
        const auto& n = g.nodes[i];
        const int64_t self = static_cast<int64_t>(i);
        if (n.op_type.empty()) {
            return fail(mylib::error_code::invalid_argument,
                        "graph_ir: 节点算子名为空（node #" + std::to_string(i) + "）");
        }
        if (n.outputs.empty()) {
            return fail(mylib::error_code::invalid_argument,
                        "graph_ir: 节点无输出（" + n.op_type + " #" + std::to_string(i) + "）");
        }
        for (const auto& out : n.outputs) {
            if (out.empty()) {
                return fail(mylib::error_code::invalid_argument,
                            "graph_ir: 节点输出名为空（" + n.op_type + "）");
            }
            auto ins = producer.emplace(out, self);
            if (!ins.second) {
                return fail(mylib::error_code::invalid_argument,
                            "graph_ir: 张量被重复生产（" + out + "，节点 #" +
                            std::to_string(i) + " 与 #" +
                            std::to_string(ins.first->second) + "）——标准图必须单产者");
            }
        }
        // 输入引用必须在**本节点之前**可得（拓扑有序的充要条件）
        for (const auto& in : n.inputs) {
            if (in.empty()) continue;   // 可选入参缺省
            auto it = producer.find(in);
            if (it == producer.end()) {
                return fail(mylib::error_code::invalid_argument,
                            "graph_ir: 节点引用了尚不可得的张量（" + in + " ← " + n.op_type +
                            "，节点 #" + std::to_string(i) + "）——标准图必须拓扑有序");
            }
            if (it->second >= self) {
                return fail(mylib::error_code::invalid_argument,
                            "graph_ir: 边的源节点不早于汇节点（" + in + " 由节点 #" +
                            std::to_string(it->second) + " 产出，被节点 #" +
                            std::to_string(i) + " 消费）——标准图必须拓扑有序");
            }
        }
    }

    if (g.outputs.empty()) return fail(mylib::error_code::invalid_argument,
                                       "graph_ir: 标准图没有声明输出");
    for (const auto& vi : g.outputs) {
        auto it = producer.find(vi.name);
        if (it == producer.end()) {
            return fail(mylib::error_code::invalid_argument,
                        "graph_ir: 声明了不存在的图输出: " + vi.name);
        }
    }
    return mylib::result<void>::success();
}

// ==============================================================================
// IR → parser::onnx::model
// ==============================================================================

parser::onnx::model to_onnx_model(const std_graph& g) {
    parser::onnx::model m;
    m.ir_version = 7;
    m.ir_version_set = true;
    m.producer_name = "mylib_neural_network";

    // 纯标准域：标准算子的 domain 为空，所以只登记默认 opset（不写 mylib 自定义域）
    parser::onnx::operator_set_id std_opset;
    std_opset.domain = "";
    std_opset.version = 13;
    std_opset.version_set = true;
    m.opset_import.push_back(std_opset);

    m.metadata_props = g.metadata;

    auto gr = std::make_shared<parser::onnx::graph>();
    gr->name = g.name;

    for (const auto& n : g.nodes) {
        auto pn = std::make_shared<parser::onnx::node>();
        pn->name = n.name;
        pn->op_type = n.op_type;
        pn->input = n.inputs;
        pn->output = n.outputs;
        pn->attribute = n.attributes;
        // domain 留空 = 标准 ONNX 域
        gr->node.push_back(std::move(pn));
    }

    for (const auto& t : g.initializers) {
        parser::onnx::tensor ten;
        ten.name = t.name;
        ten.dims = t.dims;
        if (t.data_type == static_cast<int32_t>(parser::onnx::data_type::int64)) {
            ten.data_type = static_cast<int32_t>(parser::onnx::data_type::int64);
            ten.int64_data = t.int_values;
        } else {
            ten.data_type = static_cast<int32_t>(parser::onnx::data_type::float_);
            if (!t.values.empty()) {
                ten.has_raw = true;
                ten.raw_data.resize(t.values.size() * sizeof(float));
                std::memcpy(ten.raw_data.data(), t.values.data(),
                            t.values.size() * sizeof(float));
            }
        }
        gr->initializer.push_back(std::move(ten));
    }

    gr->input = g.inputs;
    gr->output = g.outputs;
    m.graph = gr;
    return m;
}

mylib::result<void> write_standard_graph(const std_graph& g, const std::string& path) {
    auto ok = validate_standard_graph(g);
    if (!ok.ok()) {
        return fail(mylib::error_code::serialization_error,
                    "graph_ir: 标准图自证失败，拒绝落盘: " + ok.message());
    }
    const parser::onnx::model m = to_onnx_model(g);
    auto w = parser::onnx::to_file(m, path);
    if (!w.ok()) {
        return fail(mylib::error_code::serialization_error,
                    "graph_ir: 标准图写出失败: " + w.error_string());
    }
    return mylib::result<void>::success();
}

// ==============================================================================
// 内部算子 ⇄ 标准算子映射表
// ==============================================================================

const char* config_requirement_name(config_requirement r) {
    switch (r) {
        case config_requirement::never: return "never";
        case config_requirement::always: return "always";
        case config_requirement::activation_leaky: return "activation_leaky";
    }
    return "unknown";
}

const std::vector<op_expand_rule>& op_expand_table() {
    static const std::vector<op_expand_rule> table = {
        // ── 一对一：属性直译 ──
        {"conv2d", expand_form::direct, "Conv", config_requirement::never, true,
         "Conv，权重库内 [O,I*K*K] 重排为标准 [O,I,K,K] + 偏置 [O]；"
         "kernel_shape/strides/pads 取自活算子；dilations 恒 {1,1}、group 恒 1"
         "（活算子 Conv2dOperator 没有这两个字段，库内不支持膨胀/分组卷积）"},
        {"batch_norm", expand_form::direct, "BatchNormalization", config_requirement::never, true,
         "BatchNormalization(scale=γ, B=β, mean=running_mean, var=running_var)；"
         "epsilon/momentum 取自活算子（恒等 BN 约定见 bn_identity_*）"},
        {"max_pool2d", expand_form::direct, "MaxPool", config_requirement::never, true,
         "MaxPool，kernel_shape/strides/pads/ceil_mode=0 直译"},
        {"avg_pool2d", expand_form::direct, "AveragePool", config_requirement::never, true,
         "AveragePool，另带 count_include_pad=0（分母只计窗口内有效元素）"},
        {"concat", expand_form::direct, "Concat", config_requirement::never, true,
         "Concat，axis 取活算子 dim()；全部数据输入按序成为节点输入"},
        {"upsample", expand_form::direct, "Resize", config_requirement::never, true,
         "Resize（opset 13：X, roi=\"\", scales），mode 取活算子、坐标变换 asymmetric"},
        {"dense", expand_form::direct, "Gemm", config_requirement::never, true,
         "Gemm(transB=1, alpha=1, beta=1)：库内 weight [out,in] 恰为 B 的标准形状"},
        {"_elementwise_add", expand_form::direct, "Add", config_requirement::never, true,
         "Add（内部两输入原语，逐元素相加）"},
        // ── 激活 ──
        {"silu", expand_form::silu_pair, "Sigmoid,Mul", config_requirement::never, true,
         "SiLU = x·σ(x)：Sigmoid 得 σ(x)，再与原输入 Mul"},
        {"activation", expand_form::direct, "Relu,Sigmoid,Tanh,LeakyRelu",
         config_requirement::activation_leaky, true,
         "按 activation 属性（relu/sigmoid/tanh/leaky_relu）直译为同名标准算子；"
         "relu/sigmoid/tanh 无需 config，只有 leaky_relu 的 alpha 必须取同名 config 的 "
         "negative_slope（活算子无访问器），缺失即拒绝"},
        // ── 复合算子展开 ──
        {"conv_bn_silu", expand_form::conv_bn_silu, "Conv,BatchNormalization,Sigmoid,Mul",
         config_requirement::never, true,
         "Conv → BatchNormalization → Sigmoid → Mul（推理态融合前向的标准等价展开）"},
        {"c2f", expand_form::c2f,
         "Conv,BatchNormalization,Sigmoid,Mul,Split,Concat,Add", config_requirement::always, true,
         "cv1 CBS → Split(2) → n×[Bottleneck CBS×2 (+Add)] → Concat((n+2)×hidden) → cv2 CBS；"
         "shortcut 活算子无访问器，必须由同名 OperatorConfig 提供"},
        {"sppf", expand_form::sppf, "Conv,BatchNormalization,Sigmoid,Mul,MaxPool,Concat",
         config_requirement::never, true,
         "cv1 CBS → MaxPool×3 串行（kernel=k, stride=1, pad=k/2）→ Concat(x0..x3) → cv2 CBS"},
        {"detect_head", expand_form::detect_head,
         "Conv,BatchNormalization,Sigmoid,Mul,Reshape,Transpose,Softmax,Concat",
         config_requirement::never, true,
         "三尺度 cls/reg 分支（depth=1 单层 1x1；depth=3 为 CBS×2+1x1）→ 逐尺度 DFL "
         "（Reshape/Transpose/Softmax/Conv(anchor 0..reg_max-1)/Reshape）+ cls Sigmoid → "
         "三次 Concat 成 output0 [N, 4+nc, Σanchors]（官方语义；与融合图 raw 输出不同值）"},
        // ── 明确不支持（确定性报错，不许静默丢弃）──
        {"attention", expand_form::unsupported, "", config_requirement::never, false,
         "多头注意力尚未登记标准展开规则（需 MatMul/Softmax/Reshape 多段子图）；"
         "导出标准图时返回 unsupported"},
        {"composite", expand_form::unsupported, "", config_requirement::never, false,
         "裸 CompositeOperator 容器无自描述语义（不知道按序链式还是分支），拒绝展开"},
        {"_channel_slice", expand_form::unsupported, "", config_requirement::never, false,
         "切片区间由 forward 期 set_slice 下发、不在算子状态里，无法静态写出 Slice 参数"},
        {"_layout_adaptor_image_to_seq", expand_form::unsupported, "",
         config_requirement::never, false,
         "Reshape 需要上游通道数 C，活算子不保存该值；本轮拒绝展开而非猜形状"},
        {"_layout_adaptor_seq_to_image", expand_form::unsupported, "",
         config_requirement::never, false,
         "Reshape 需要目标 H/W，活算子不保存该值；本轮拒绝展开而非猜形状"},
    };
    return table;
}

const op_expand_rule* find_op_expand_rule(const std::string& op_type) {
    for (const auto& r : op_expand_table()) {
        if (op_type == r.op_type) return &r;
    }
    return nullptr;
}

bool expand_needs_config(const op_expand_rule& rule, activation_kind kind) {
    switch (rule.required_config) {
        case config_requirement::never: return false;
        case config_requirement::always: return true;
        case config_requirement::activation_leaky:
            return kind == activation_kind::leaky_relu;
    }
    return false;
}

bool expand_needs_config(const std::string& op_type, activation_kind kind) {
    const op_expand_rule* rule = find_op_expand_rule(op_type);
    return rule ? expand_needs_config(*rule, kind) : false;
}

// ==============================================================================
// 允许的标准算子集合
// ==============================================================================

const std::vector<std::string>& allowed_std_ops() {
    // 两源并集（见头文件注释）：左边是本模块展开会用到的，右边是仓内真实
    // yolov8n.onnx 实测出现而本模块不产出（官方 exporter 的 Constant/Shape/Gather/
    // Slice/Sub/Div 等网格生成段）——对拍时两侧直方图都必须落在本集合内。
    static const std::vector<std::string> ops = {
        // 本模块展开产出
        "Add", "AveragePool", "BatchNormalization", "Concat", "Conv", "Gemm",
        "LeakyRelu", "MaxPool", "Mul", "Relu", "Reshape", "Resize", "Sigmoid",
        "Softmax", "Split", "Tanh", "Transpose",
        // 官方导出实测出现（本模块不产出）
        "Constant", "Div", "Gather", "Shape", "Slice", "Sub",
    };
    return ops;
}

bool is_allowed_std_op(const std::string& op_type) {
    const auto& ops = allowed_std_ops();
    return std::find(ops.begin(), ops.end(), op_type) != ops.end();
}

// ==============================================================================
// 展开序列（导出与识别共用的唯一规则）
// ==============================================================================

const char* std_op_of_activation(activation_kind kind) {
    switch (kind) {
        case activation_kind::relu: return "Relu";
        case activation_kind::sigmoid: return "Sigmoid";
        case activation_kind::tanh: return "Tanh";
        case activation_kind::leaky_relu: return "LeakyRelu";
        case activation_kind::none:
        default: return nullptr;
    }
}

mylib::result<std::vector<std::string>>
expand_sequence(const std::string& op_type, const expand_shape& shape) {
    const op_expand_rule* rule = find_op_expand_rule(op_type);
    if (!rule) {
        return mylib::result<std::vector<std::string>>::failure(
            mylib::error_code::unsupported,
            "graph_ir: 内部算子类型未登记标准展开规则: " + op_type +
            "（请先在 versioning/onnx/graph_ir.cpp 的 op_expand_table() 登记）");
    }

    std::vector<std::string> seq;
    switch (rule->form) {
        case expand_form::direct: {
            if (op_type == "activation") {
                const char* std_op = std_op_of_activation(
                    static_cast<activation_kind>(shape.activation));
                if (!std_op) {
                    return mylib::result<std::vector<std::string>>::failure(
                        mylib::error_code::invalid_argument,
                        "graph_ir: activation 的具体种类未定（shape.activation=" +
                        std::to_string(shape.activation) + "），无法确定标准算子");
                }
                seq.emplace_back(std_op);
                break;
            }
            // 其余 direct 类型：标准算子名 = 登记表 std_ops 的首项
            const std::string first = rule->std_ops ? std::string(rule->std_ops) : std::string();
            const size_t comma = first.find(',');
            seq.push_back(comma == std::string::npos ? first : first.substr(0, comma));
            break;
        }
        case expand_form::silu_pair:
            seq.emplace_back("Sigmoid");
            seq.emplace_back("Mul");
            break;
        case expand_form::conv_bn_silu:
            push_cbs(seq);
            break;
        case expand_form::internal_primitive:
            seq.emplace_back("Add");
            break;
        case expand_form::c2f: {
            // cv1
            push_cbs(seq);
            // chunk(2)
            seq.emplace_back("Split");
            // n 个 Bottleneck（各 2 个 CBS，shortcut 时每个后接 Add）
            for (size_t j = 0; j < shape.blocks; ++j) {
                push_cbs(seq);
                push_cbs(seq);
                if (shape.shortcut) seq.emplace_back("Add");
            }
            // cat
            seq.emplace_back("Concat");
            // cv2
            push_cbs(seq);
            break;
        }
        case expand_form::sppf:
            push_cbs(seq);            // cv1
            push_n(seq, "MaxPool", 3); // mp1/mp2/mp3
            seq.emplace_back("Concat"); // cat(x0..x3)
            push_cbs(seq);            // cv2
            break;
        case expand_form::detect_head: {
            if (shape.scales == 0) {
                return mylib::result<std::vector<std::string>>::failure(
                    mylib::error_code::invalid_argument,
                    "graph_ir: detect_head 展开需要 scales ≥ 1");
            }
            if (shape.branch_depth != 1 && shape.branch_depth != 3) {
                return mylib::result<std::vector<std::string>>::failure(
                    mylib::error_code::invalid_argument,
                    "graph_ir: detect_head 的 branch_depth 只支持 1/3（实际 " +
                    std::to_string(shape.branch_depth) + "）");
            }
            // 逐尺度：先 cls 分支后 reg 分支
            for (size_t s = 0; s < shape.scales; ++s) {
                for (int branch = 0; branch < 2; ++branch) {
                    if (shape.branch_depth == 1) {
                        seq.emplace_back("Conv");   // 单层 1x1
                    } else {
                        push_cbs(seq);              // CBS 3x3
                        push_cbs(seq);              // CBS 3x3
                        seq.emplace_back("Conv");   // 末层 1x1（无激活）
                    }
                }
            }
            // 逐尺度展平（reg → [0,4*reg_max,-1]；cls → [0,nc,-1]）
            push_n(seq, "Reshape", shape.scales * 2);
            // reg 跨尺度拼接 → **单份** DFL（与官方一致：先拼再 DFL，故 Conv 只有一份）
            seq.emplace_back("Concat");      // reg 跨尺度
            seq.emplace_back("Reshape");     // [N,4*reg_max,ΣHW] → [N,4,reg_max,-1]
            seq.emplace_back("Transpose");   // → [N,reg_max,4,-1]
            seq.emplace_back("Softmax");     // 沿 reg_max 归一
            seq.emplace_back("Conv");        // 1x1，权重 = arange(0..reg_max-1)
            seq.emplace_back("Reshape");     // → [N,4,-1]（dbox）
            // cls 跨尺度拼接 → Sigmoid
            seq.emplace_back("Concat");      // cls 跨尺度
            seq.emplace_back("Sigmoid");     // cls 概率
            seq.emplace_back("Concat");      // [dbox ; cls] → output0 [N,4+nc,ΣHW]
            break;
        }
        case expand_form::unsupported:
        default:
            return mylib::result<std::vector<std::string>>::failure(
                mylib::error_code::unsupported,
                "graph_ir: 内部算子类型不支持标准图展开: " + op_type +
                (rule->note ? ("（" + std::string(rule->note) + "）") : std::string()));
    }
    return mylib::result<std::vector<std::string>>::success(std::move(seq));
}

// ==============================================================================
// BN 恒等化
// ==============================================================================

float bn_identity_gamma(float eps) { return std::sqrt(1.0f + eps); }

std::vector<float> bn_identity_scale(size_t c, float eps) {
    return std::vector<float>(c, bn_identity_gamma(eps));
}

std::vector<float> bn_zeros(size_t c) { return std::vector<float>(c, 0.0f); }

std::vector<float> bn_ones(size_t c) { return std::vector<float>(c, 1.0f); }

bool is_identity_bn(const std::vector<float>& scale, const std::vector<float>& shift,
                    const std::vector<float>& mean, const std::vector<float>& var,
                    float eps, float tol) {
    if (scale.empty() || scale.size() != shift.size() || scale.size() != mean.size() ||
        scale.size() != var.size()) {
        return false;
    }
    const float gamma = bn_identity_gamma(eps);
    for (size_t i = 0; i < scale.size(); ++i) {
        if (std::fabs(scale[i] - gamma) > tol) return false;
        if (std::fabs(shift[i]) > tol) return false;
        if (std::fabs(mean[i]) > tol) return false;
        if (std::fabs(var[i] - 1.0f) > tol) return false;
    }
    return true;
}

// ==============================================================================
// 卷积权重布局重排
// ==============================================================================

mylib::result<std::vector<float>> conv_weight_to_onnx(const std::vector<float>& lib_vals,
                                                      size_t out_c, size_t in_c, size_t k) {
    const size_t expect = out_c * in_c * k * k;
    if (out_c == 0 || in_c == 0 || k == 0 || lib_vals.size() != expect) {
        return mylib::result<std::vector<float>>::failure(
            mylib::error_code::invalid_argument,
            "graph_ir: 卷积权重元素数不符（[O,I,K,K]=" + std::to_string(out_c) + "×" +
            std::to_string(in_c) + "×" + std::to_string(k) + "×" + std::to_string(k) +
            "，实际 " + std::to_string(lib_vals.size()) + "）");
    }
    std::vector<float> out(expect);
    // 库内 [O, I*K*K] 的行序 = im2col 行序 (c*K + kh)*K + kw，与标准 OIHW 连续序一致；
    // 这里逐下标显式搬运（若将来库内布局改动，本函数必须同步，抽样逐位对拍会立刻变红）
    const size_t plane = in_c * k * k;
    for (size_t o = 0; o < out_c; ++o) {
        for (size_t c = 0; c < in_c; ++c) {
            for (size_t kh = 0; kh < k; ++kh) {
                for (size_t kw = 0; kw < k; ++kw) {
                    out[((o * in_c + c) * k + kh) * k + kw] =
                        lib_vals[o * plane + ((c * k + kh) * k + kw)];
                }
            }
        }
    }
    return mylib::result<std::vector<float>>::success(std::move(out));
}

mylib::result<std::vector<float>> conv_weight_from_onnx(const std::vector<float>& onnx_vals,
                                                        size_t out_c, size_t in_c, size_t k) {
    const size_t expect = out_c * in_c * k * k;
    if (out_c == 0 || in_c == 0 || k == 0 || onnx_vals.size() != expect) {
        return mylib::result<std::vector<float>>::failure(
            mylib::error_code::invalid_argument,
            "graph_ir: 标准卷积权重元素数不符（[O,I,K,K]=" + std::to_string(expect) +
            "，实际 " + std::to_string(onnx_vals.size()) + "）");
    }
    std::vector<float> out(expect);
    const size_t plane = in_c * k * k;
    for (size_t o = 0; o < out_c; ++o) {
        for (size_t c = 0; c < in_c; ++c) {
            for (size_t kh = 0; kh < k; ++kh) {
                for (size_t kw = 0; kw < k; ++kw) {
                    out[o * plane + ((c * k + kh) * k + kw)] =
                        onnx_vals[((o * in_c + c) * k + kh) * k + kw];
                }
            }
        }
    }
    return mylib::result<std::vector<float>>::success(std::move(out));
}

std::vector<float> dfl_anchor(size_t reg_max) {
    std::vector<float> out(reg_max);
    for (size_t i = 0; i < reg_max; ++i) out[i] = static_cast<float>(i);
    return out;
}

// ==============================================================================
// 识别方向（T3）：结构形状常量 + 序列自证（与导出侧同一套，见 graph_ir.h 该段注释）
// ==============================================================================

std::vector<int64_t> detect_reg_flat_shape(size_t reg_max) {
    return {0, static_cast<int64_t>(reg_max * kDflSides), -1};
}

std::vector<int64_t> detect_cls_flat_shape(size_t num_classes) {
    return {0, static_cast<int64_t>(num_classes), -1};
}

std::vector<int64_t> dfl_reshape_in_shape(size_t reg_max) {
    return {0, static_cast<int64_t>(kDflSides), static_cast<int64_t>(reg_max), -1};
}

std::vector<int64_t> dfl_reshape_out_shape() {
    return {0, static_cast<int64_t>(kDflSides), -1};
}

std::vector<int64_t> upsample_scales(size_t factor) {
    return {1, 1, static_cast<int64_t>(factor), static_cast<int64_t>(factor)};
}

std::vector<int64_t> pose_kpt_flat_shape(size_t kpt_channels) {
    return {0, static_cast<int64_t>(kpt_channels), -1};
}

std::vector<int64_t> pose_kpt_mid_shape(size_t kpt_points) {
    return {0, static_cast<int64_t>(kpt_points), 3, -1};
}

pose_kpt_slice_spec pose_kpt_xy_slice() {
    return {{0}, {2}, {2}, {1}};
}

pose_kpt_slice_spec pose_kpt_vis_slice() {
    return {{2}, {3}, {2}, {1}};
}

std::vector<float> pose_anchor_grid(
    const std::vector<std::pair<size_t, size_t>>& scale_hw) {
    std::size_t anchors = 0;
    for (const auto& hw : scale_hw) anchors += hw.first * hw.second;
    std::vector<float> out(2 * anchors, 0.0f);
    std::size_t off = 0;
    for (const auto& hw : scale_hw) {
        const size_t h = hw.first;
        const size_t w = hw.second;
        for (size_t j = 0; j < h * w; ++j) {
            out[off + j] = static_cast<float>(j % w);
            out[anchors + off + j] = static_cast<float>(j / w);
        }
        off += h * w;
    }
    return out;
}

std::vector<float> pose_stride_values(
    const std::vector<int>& strides,
    const std::vector<std::pair<size_t, size_t>>& scale_hw) {
    std::vector<float> out;
    for (size_t s = 0; s < scale_hw.size() && s < strides.size(); ++s) {
        const size_t count = scale_hw[s].first * scale_hw[s].second;
        for (size_t j = 0; j < count; ++j) {
            out.push_back(static_cast<float>(strides[s]));
        }
    }
    return out;
}

std::string join_op_sequence(const std::vector<std::string>& ops) {
    std::string s;
    for (size_t i = 0; i < ops.size(); ++i) {
        if (i) s += ",";
        s += ops[i];
    }
    return s;
}

mylib::result<void> verify_sequence(const std::vector<std::string>& observed,
                                    const std::string& op_type,
                                    const expand_shape& shape) {
    auto want = expand_sequence(op_type, shape);
    if (!want.ok()) {
        return mylib::result<void>::failure(want.error(), want.message());
    }
    if (observed != want.value()) {
        return mylib::result<void>::failure(
            mylib::error_code::serialization_error,
            "graph_ir: 识别出的标准算子序列与映射表不一致（type=" + op_type +
                "）映射表=[" + join_op_sequence(want.value()) + "] 识别=[" +
                join_op_sequence(observed) + "]——导出与识别不得各写一套规则");
    }
    return mylib::result<void>::success();
}

} // namespace AI::neural_network::versioning::onnx
