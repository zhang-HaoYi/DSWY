// export_ir.cpp - V3 IR → 标准 ONNX（T5 门 5 v3 版：round-trip 的导出半程；
//                T12 收口：标注协议 + 位图声明；T4-A：c2f 标准域分解；
//                T4-B1：sppf 标准域分解；T4-B2：detect_head 标准域分解）
//
// 只读 IR / WeightBundle，不调用 v1 standard_exporter（C1 边界）。
// 支持面见 export_ir.h：conv2d / batch_norm / silu / concat / upsample / max_pool2d +
// c2f / sppf / detect_head / pose_head（全部展开为标准算子子图，T4-A / T4-B1 / T4-B2 /
// T2 修复轮 pose_head）；其余 op_key ⇒ V3C1030 确定性拒绝 + 节点清单。T4-B2 起本导出器
// 不再产出任何自定义域节点（custom_nodes 恒 0，opset_import 里不再有 com.mylib.v3）。
//
// c2f 分解的结构与权重序（逐层对齐 C2fOperator::setup / forward，不按论文猜）：
//   cv1 CBS（Conv 1x1 → BN → SiLU）→ Split(2, axis=1) →
//   n×Bottleneck（CBS 3x3 → CBS 3x3 [+ Add(residual)]，串行吃上一段 flow）→
//   Concat(axis=1, n+2 路）→ cv2 CBS（Conv 1x1 → BN → SiLU）。
// sppf 分解同口径（逐层对齐 SPPFOperator::setup / forward）：
//   cv1 CBS（Conv 1x1 → BN → SiLU；cv1_act=false 时是裸 Conv）→
//   mp1/mp2/mp3：MaxPool(k, stride=1, padding=k/2) 三连串行 →
//   Concat(axis=1, [x0, x1, x2, x3]) → cv2 CBS（Conv 1x1 → BN → SiLU）。
// detect_head 分解同口径（逐层对齐 DetectHeadOperator::setup / forward_multi，并与
// matcher::recognize_detect_head 的结构判据同源，形状常量取 graph_ir）：
//   逐尺度 [cls 分支, reg 分支]（depth=1 = 单层 1x1 Conv + bias；depth=3 =
//   CBS(3x3) → CBS(3x3) → Conv1x1），逐尺度展平 Reshape（reg → [0,4*reg_max,-1]、
//   cls → [0,nc,-1]）→ 跨尺度 Concat(axis=2) → 单份 DFL（Reshape [0,4,reg_max,-1] →
//   Transpose [0,2,1,3] → Softmax(axis=1) → Conv(1x1, 权重 = arange(reg_max), 无偏置)
//   → Reshape [0,4,-1] = dbox）→ cls Sigmoid → 出口 Concat(dbox, cls, axis=1)。
// pose_head 分解同口径（逐层对齐 PoseHeadOperator::setup / forward_multi，并与
// matcher::recognize_kpt_branch 的判据同源）：
//   逐尺度分支（branch_depth-1 个 CBS 3x3/s1/p1 + 1x1 Conv 尾，输出 3K 通道）→
//   逐尺度 Reshape [0,3K,-1] → 跨尺度 Concat(axis=2) → Reshape [0,K,3,-1] →
//   xy = Mul(Mul(Slice[0:2], 2.0), strides[A], anchor[2,A])（Add 与 Mul 的自变量顺序
//   按算子实现：先乘 2、再加 anchor、最后乘 stride）→ vis = Sigmoid(Slice[2:3]) →
//   Concat(xy, vis, axis=2) → Reshape [0,3K,-1]。
//   形状/切片/锚点/步长常量取 graph_ir 的共享函数（导出与识别同源，不各写一套）。
//   只用标准算子（Conv / BatchNormalization / Sigmoid / Mul / Reshape / Concat /
//   Slice / Add），decode_folded=false 或参数不自洽 ⇒ V3C1032 确定性拒绝。
// 权重取自 WeightBundle 的 params（CompositeOperator::parameters() 递归序：每 CBS
// conv 的 w/b 再 BN 的 γ/β；尾层 w/b）与 running_mean / running_var（BN 出现序）。

#include "AI/neural_network/v3/frontend/onnx/export_ir.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "AI/neural_network/v3/ir/multitask.h"
#include "AI/neural_network/v3/ir/serialize.h"
#include "AI/neural_network/versioning/onnx/graph_ir.h"
#include "parser/onnx/onnx_proto.h"
#include "parser/onnx/onnx_writer.h"

namespace AI::neural_network::v3::frontend {

namespace {

namespace pnn = parser::onnx;
// detect_head 的标准子图常量（展平/DFL 的目标形状与 anchor 权重）与识别侧
// matcher::recognize_detect_head 取同一组 graph_ir 函数，导出与识别不得各写一套。
// 只取结构常量与权重生成器，不调用 v1 standard_exporter（C1 边界不变）。
namespace ver = ::AI::neural_network::versioning::onnx;

// 自定义算子域与标注版本（外部解析脚本按这三个常量逐键核）
constexpr const char* kCustomDomain = "com.mylib.v3";
constexpr int64_t kCustomDomainVersion = 1;
constexpr const char* kAnnotationProtocol = "v3-single-onnx-1";
constexpr const char* kExportSchema = "2";

bool int_param(const Params& p, const char* key, std::int64_t& out) {
    auto it = p.find(key);
    if (it == p.end()) return false;
    const auto* v = std::get_if<std::int64_t>(&it->second);
    if (!v) return false;
    out = *v;
    return true;
}

bool str_param(const Params& p, const char* key, std::string& out) {
    auto it = p.find(key);
    if (it == p.end()) return false;
    const auto* v = std::get_if<std::string>(&it->second);
    if (!v) return false;
    out = *v;
    return true;
}

bool int_list_param(const Params& p, const char* key, std::vector<std::int64_t>& out) {
    auto it = p.find(key);
    if (it == p.end()) return false;
    const auto* v = std::get_if<std::vector<std::int64_t>>(&it->second);
    if (!v) return false;
    out = *v;
    return true;
}

// bool 参数：IR 里 `shortcut` 以 boolean 承载；同时容忍 int64（JSON 配置侧历史口径）。
bool bool_param(const Params& p, const char* key, bool def) {
    auto it = p.find(key);
    if (it == p.end()) return def;
    if (const auto* v = std::get_if<bool>(&it->second)) return *v;
    if (const auto* v = std::get_if<std::int64_t>(&it->second)) return *v != 0;
    return def;
}

double double_param(const Params& p, const char* key, double def) {
    auto it = p.find(key);
    if (it == p.end()) return def;
    if (const auto* v = std::get_if<double>(&it->second)) return *v;
    if (const auto* v = std::get_if<std::int64_t>(&it->second)) return static_cast<double>(*v);
    return def;
}

pnn::attribute attr_ints(const std::string& name, std::vector<std::int64_t> vals) {
    pnn::attribute a;
    a.name = name;
    a.type = static_cast<std::int32_t>(pnn::attribute_type::ints);
    a.ints = std::move(vals);
    return a;
}

pnn::attribute attr_int(const std::string& name, std::int64_t v) {
    pnn::attribute a;
    a.name = name;
    a.type = static_cast<std::int32_t>(pnn::attribute_type::int_);
    a.i = v;
    return a;
}

pnn::attribute attr_float(const std::string& name, float v) {
    pnn::attribute a;
    a.name = name;
    a.type = static_cast<std::int32_t>(pnn::attribute_type::float_);
    a.f = v;
    return a;
}

pnn::attribute attr_string(const std::string& name, const std::string& v) {
    pnn::attribute a;
    a.name = name;
    a.type = static_cast<std::int32_t>(pnn::attribute_type::string_);
    a.s = v;
    return a;
}

pnn::value_info make_vi(const std::string& name, const std::vector<std::int64_t>& dims) {
    pnn::value_info vi;
    vi.name = name;
    vi.type = std::make_shared<pnn::type_proto>();
    vi.type->tensor = std::make_shared<pnn::type_tensor>();
    vi.type->tensor->elem_type = static_cast<std::int32_t>(pnn::data_type::float_);
    for (std::int64_t d : dims) {
        pnn::shape_dimension dim;
        if (d >= 0) {
            dim.dim_value = d;
            dim.dim_value_set = true;
        }
        vi.type->tensor->shape.dim.push_back(dim);
    }
    return vi;
}

void add_initializer(pnn::graph& g, const std::string& name,
                     std::vector<std::int64_t> dims, std::vector<float> values) {
    pnn::tensor t;
    t.name = name;
    t.dims = std::move(dims);
    t.data_type = static_cast<std::int32_t>(pnn::data_type::float_);
    t.float_data = std::move(values);
    g.initializer.push_back(std::move(t));
}

// 整型常量 initializer（Reshape 的目标形状等）。它计入 initializers 计数，但不计入
// elements（该字段是 float 权重载荷口径，见文件尾 report 赋值处）。
void add_int64_initializer(pnn::graph& g, const std::string& name,
                           std::vector<std::int64_t> dims,
                           std::vector<std::int64_t> values) {
    pnn::tensor t;
    t.name = name;
    t.dims = std::move(dims);
    t.data_type = static_cast<std::int32_t>(pnn::data_type::int64);
    t.int64_data = std::move(values);
    g.initializer.push_back(std::move(t));
}

const WeightTensor* find_tensor(const NodeWeights& nw, std::size_t idx,
                                std::vector<WeightTensor> NodeWeights::*field) {
    const auto& vec = nw.*field;
    return idx < vec.size() ? &vec[idx] : nullptr;
}

// ── 复合算子标准分解：单个 CBS（Conv → BatchNormalization → SiLU）的权重槽与发射 ──
// 槽序 = CompositeOperator::parameters() 的递归序（conv 的 w/b，再 BN 的 γ/β）；
// running 统计按 BN 出现序单独给。元素数逐一核，不符 ⇒ V3C1032（不静默补/截）。
struct cbs_weights {
    const WeightTensor* conv_w = nullptr;
    const WeightTensor* conv_b = nullptr;
    const WeightTensor* gamma = nullptr;
    const WeightTensor* beta = nullptr;
    const WeightTensor* mean = nullptr;
    const WeightTensor* var = nullptr;
};

// 复合算子内部 BN 的 epsilon 固定 1e-5（C2fOperator / SPPFOperator 内部
// BatchNormalization 的缺省 eps_，不可注入）；与 matcher 的 require_composite_bn_eps
// 同一口径。写成显式属性，不依赖省缺认。
constexpr float kCompositeBnEps = 1e-5f;

// 发射一个 CBS：6 个 initializer（scope.w / .b / .scale / .beta / .mean / .var）+
// Conv / BatchNormalization / Sigmoid / Mul 四个标准节点。out_v 是 SiLU 的输出张量。
// with_act=false 只发 Conv / BatchNormalization 两个节点（out_v 即 BN 的输出）：
// sppf 的 cv1_act=false 形态在源图里是裸 Conv，BN 已折进权重，前端按裸 Conv 识别
// 时自行补恒等 BN 四元组，导出的标准子图必须不带 SiLU/BN，否则重导入结构不同。
mylib::result<void> emit_std_cbs(pnn::graph& g, const std::string& node_name,
                                 const cbs_weights& w, std::size_t in_c, std::size_t out_c,
                                 std::size_t k, std::size_t stride, std::size_t pad,
                                 const std::string& scope, const std::string& in_v,
                                 const std::string& out_v, std::size_t& init_count,
                                 std::size_t& elems, bool with_act = true) {
    const std::string tag =
        "V3C1032 导出失败：节点 " + node_name + " 的复合算子内部 CBS " + scope;
    auto expect = [&tag](const WeightTensor* t, std::size_t want,
                         const char* role) -> mylib::result<void> {
        if (t == nullptr) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument, tag + " 缺权重槽 " + role);
        }
        std::size_t prod = 1;
        for (std::size_t d : t->shape) prod *= d;
        if (t->shape.empty() || prod != want || t->values.size() != want) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                tag + " 的 " + role + " 形状/元素数与结构不符（期望 " +
                    std::to_string(want) + "，实际 shape 元素数 " + std::to_string(prod) +
                    " / 数据 " + std::to_string(t->values.size()) + "）");
        }
        return mylib::result<void>::success();
    };
    const std::size_t conv_elems = out_c * in_c * k * k;
    for (int slot = 0; slot < 6; ++slot) {
        const WeightTensor* t = nullptr;
        const char* role = "";
        std::size_t want = out_c;
        switch (slot) {
            case 0: t = w.conv_w; role = "conv 权重"; want = conv_elems; break;
            case 1: t = w.conv_b; role = "conv 偏置"; break;
            case 2: t = w.gamma; role = "BN gamma"; break;
            case 3: t = w.beta; role = "BN beta"; break;
            case 4: t = w.mean; role = "BN running_mean"; break;
            default: t = w.var; role = "BN running_var"; break;
        }
        auto r = expect(t, want, role);
        if (!r.ok()) return r;
    }

    const std::int64_t kk = static_cast<std::int64_t>(k);
    const std::int64_t ss = static_cast<std::int64_t>(stride);
    const std::int64_t pp = static_cast<std::int64_t>(pad);
    const std::int64_t cc = static_cast<std::int64_t>(out_c);
    const std::int64_t icc = static_cast<std::int64_t>(in_c);

    const std::string wn = scope + ".w";
    const std::string bn = scope + ".b";
    const std::string gn = scope + ".scale";
    const std::string tn = scope + ".beta";
    const std::string mn = scope + ".mean";
    const std::string vn = scope + ".var";
    add_initializer(g, wn, {cc, icc, kk, kk}, w.conv_w->values);
    add_initializer(g, bn, {cc}, w.conv_b->values);
    add_initializer(g, gn, {cc}, w.gamma->values);
    add_initializer(g, tn, {cc}, w.beta->values);
    add_initializer(g, mn, {cc}, w.mean->values);
    add_initializer(g, vn, {cc}, w.var->values);
    init_count += 6;
    elems += conv_elems + out_c * 5;

    const std::string conv_out = scope + ".convout";
    const std::string bn_out = with_act ? scope + ".bnout" : out_v;
    const std::string act = scope + ".act";

    auto conv = std::make_shared<pnn::node>();
    conv->name = scope + ".Conv";
    conv->op_type = "Conv";
    conv->input = {in_v, wn, bn};
    conv->output = {conv_out};
    conv->attribute = {attr_ints("kernel_shape", {kk, kk}),
                       attr_ints("strides", {ss, ss}),
                       attr_ints("pads", {pp, pp, pp, pp}),
                       attr_ints("dilations", {1, 1}),
                       attr_int("group", 1)};
    g.node.push_back(conv);

    auto norm = std::make_shared<pnn::node>();
    norm->name = scope + ".BatchNormalization";
    norm->op_type = "BatchNormalization";
    norm->input = {conv_out, gn, tn, mn, vn};
    norm->output = {bn_out};
    norm->attribute = {attr_float("epsilon", kCompositeBnEps)};
    g.node.push_back(norm);

    if (!with_act) return mylib::result<void>::success();

    auto sig = std::make_shared<pnn::node>();
    sig->name = scope + ".Sigmoid";
    sig->op_type = "Sigmoid";
    sig->input = {bn_out};
    sig->output = {act};
    g.node.push_back(sig);

    auto mul = std::make_shared<pnn::node>();
    mul->name = scope + ".Mul";
    mul->op_type = "Mul";
    mul->input = {bn_out, act};
    mul->output = {out_v};
    g.node.push_back(mul);
    return mylib::result<void>::success();
}

// ── 裸 Conv（只有 w/b 两个 initializer，无 BN、无激活）────────────────────────
// 检测头分支的 1x1 尾（depth=1 时整条分支就是它）用它发射。元素数逐一核，
// 不符 ⇒ V3C1032（不静默补/截）。
mylib::result<void> emit_std_conv_bias(pnn::graph& g, const std::string& node_name,
                                       const WeightTensor* w, const WeightTensor* b,
                                       std::size_t in_c, std::size_t out_c, std::size_t k,
                                       std::size_t stride, std::size_t pad,
                                       const std::string& scope, const std::string& in_v,
                                       const std::string& out_v, std::size_t& init_count,
                                       std::size_t& elems) {
    const std::string tag =
        "V3C1032 导出失败：节点 " + node_name + " 的检测分支卷积 " + scope;
    if (w == nullptr || b == nullptr) {
        return mylib::result<void>::failure(mylib::error_code::invalid_argument,
                                            tag + " 缺权重槽（conv 权重 / 偏置）");
    }
    const std::size_t want_w = out_c * in_c * k * k;
    std::size_t prod = 1;
    for (std::size_t d : w->shape) prod *= d;
    if (w->shape.empty() || prod != want_w || w->values.size() != want_w) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            tag + " 的 conv 权重形状/元素数与结构不符（期望 " + std::to_string(want_w) +
                "，实际 shape 元素数 " + std::to_string(prod) + " / 数据 " +
                std::to_string(w->values.size()) + "）");
    }
    if (b->values.size() != out_c) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            tag + " 的 conv 偏置元素数与结构不符（期望 " + std::to_string(out_c) +
                "，实际 " + std::to_string(b->values.size()) + "）");
    }
    const std::int64_t kk = static_cast<std::int64_t>(k);
    const std::int64_t ss = static_cast<std::int64_t>(stride);
    const std::int64_t pp = static_cast<std::int64_t>(pad);
    const std::int64_t oc = static_cast<std::int64_t>(out_c);
    const std::int64_t ic = static_cast<std::int64_t>(in_c);
    add_initializer(g, scope + ".w", {oc, ic, kk, kk}, w->values);
    add_initializer(g, scope + ".b", {oc}, b->values);
    init_count += 2;
    elems += want_w + out_c;

    auto conv = std::make_shared<pnn::node>();
    conv->name = scope + ".Conv";
    conv->op_type = "Conv";
    conv->input = {in_v, scope + ".w", scope + ".b"};
    conv->output = {out_v};
    conv->attribute = {attr_ints("kernel_shape", {kk, kk}),
                       attr_ints("strides", {ss, ss}),
                       attr_ints("pads", {pp, pp, pp, pp}),
                       attr_ints("dilations", {1, 1}),
                       attr_int("group", 1)};
    g.node.push_back(conv);
    return mylib::result<void>::success();
}

// ── 标注协议：确定性 JSON（nlohmann::json 默认对象按 key 有序）────────────────
using Json = nlohmann::json;

Json param_to_json(const ParamValue& v) {
    if (const auto* b = std::get_if<bool>(&v)) return Json(*b);
    if (const auto* i = std::get_if<std::int64_t>(&v)) return Json(*i);
    if (const auto* d = std::get_if<double>(&v)) return Json(*d);
    if (const auto* s = std::get_if<std::string>(&v)) return Json(*s);
    if (const auto* il = std::get_if<std::vector<std::int64_t>>(&v)) return Json(*il);
    if (const auto* dl = std::get_if<std::vector<double>>(&v)) return Json(*dl);
    return Json();
}

Json params_to_json(const Params& p) {
    Json j = Json::object();
    for (const auto& [k, v] : p) j[k] = param_to_json(v);  // std::map ⇒ 键有序
    return j;
}

// head spec 标注：IR tasks[].head_spec 全参数（原样）+ 由 HeadLayout 派生的通道口径
// （nc / 物种表 / slot 映射 / KPT_SHAPE / det_channels / reg_channels …）。
// 派生成败不影响导出：head spec 非法时只带原样参数（不编造派生值）。
Json head_spec_to_json(const Params& head_spec) {
    Json j = Json::object();
    const auto spec_r = head_spec_from_params(head_spec);
    if (!spec_r.ok()) {
        j["params"] = params_to_json(head_spec);
        j["derived"] = false;
        return j;
    }
    const HeadSpec& spec = spec_r.value();
    j["kind"] = spec.kind;
    j["branch_node"] = spec.branch_node;
    j["num_classes"] = spec.num_classes;
    j["nc"] = spec.num_classes;  // 外部协议固定键：nc
    j["reg_max"] = spec.reg_max;
    j["branch_depth"] = spec.branch_depth;
    j["embed_dim"] = spec.embed_dim;
    j["strides"] = spec.strides;
    j["class_species"] = spec.class_species;  // 类别 → 物种（slot 映射）
    j["outputs"] = spec.outputs;
    Json species = Json::array();
    std::int64_t max_k = 0;
    for (const auto& sp : spec.species) {
        species.push_back(Json{{"name", sp.name},
                               {"keypoints", sp.keypoints},
                               {"crop", sp.crop}});
        max_k = std::max(max_k, sp.keypoints);
    }
    j["species"] = std::move(species);
    // KPT_SHAPE = (本 head 最大草种关键点数, 3)；无关键点通道 ⇒ 空数组。
    if (max_k > 0) j["kpt_shape"] = Json::array({max_k, 3});
    else j["kpt_shape"] = Json::array();

    const auto lay = derive_head_layout(spec);
    if (lay.ok()) {
        const HeadLayout& l = lay.value();
        j["det_channels"] = l.det_channels;
        j["reg_channels"] = l.reg_channels;
        j["cls_channels"] = l.cls_channels;
        j["kpt_channels"] = l.kpt_channels;
        j["species_kpt_channels"] = l.species_kpt_channels;
        j["class_kpt_offset"] = l.class_kpt_offset;
        j["class_kpt_channels"] = l.class_kpt_channels;
        j["loss_mask_shape"] = l.loss_mask_shape;
        j["embedding_shape"] = l.embedding_shape;
        j["derived"] = true;
    } else {
        j["derived"] = false;
    }
    j["params"] = params_to_json(head_spec);  // 原样参数，字段一个不丢
    return j;
}

Json tasks_to_json(const Ir& ir) {
    Json arr = Json::array();
    for (const auto& t : ir.tasks) {
        Json o = Json::object();
        o["name"] = t.name;
        o["kind"] = t.kind;
        o["outputs"] = t.outputs;
        o["head_spec"] = head_spec_to_json(t.head_spec);
        o["post_processor"] = t.post_processor;
        o["loss"] = t.loss;
        o["metrics"] = t.metrics;
        arr.push_back(std::move(o));
    }
    return arr;
}

// 处理器链声明：IR Task.post_processor 是**逗号/分号/空白分隔的 key 串**
// （与 run::processors::split_processor_spec 同一切分口径；此处本地实现，
// 导出库不依赖 v3_processors 库）。stage 由注册表在解析期补全，IR 只声明 key。
Json postprocess_chain_to_json(const Ir& ir) {
    Json arr = Json::array();
    for (const auto& t : ir.tasks) {
        Json o = Json::object();
        o["task"] = t.name;
        Json processors = Json::array();
        std::string cur;
        auto flush = [&processors, &cur]() {
            if (!cur.empty()) {
                processors.push_back(Json{{"key", cur}});
                cur.clear();
            }
        };
        for (char c : t.post_processor) {
            const bool sep = c == ',' || c == ';' ||
                             std::isspace(static_cast<unsigned char>(c)) != 0;
            if (sep) {
                flush();
            } else {
                cur.push_back(c);
            }
        }
        flush();
        o["processors"] = std::move(processors);
        arr.push_back(std::move(o));
    }
    return arr;
}

// 位图声明：space（per-value）+ spaces（去重汇总）+ version + hash。
// 值由调用方从编译结果传入（options 为空 ⇒ 由 IR Value.bitmap_space 派生 "none"）。
Json bitmap_to_json(const Ir& ir, const OnnxExportOptions& opts) {
    Json space = Json::object();
    std::set<std::string> distinct;
    for (const auto& v : ir.values) {
        std::string s;
        auto it = opts.bitmap_space.find(v.name);
        if (it != opts.bitmap_space.end()) {
            s = it->second;
        } else {
            s = bitmap_space_name(v.bitmap_space);
        }
        space[v.name] = s;
        if (s != "none") distinct.insert(s);
    }
    Json spaces = Json::array();
    for (const auto& s : distinct) spaces.push_back(s);
    Json j = Json::object();
    j["space"] = std::move(space);
    j["spaces"] = std::move(spaces);
    j["version"] = opts.bitmap_version;
    // 本库 bitmap.version 本身即 fnv1a64_hex ⇒ 未单独传入 hash 时与 version 同值。
    j["hash"] = opts.bitmap_hash.empty() ? opts.bitmap_version : opts.bitmap_hash;
    return j;
}

// T4-B2 起本导出器不再有自定义域算子：c2f（T4-A）/ sppf（T4-B1）/ detect_head（T4-B2）
// 全部展开为标准算子子图（C4 要求标准域优先，确无标准映射时先停下裁定，不自行加例外）。
// kCustomDomain / kCustomDomainVersion 保留在 opset_import 的守卫块里：custom_nodes 恒 0
// ⇒ 该域声明永不写入导出件，常量仍在编译期参与该不变量。

}  // namespace

mylib::result<void> export_ir_to_onnx(const Ir& ir, const WeightBundle& weights,
                                      const std::filesystem::path& path,
                                      const OnnxExportOptions& opts,
                                      OnnxExportReport* report) {
    if (ir.nodes.empty()) {
        return mylib::result<void>::failure(mylib::error_code::invalid_argument,
                                            "V3C1030 导出失败：IR 无节点");
    }
    if (ir.bridges.size() > 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "V3C1030 导出失败：IR 含 bridge（本轮导出支持面不含 bridge）");
    }

    // 图输入（本原语导出只支持单输入）
    std::vector<std::string> inputs;
    for (const auto& v : ir.values) {
        if (v.kind == ValueKind::input) inputs.push_back(v.name);
    }
    if (inputs.size() != 1) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "V3C1030 导出失败：图输入数 " + std::to_string(inputs.size()) +
                "（本轮导出只支持单输入）");
    }

    // 不支持节点清单（其余算子确定性拒绝，不静默跳过）
    std::vector<std::string> unsupported;
    for (const auto& n : ir.nodes) {
        const std::string& k = n.op_key;
        if (k != "conv2d" && k != "batch_norm" && k != "silu" && k != "concat" &&
            k != "upsample" && k != "max_pool2d" && k != "c2f" && k != "sppf" &&
            k != "detect_head" && k != "pose_head") {
            unsupported.push_back(n.name + "(" + k + ")");
        }
    }
    if (!unsupported.empty()) {
        std::string list;
        for (const auto& u : unsupported) list += (list.empty() ? "" : ", ") + u;
        return mylib::result<void>::failure(
            mylib::error_code::unsupported,
            "V3C1030 导出失败：本轮标准导出支持面不含 [" + list +
                "]（复合算子 c2f/sppf/detect_head/pose_head 均展开为标准算子子图；其余不猜）");
    }

    // 导出前先 canonicalize（T5 修复轮 P2）：metadata 里的 `mylib_ir_hash` 必须是
    // **导入后再 canonicalize** 得到的哈希，消费方才能直接用它校验再导入结果；
    // 同时写 `mylib_source_ir_hash` 记录调用方传入 IR 的哈希（来源可追）。
    // IR 不能 canonicalize（游离 value / 从输出不可达的节点 / 成环）⇒ 确定性拒绝。
    Ir canonical = ir;
    auto canon = canonicalize_ir(canonical);
    if (!canon.ok()) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "V3C1030 导出失败：IR 无法 canonicalize（" + canon.message() +
                "）；导出要求全部节点从图输出可达");
    }
    const std::string canonical_hash = ir_hash(canonical);
    const std::string source_hash = ir_hash(ir);

    auto model = std::make_shared<pnn::model>();
    model->ir_version = 7;
    model->ir_version_set = true;
    model->producer_name = opts.producer_name;
    model->producer_version = opts.producer_version;
    model->opset_import.push_back(
        {"", 13, true});
    model->graph = std::make_shared<pnn::graph>();
    pnn::graph& g = *model->graph;
    g.name = ir.name.empty() ? std::string("v3_network") : ir.name;

    // metadata：canonical IR hash + 源 IR hash + 规则集版本 + 导出口径 + 标注协议
    // （一律 string；顺序固定）
    model->metadata_props.emplace_back("mylib_graph_form", "v3-standard");
    model->metadata_props.emplace_back("mylib_ir_hash", canonical_hash);
    model->metadata_props.emplace_back("mylib_source_ir_hash", source_hash);
    model->metadata_props.emplace_back("mylib_export_schema", kExportSchema);
    model->metadata_props.emplace_back("mylib_annotation_protocol",
                                       kAnnotationProtocol);
    if (!opts.rule_set_version.empty()) {
        model->metadata_props.emplace_back("mylib_rule_set_version",
                                           opts.rule_set_version);
    }
    // 标注负载：tasks[]（全字段 + head spec 全参数）/ 后处理链 / 位图声明。
    // 名字口径 = **导出件图里的名字**（调用方传入 IR 的节点/value 名；本库前端产出的
    // IR 已是 canonical 名，故与 mylib_ir_hash 指向的 canonical IR 同名）。
    model->metadata_props.emplace_back("mylib_tasks_json", tasks_to_json(ir).dump());
    model->metadata_props.emplace_back("mylib_postprocess_chain_json",
                                       postprocess_chain_to_json(ir).dump());
    model->metadata_props.emplace_back("mylib_bitmap_json",
                                       bitmap_to_json(ir, opts).dump());

    g.input.push_back(make_vi(inputs.front(), opts.input_dims));
    std::map<std::string, std::vector<std::int64_t>> shapes;
    shapes[inputs.front()] = opts.input_dims;

    std::size_t init_count = 0;
    std::size_t elems = 0;
    std::size_t custom_count = 0;
    auto next_tensor_name = [](const std::string& node, const char* role) {
        return node + "." + role;
    };

    auto shape_of = [&shapes](const std::string& v) -> const std::vector<std::int64_t>* {
        auto it = shapes.find(v);
        return it == shapes.end() ? nullptr : &it->second;
    };

    // IR Value.shape 是权威来源（canonicalize 后的 IR 若已带形状则优先）；
    // 缺失时按算子结构从图输入维推导（IR 节点序不保证拓扑序 ⇒ 迭代到不动点）。
    for (const auto& v : ir.values) {
        if (!v.shape.empty()) shapes[v.name] = v.shape;
    }

    auto fail_shape = [](const std::string& name, const std::string& why) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "V3C1031 导出形状推导失败：节点 " + name + " " + why);
    };

    std::set<std::string> shaped_nodes;
    for (std::size_t pass = 0; pass < ir.nodes.size() * 2 + 2; ++pass) {
        bool progressed = false;
        for (const auto& n : ir.nodes) {
            if (shaped_nodes.count(n.name)) continue;
            const std::string out_v = n.outputs.empty() ? std::string() : n.outputs.begin()->second;
            if (out_v.empty()) continue;
            if (shape_of(out_v)) {  // IR 已给形状：直接采用
                shaped_nodes.insert(n.name);
                progressed = true;
                continue;
            }
            if (n.inputs.empty()) continue;
            const std::vector<std::int64_t>* in = shape_of(n.inputs.begin()->second);
            if (!in) continue;
            std::int64_t k = 0, s = 1, p = 0;
            if (n.op_key == "conv2d" || n.op_key == "max_pool2d") {
                if (!int_param(n.params, "kernel_size", k)) continue;
                (void)int_param(n.params, "stride", s);
                (void)int_param(n.params, "padding", p);
                std::int64_t oc = 0;
                if (n.op_key == "conv2d" && !int_param(n.params, "out_channels", oc)) continue;
                if (in->size() != 4) {
                    return fail_shape(n.name, "的输入不是 NCHW 四维");
                }
                const std::int64_t H = (*in)[2], W = (*in)[3];
                const std::int64_t oh = (H + 2 * p - k) / s + 1;
                const std::int64_t ow = (W + 2 * p - k) / s + 1;
                if (oh <= 0 || ow <= 0) {
                    return fail_shape(n.name, "的输出维非正");
                }
                const std::int64_t C = (n.op_key == "conv2d") ? oc : (*in)[1];
                shapes[out_v] = {(*in)[0], C, oh, ow};
            } else if (n.op_key == "batch_norm" || n.op_key == "silu") {
                shapes[out_v] = *in;
            } else if (n.op_key == "concat") {
                std::int64_t axis = 1;
                (void)int_param(n.params, "dim", axis);
                std::vector<std::int64_t> out = *in;
                std::int64_t total = 0;
                for (const auto& [port, v] : n.inputs) {
                    (void)port;
                    const auto* sh = shape_of(v);
                    if (!sh || sh->size() != out.size() || axis < 0 ||
                        axis >= static_cast<std::int64_t>(out.size())) {
                        total = -1;
                        break;
                    }
                    total += (*sh)[static_cast<std::size_t>(axis)];
                }
                if (total < 0) continue;
                out[static_cast<std::size_t>(axis)] = total;
                shapes[out_v] = out;
            } else if (n.op_key == "upsample") {
                std::int64_t f = 2;
                (void)int_param(n.params, "scale_factor", f);
                std::vector<std::int64_t> out = *in;
                if (out.size() == 4 && out[2] > 0 && out[3] > 0) {
                    out[2] *= f;
                    out[3] *= f;
                }
                shapes[out_v] = out;
            } else if (n.op_key == "c2f" || n.op_key == "sppf") {
                if (in->size() != 4) {
                    return fail_shape(n.name, "的输入不是 NCHW 四维");
                }
                std::int64_t oc = 0;
                if (!int_param(n.params, "out_channels", oc)) {
                    return mylib::result<void>::failure(
                        mylib::error_code::invalid_argument,
                        "V3C1032 导出失败：复合节点 " + n.name + " 缺 out_channels");
                }
                if (n.op_key == "sppf") {
                    if (!int_param(n.params, "kernel_size", k)) k = 5;
                    s = 1;
                    p = k / 2;
                    const std::int64_t oh = ((*in)[2] + 2 * p - k) / s + 1;
                    const std::int64_t ow = ((*in)[3] + 2 * p - k) / s + 1;
                    if (oh <= 0 || ow <= 0) {
                        return fail_shape(n.name, "的输出维非正");
                    }
                    shapes[out_v] = {(*in)[0], oc, oh, ow};
                } else {  // c2f：stride=1、same padding ⇒ 空间不变
                    shapes[out_v] = {(*in)[0], oc, (*in)[2], (*in)[3]};
                }
            } else if (n.op_key == "detect_head") {
                std::int64_t nc = 0, det_ch = 0;
                if (!int_param(n.params, "num_classes", nc)) {
                    return mylib::result<void>::failure(
                        mylib::error_code::invalid_argument,
                        "V3C1032 导出失败：detect_head 节点 " + n.name +
                            " 缺 num_classes");
                }
                det_ch = (int_param(n.params, "det_channels", det_ch) ? det_ch : 4 + nc);
                // 单输出拼接口径 = Concat(box 4, cls nc) ⇒ 输出 [N, 4+nc, A]，
                // A = 各尺度特征图空间元素数之和（yolov8 三尺度 80²+40²+20²=8400@640）。
                std::int64_t anchors = 0;
                std::vector<std::int64_t> first;
                bool complete = true;
                for (const auto& [port, v] : n.inputs) {
                    (void)port;
                    const auto* sh = shape_of(v);
                    if (!sh) { complete = false; break; }
                    if (first.empty()) first = *sh;
                    if (sh->size() != 4) {
                        return fail_shape(n.name, " 的输入不是 NCHW 四维");
                    }
                    if ((*sh)[2] < 0 || (*sh)[3] < 0) { complete = false; break; }
                    anchors += (*sh)[2] * (*sh)[3];
                }
                if (!complete || first.size() != 4) continue;
                shapes[out_v] = {first[0], det_ch, anchors};
            } else if (n.op_key == "pose_head") {
                // pose_head 输出形状 [N, 3K, A]：A = 各尺度特征图空间元素数之和
                // （与 PoseHeadOperator::forward_multi 的跨尺度 Concat(axis=2) 同口径）。
                std::int64_t kc = 0;
                std::vector<std::int64_t> in_ch;
                if (!int_param(n.params, "kpt_channels", kc) || kc <= 0) {
                    return mylib::result<void>::failure(
                        mylib::error_code::invalid_argument,
                        "V3C1032 导出失败：pose_head 节点 " + n.name +
                            " 缺 kpt_channels 或非正");
                }
                if (!int_list_param(n.params, "in_channels_list", in_ch) ||
                    in_ch.size() != 3) {
                    return mylib::result<void>::failure(
                        mylib::error_code::invalid_argument,
                        "V3C1032 导出失败：pose_head 节点 " + n.name +
                            " 的 in_channels_list 缺失或不是三尺度");
                }
                if (n.inputs.size() != 3) {
                    return mylib::result<void>::failure(
                        mylib::error_code::invalid_argument,
                        "V3C1032 导出失败：pose_head 节点 " + n.name +
                            " 需要三尺度输入（实际 " + std::to_string(n.inputs.size()) +
                            " 个）");
                }
                std::int64_t anchors = 0;
                std::int64_t batch = 0;
                bool complete = true;
                std::size_t si = 0;
                for (const auto& [port, v] : n.inputs) {
                    (void)port;
                    const auto* sh = shape_of(v);
                    if (!sh) { complete = false; break; }
                    if (sh->size() != 4) {
                        return fail_shape(n.name, " 的输入不是 NCHW 四维");
                    }
                    if ((*sh)[1] != in_ch[si]) {
                        return mylib::result<void>::failure(
                            mylib::error_code::invalid_argument,
                            "V3C1032 导出失败：pose_head 节点 " + n.name + " 的第 " +
                                std::to_string(si) + " 个输入通道数 " +
                                std::to_string((*sh)[1]) + " 与 in_channels_list[" +
                                std::to_string(si) + "]=" + std::to_string(in_ch[si]) +
                                " 不符");
                    }
                    if (si == 0) batch = (*sh)[0];
                    if ((*sh)[2] < 0 || (*sh)[3] < 0) { complete = false; break; }
                    anchors += (*sh)[2] * (*sh)[3];
                    ++si;
                }
                if (!complete || si != 3) continue;
                shapes[out_v] = {batch, kc, anchors};
            } else {
                continue;
            }
            shaped_nodes.insert(n.name);
            progressed = true;
        }
        if (!progressed) break;
    }

    for (const auto& n : ir.nodes) {
        const NodeWeights* nw = weights.find(n.name);
        if (!nw) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "V3C1032 导出失败：节点 " + n.name + " 缺权重包");
        }
        const std::string out_v =
            n.outputs.empty() ? std::string() : n.outputs.begin()->second;
        const auto* out_shape = shape_of(out_v);
        if (!out_shape) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "V3C1031 导出形状推导失败：节点 " + n.name + " 的输出 " + out_v +
                    " 无形状（输入维不足或算子不参与推导）");
        }
        const std::string in_v = n.inputs.empty() ? std::string() : n.inputs.begin()->second;

        // ── c2f：标准域分解（T4-A；C4 标准域硬要求，不用自定义域）──────────────
        // 结构与权重序逐层对齐 C2fOperator::setup / forward：
        //   cv1 CBS → Split(2) → n×Bottleneck(CBS 3x3 ×2 [+ Add]) → Concat → cv2 CBS
        // 校验口径 = 该复合算子的子算子结构（cv1 + 2n + cv2 个 CBS），不按论文猜。
        if (n.op_key == "c2f") {
            std::int64_t ic = 0, oc = 0, blocks = 0;
            if (!int_param(n.params, "in_channels", ic) ||
                !int_param(n.params, "out_channels", oc) ||
                !int_param(n.params, "n", blocks)) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1032 导出失败：c2f 节点 " + n.name +
                        " 缺结构参数（in_channels / out_channels / n）");
            }
            if (ic <= 0 || oc <= 0 || oc % 2 != 0 || blocks < 0) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1032 导出失败：c2f 节点 " + n.name +
                        " 结构参数非法（要求 in_channels/out_channels > 0、out_channels "
                        "为偶数（chunk(2) 等分）、n >= 0）");
            }
            const bool shortcut = bool_param(n.params, "shortcut", false);
            const std::size_t hidden = static_cast<std::size_t>(oc / 2);
            const std::size_t nb = static_cast<std::size_t>(blocks);
            const std::size_t cbs_n = nb * 2 + 2;  // cv1 + 每 block 两个 + cv2
            if (nw->params.size() != cbs_n * 4 || nw->running_mean.size() != cbs_n ||
                nw->running_var.size() != cbs_n) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1032 导出失败：c2f 节点 " + n.name + " 权重槽数不符（参数 " +
                        std::to_string(nw->params.size()) + " / running " +
                        std::to_string(nw->running_mean.size()) + "·" +
                        std::to_string(nw->running_var.size()) + "；按 cv1 + " +
                        std::to_string(nb) + "×Bottleneck + cv2 应为 " +
                        std::to_string(cbs_n * 4) + " 参数 + " + std::to_string(cbs_n) +
                        " running）");
            }

            // 逐 CBS 的结构（in/out 通道、核、步长、padding、名字前缀）
            struct cbs_plan {
                std::size_t in_c;
                std::size_t out_c;
                std::size_t k;
                std::size_t stride;
                std::size_t pad;
                std::string scope;
            };
            std::vector<cbs_plan> chain;
            chain.push_back({static_cast<std::size_t>(ic), static_cast<std::size_t>(oc), 1,
                             1, 0, n.name + ".cv1"});
            for (std::size_t j = 0; j < nb; ++j) {
                const std::string m = n.name + ".m" + std::to_string(j);
                chain.push_back({hidden, hidden, 3, 1, 1, m + ".cv1"});
                chain.push_back({hidden, hidden, 3, 1, 1, m + ".cv2"});
            }
            chain.push_back({(nb + 2) * hidden, static_cast<std::size_t>(oc), 1, 1, 0,
                             n.name + ".cv2"});

            // 权重槽按 CBS 序切分（参数每 CBS 4 项；running 每 CBS 1 项）
            std::vector<cbs_weights> ws;
            ws.reserve(chain.size());
            for (std::size_t i = 0; i < chain.size(); ++i) {
                cbs_weights w;
                w.conv_w = &nw->params[i * 4 + 0];
                w.conv_b = &nw->params[i * 4 + 1];
                w.gamma = &nw->params[i * 4 + 2];
                w.beta = &nw->params[i * 4 + 3];
                w.mean = &nw->running_mean[i];
                w.var = &nw->running_var[i];
                ws.push_back(w);
            }

            // 1) cv1
            const std::string cv1_out = n.name + ".cv1.out";
            {
                auto r = emit_std_cbs(g, n.name, ws[0], chain[0].in_c, chain[0].out_c,
                                      chain[0].k, chain[0].stride, chain[0].pad,
                                      chain[0].scope, in_v, cv1_out, init_count, elems);
                if (!r.ok()) return r;
            }

            // 2) chunk(2)：Split(axis=1) 两等分（库内 hidden = out/2，等分无余数）
            const std::string split0 = n.name + ".split.0";
            const std::string split1 = n.name + ".split.1";
            {
                auto s = std::make_shared<pnn::node>();
                s->name = n.name + ".Split";
                s->op_type = "Split";
                s->input = {cv1_out};
                s->output = {split0, split1};
                s->attribute = {attr_int("axis", 1)};
                g.node.push_back(s);
            }

            // 3) n 个 Bottleneck：串行吃上一段 flow；shortcut 时残差 Add(bn_out, residual)
            std::vector<std::string> flows = {split0, split1};
            for (std::size_t j = 0; j < nb; ++j) {
                const std::string residual = flows.back();
                const cbs_plan& c1 = chain[1 + j * 2];
                const cbs_plan& c2 = chain[1 + j * 2 + 1];
                const std::string b1_out = c1.scope + ".out";
                const std::string b2_out = c2.scope + ".out";
                auto r = emit_std_cbs(g, n.name, ws[1 + j * 2], c1.in_c, c1.out_c, c1.k,
                                      c1.stride, c1.pad, c1.scope, residual, b1_out,
                                      init_count, elems);
                if (!r.ok()) return r;
                r = emit_std_cbs(g, n.name, ws[1 + j * 2 + 1], c2.in_c, c2.out_c, c2.k,
                                 c2.stride, c2.pad, c2.scope, b1_out, b2_out, init_count,
                                 elems);
                if (!r.ok()) return r;
                if (shortcut) {
                    const std::string add_out = n.name + ".m" + std::to_string(j) + ".addout";
                    auto a = std::make_shared<pnn::node>();
                    a->name = n.name + ".m" + std::to_string(j) + ".Add";
                    a->op_type = "Add";
                    a->input = {b2_out, residual};
                    a->output = {add_out};
                    g.node.push_back(a);
                    flows.push_back(add_out);
                } else {
                    flows.push_back(b2_out);
                }
            }

            // 4) Concat(n+2 路, axis=1)
            const std::string cat_out = n.name + ".cat";
            {
                auto c = std::make_shared<pnn::node>();
                c->name = n.name + ".Concat";
                c->op_type = "Concat";
                c->input = flows;
                c->output = {cat_out};
                c->attribute = {attr_int("axis", 1)};
                g.node.push_back(c);
            }

            // 5) cv2 → 图里的 c2f 输出张量（out_v 不变，消费方无需知道分解）
            {
                const cbs_plan& c2v = chain.back();
                auto r = emit_std_cbs(g, n.name, ws.back(), c2v.in_c, c2v.out_c, c2v.k,
                                      c2v.stride, c2v.pad, c2v.scope, cat_out, out_v,
                                      init_count, elems);
                if (!r.ok()) return r;
            }
            continue;
        }

        // ── sppf：标准域分解（T4-B1；C4 标准域硬要求，不用自定义域）──────────────
        // 结构与权重序逐层对齐 SPPFOperator::setup / forward：
        //   cv1 CBS → mp1/mp2/mp3（MaxPool(k, stride=1, padding=k/2) 三连串行）
        //   → Concat(4 路, axis=1, 序 = [x0, x1, x2, x3]) → cv2 CBS
        // padding 按算子实现核：三个 MaxPool 都以 (kernel_size, stride=1,
        // padding=kernel_size/2) 构造（见 SPPFOperator::setup）。ONNX MaxPool 的 pads
        // 越界位置按 -inf 参与比较，与该算子「窗口内越界位置跳过」在 p < k 时逐位
        // 等价；stride=1 + same padding ⇒ 输出 H/W 与输入相同。
        if (n.op_key == "sppf") {
            std::int64_t ic = 0, oc = 0, mid = 0, ks = 0;
            if (!int_param(n.params, "in_channels", ic) ||
                !int_param(n.params, "out_channels", oc) ||
                !int_param(n.params, "kernel_size", ks) ||
                !int_param(n.params, "mid_channels", mid)) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1032 导出失败：sppf 节点 " + n.name +
                        " 缺结构参数（in_channels / out_channels / kernel_size / "
                        "mid_channels）");
            }
            const bool cv1_act = bool_param(n.params, "cv1_act", true);
            if (ic <= 0 || oc <= 0 || mid <= 0 || ks <= 0) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1032 导出失败：sppf 节点 " + n.name +
                        " 结构参数非法（要求 in_channels / out_channels / mid_channels / "
                        "kernel_size 均 > 0）");
            }
            // 权重槽 = cv1 的 4 个（conv w/b + BN γ/β）+ cv2 的 4 个；running 每个
            // 内部 BN 一项（cv1、cv2 各一）。cv1_act=false 仍是 8 槽（BN 四元组在
            // 权重包里是恒等值，导出时按裸 Conv 形态不写）。
            if (nw->params.size() != 8 || nw->running_mean.size() != 2 ||
                nw->running_var.size() != 2) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1032 导出失败：sppf 节点 " + n.name + " 权重槽数不符（参数 " +
                        std::to_string(nw->params.size()) + " / running " +
                        std::to_string(nw->running_mean.size()) + "·" +
                        std::to_string(nw->running_var.size()) +
                        "；按 cv1 + cv2 两个 CBS 应为 8 参数 + 2 running）");
            }
            cbs_weights cv1;
            cv1.conv_w = &nw->params[0];
            cv1.conv_b = &nw->params[1];
            cv1.gamma = &nw->params[2];
            cv1.beta = &nw->params[3];
            cv1.mean = &nw->running_mean[0];
            cv1.var = &nw->running_var[0];
            cbs_weights cv2;
            cv2.conv_w = &nw->params[4];
            cv2.conv_b = &nw->params[5];
            cv2.gamma = &nw->params[6];
            cv2.beta = &nw->params[7];
            cv2.mean = &nw->running_mean[1];
            cv2.var = &nw->running_var[1];

            const std::size_t inc = static_cast<std::size_t>(ic);
            const std::size_t midc = static_cast<std::size_t>(mid);
            const std::size_t occ = static_cast<std::size_t>(oc);
            const std::int64_t kk = ks;
            const std::int64_t pp = ks / 2;

            // 1) cv1：cv1_act=true ⇒ CBS 三连（Conv 1x1 → BN → SiLU）；
            //    cv1_act=false ⇒ SPPFOperator::setup 根本不建 silu 子算子，源图里是
            //    裸 Conv（BN 折进权重，前端补恒等四元组）⇒ 只发 Conv + w/b。
            const std::string x0 = n.name + ".x0";
            if (cv1_act) {
                auto r = emit_std_cbs(g, n.name, cv1, inc, midc, 1, 1, 0,
                                      n.name + ".cv1", in_v, x0, init_count, elems);
                if (!r.ok()) return r;
            } else {
                const std::size_t want = midc * inc;
                if (cv1.conv_w->values.size() != want ||
                    cv1.conv_b->values.size() != midc) {
                    return mylib::result<void>::failure(
                        mylib::error_code::invalid_argument,
                        "V3C1032 导出失败：sppf 节点 " + n.name +
                            " 的 cv1 裸 Conv 权重元素数与结构不符（期望 " +
                            std::to_string(want) + " / " + std::to_string(midc) +
                            "，实际 " + std::to_string(cv1.conv_w->values.size()) + " / " +
                            std::to_string(cv1.conv_b->values.size()) + "）");
                }
                const std::string wn = n.name + ".cv1.w";
                const std::string bn = n.name + ".cv1.b";
                add_initializer(g, wn, {static_cast<std::int64_t>(mid),
                                        static_cast<std::int64_t>(ic), 1, 1},
                                cv1.conv_w->values);
                add_initializer(g, bn, {static_cast<std::int64_t>(mid)},
                                cv1.conv_b->values);
                init_count += 2;
                elems += want + midc;
                auto cn = std::make_shared<pnn::node>();
                cn->name = n.name + ".cv1.Conv";
                cn->op_type = "Conv";
                cn->input = {in_v, wn, bn};
                cn->output = {x0};
                cn->attribute = {attr_ints("kernel_shape", {1, 1}),
                                 attr_ints("strides", {1, 1}),
                                 attr_ints("pads", {0, 0, 0, 0}),
                                 attr_ints("dilations", {1, 1}),
                                 attr_int("group", 1)};
                g.node.push_back(cn);
            }

            // 2) mp1/mp2/mp3：三个同参 MaxPool 串行，x0 → x1 → x2 → x3
            std::vector<std::string> pool_out;
            pool_out.reserve(3);
            std::string prev = x0;
            for (int i = 0; i < 3; ++i) {
                const std::string tag_i = std::to_string(i + 1);
                const std::string mp_out = n.name + ".mp" + tag_i + ".out";
                auto mp = std::make_shared<pnn::node>();
                mp->name = n.name + ".mp" + tag_i + ".MaxPool";
                mp->op_type = "MaxPool";
                mp->input = {prev};
                mp->output = {mp_out};
                mp->attribute = {attr_ints("kernel_shape", {kk, kk}),
                                 attr_ints("strides", {1, 1}),
                                 attr_ints("pads", {pp, pp, pp, pp}),
                                 attr_int("ceil_mode", 0)};
                g.node.push_back(mp);
                pool_out.push_back(mp_out);
                prev = mp_out;
            }

            // 3) Concat 4 路（序与 forward 的 cat([x0,x1,x2,x3]) 一致）
            const std::string cat_out = n.name + ".cat";
            {
                auto c = std::make_shared<pnn::node>();
                c->name = n.name + ".Concat";
                c->op_type = "Concat";
                c->input = {x0, pool_out[0], pool_out[1], pool_out[2]};
                c->output = {cat_out};
                c->attribute = {attr_int("axis", 1)};
                g.node.push_back(c);
            }

            // 4) cv2 CBS（4×mid → oc，1×1）→ 图里的 sppf 输出张量（out_v 不变）
            auto r = emit_std_cbs(g, n.name, cv2, midc * 4, occ, 1, 1, 0,
                                  n.name + ".cv2", cat_out, out_v, init_count, elems);
            if (!r.ok()) return r;
            continue;
        }

        // ── detect_head：标准域分解（T4-B2；C4 标准域硬要求，不用自定义域）──────────
        // 结构与权重序逐层对齐 DetectHeadOperator::setup / forward_multi：
        //   逐尺度 [cls 分支, reg 分支]（权重槽序 = CompositeOperator::parameters() 的
        //   递归序：scale-major，每尺度先 cls 再 reg；每支深度 1 是 w/b 两槽，深度 3 是
        //   CBS 的 w/b/γ/β 四个槽 ×2 + 末层 w/b 两槽）→ 逐尺度展平 Reshape →
        //   跨尺度 Concat(axis=2) → 单份 DFL → cls Sigmoid → 出口 Concat(axis=1)。
        // DFL 与出口是 matcher::recognize_detect_head 的识别判据（识别侧把 DFL 表达收进
        // reg_max 参数、把 cls 的 Sigmoid 概率丢弃、按 decode_folded 语义回吸成单个
        // 复合节点），目标形状与 anchor 权重取 graph_ir 的同一组函数，保证两侧同源。
        // 标准子图不承载 raw 块顺序：官方出口固定是 [dbox(4), cls(nc)]，导入侧也不写
        // block_order 键，故只支持缺省 cls_first；reg_first 确定性拒绝（不静默丢语义）。
        if (n.op_key == "detect_head") {
            std::int64_t nc = 0, rm = 0, depth = 1;
            std::vector<std::int64_t> in_ch_list, cls_ch_list, reg_ch_list;
            if (!int_param(n.params, "num_classes", nc) ||
                !int_param(n.params, "reg_max", rm) ||
                !int_list_param(n.params, "in_channels_list", in_ch_list)) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1032 导出失败：detect_head 节点 " + n.name +
                        " 缺结构参数（in_channels_list / num_classes / reg_max）");
            }
            (void)int_param(n.params, "branch_depth", depth);
            if (depth != 1 && depth != 3) depth = 1;  // 与 setup 同一回落口径
            (void)int_list_param(n.params, "cls_branch_channels", cls_ch_list);
            (void)int_list_param(n.params, "reg_branch_channels", reg_ch_list);
            std::string block_order = "cls_first";
            (void)str_param(n.params, "block_order", block_order);
            if (nc <= 0 || rm <= 0) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1032 导出失败：detect_head 节点 " + n.name +
                        " 结构参数非法（num_classes / reg_max 均须为正）");
            }
            if (block_order == "reg_first") {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1032 导出失败：detect_head 节点 " + n.name +
                        " 的 block_order=reg_first 无法用标准算子子图等价表达（标准出口"
                        "固定 [dbox, cls] 且导入侧不写该键）——本轮只支持缺省 cls_first，"
                        "不静默丢 raw 块顺序");
            }
            const std::size_t scales = in_ch_list.size();
            if (scales == 0 || scales != n.inputs.size()) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1032 导出失败：detect_head 节点 " + n.name + " 的尺度数与数据输入数"
                    "不符（in_channels_list " + std::to_string(scales) + " 项 / 数据输入 " +
                        std::to_string(n.inputs.size()) + " 个）");
            }
            // 数据输入（端口序）与逐尺度输入通道：形状必须已推导且与 in_channels_list 一致
            std::vector<std::size_t> scale_in(scales);
            std::vector<std::string> data_v(scales);
            {
                std::size_t si = 0;
                for (const auto& [port, v] : n.inputs) {
                    (void)port;
                    const auto* sh = shape_of(v);
                    if (!sh || sh->size() != 4) {
                        return mylib::result<void>::failure(
                            mylib::error_code::invalid_argument,
                            "V3C1032 导出失败：detect_head 节点 " + n.name + " 的第 " +
                                std::to_string(si) + " 个输入不是 NCHW 四维（无形状）");
                    }
                    if ((*sh)[1] != in_ch_list[si]) {
                        return mylib::result<void>::failure(
                            mylib::error_code::invalid_argument,
                            "V3C1032 导出失败：detect_head 节点 " + n.name + " 的第 " +
                                std::to_string(si) + " 个输入通道数 " + std::to_string((*sh)[1]) +
                                " 与 in_channels_list[" + std::to_string(si) + "]=" +
                                std::to_string(in_ch_list[si]) + " 不符");
                    }
                    scale_in[si] = static_cast<std::size_t>(in_ch_list[si]);
                    data_v[si] = v;
                    ++si;
                }
            }
            // 分支中间通道：深度 3 才用；缺省公式与 DetectHeadOperator::setup 逐字一致
            // （reg = max(16, in/4, reg_max)；cls = max(in, min(num_classes, 100))）。
            std::vector<std::size_t> cls_mid(scales), reg_mid(scales);
            for (std::size_t s = 0; s < scales; ++s) {
                const int ic = static_cast<int>(in_ch_list[s]);
                const int reg_fb = std::max({16, ic / 4, static_cast<int>(rm)});
                const int cls_fb = std::max(ic, std::min(static_cast<int>(nc), 100));
                const bool cls_ok = s < cls_ch_list.size() && cls_ch_list[s] > 0;
                const bool reg_ok = s < reg_ch_list.size() && reg_ch_list[s] > 0;
                cls_mid[s] = static_cast<std::size_t>(cls_ok ? cls_ch_list[s] : cls_fb);
                reg_mid[s] = static_cast<std::size_t>(reg_ok ? reg_ch_list[s] : reg_fb);
            }
            // 权重槽数先整体核：每支 depth=1 两槽（w/b）、depth=3 十槽（CBS×2 的四槽各一
            // + 末层 w/b），running 每 CBS 一项。不符 ⇒ V3C1032（不静默补/截）。
            const std::size_t per_branch_params = (depth == 1) ? 2 : 10;
            const std::size_t per_branch_running = (depth == 1) ? 0 : 2;
            const std::size_t expect_params = scales * 2 * per_branch_params;
            const std::size_t expect_running = scales * 2 * per_branch_running;
            if (nw->params.size() != expect_params ||
                nw->running_mean.size() != expect_running ||
                nw->running_var.size() != expect_running) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1032 导出失败：detect_head 节点 " + n.name + " 权重槽数不符（参数 " +
                        std::to_string(nw->params.size()) + " / running " +
                        std::to_string(nw->running_mean.size()) + "·" +
                        std::to_string(nw->running_var.size()) + "；按深度 " +
                        std::to_string(depth) + " × " + std::to_string(scales) +
                        " 尺度 × 2 分支应为 " + std::to_string(expect_params) + " 参数 + " +
                        std::to_string(expect_running) + " running）");
            }

            const std::size_t ncc = static_cast<std::size_t>(nc);
            const std::size_t regc = static_cast<std::size_t>(rm) * 4;
            std::vector<std::string> cls_raw(scales), reg_raw(scales);
            for (std::size_t s = 0; s < scales; ++s) {
                for (std::size_t which = 0; which < 2; ++which) {
                    const bool is_cls = (which == 0);
                    const std::size_t out_c = is_cls ? ncc : regc;
                    const std::string bscope = n.name + ".s" + std::to_string(s) +
                                               (is_cls ? ".cls" : ".reg");
                    const std::size_t pbase = (s * 2 + which) * per_branch_params;
                    std::string cur = data_v[s];
                    std::size_t tail_in = scale_in[s];
                    if (depth == 3) {
                        const std::size_t mid_c = is_cls ? cls_mid[s] : reg_mid[s];
                        const std::size_t rbase = (s * 2 + which) * 2;
                        for (std::size_t ci = 0; ci < 2; ++ci) {
                            cbs_weights w;
                            const std::size_t po = pbase + ci * 4;
                            w.conv_w = &nw->params[po + 0];
                            w.conv_b = &nw->params[po + 1];
                            w.gamma = &nw->params[po + 2];
                            w.beta = &nw->params[po + 3];
                            w.mean = &nw->running_mean[rbase + ci];
                            w.var = &nw->running_var[rbase + ci];
                            // detect_head 内部 BN 的 epsilon 固定 1e-5（不可注入），
                            // emit_std_cbs 写的就是这个常量。
                            const std::string cscope = bscope + ".cv" + std::to_string(ci + 1);
                            const std::string l_out = cscope + ".out";
                            const std::size_t l_in = (ci == 0) ? scale_in[s] : mid_c;
                            auto r = emit_std_cbs(g, n.name, w, l_in, mid_c, 3, 1, 1, cscope,
                                                  cur, l_out, init_count, elems);
                            if (!r.ok()) return r;
                            cur = l_out;
                        }
                        tail_in = mid_c;
                    }
                    std::string& dst = is_cls ? cls_raw[s] : reg_raw[s];
                    dst = bscope + ".out";
                    auto r = emit_std_conv_bias(
                        g, n.name, &nw->params[pbase + per_branch_params - 2],
                        &nw->params[pbase + per_branch_params - 1], tail_in, out_c, 1, 1, 0,
                        bscope, cur, dst, init_count, elems);
                    if (!r.ok()) return r;
                }
            }

            // 逐尺度展平：跨尺度空间尺寸不同，必须先展平再拼（与官方导出同口径）。
            // 目标形状 = 识别侧匹配常量（detect_reg_flat_shape / detect_cls_flat_shape）。
            const std::string reg_flat_shape = n.name + ".regflat.shape";
            const std::string cls_flat_shape = n.name + ".clsflat.shape";
            add_int64_initializer(g, reg_flat_shape, {3},
                                  ver::detect_reg_flat_shape(static_cast<std::size_t>(rm)));
            add_int64_initializer(g, cls_flat_shape, {3},
                                  ver::detect_cls_flat_shape(ncc));
            init_count += 2;
            std::vector<std::string> reg_flat(scales), cls_flat(scales);
            for (std::size_t s = 0; s < scales; ++s) {
                const std::string sscope = n.name + ".s" + std::to_string(s);
                reg_flat[s] = sscope + ".reg.flat";
                cls_flat[s] = sscope + ".cls.flat";
                auto rr = std::make_shared<pnn::node>();
                rr->name = sscope + ".reg.Reshape";
                rr->op_type = "Reshape";
                rr->input = {reg_raw[s], reg_flat_shape};
                rr->output = {reg_flat[s]};
                g.node.push_back(rr);
                auto cr = std::make_shared<pnn::node>();
                cr->name = sscope + ".cls.Reshape";
                cr->op_type = "Reshape";
                cr->input = {cls_raw[s], cls_flat_shape};
                cr->output = {cls_flat[s]};
                g.node.push_back(cr);
            }

            // 跨尺度 reg 拼接（axis=2：各尺度展平后 [N, 4*reg_max, -1] 沿锚点轴拼）
            const std::string reg_cat = n.name + ".reg_cat";
            {
                auto c = std::make_shared<pnn::node>();
                c->name = n.name + ".reg.Concat";
                c->op_type = "Concat";
                c->input = reg_flat;
                c->output = {reg_cat};
                c->attribute = {attr_int("axis", 2)};
                g.node.push_back(c);
            }

            // 单份 DFL（先拼再 DFL，故 anchor Conv 只有一份）：
            //   [N,4*reg_max,A] → Reshape [N,4,reg_max,A] → Transpose [N,reg_max,4,A]
            //   → Softmax(axis=1) → Conv(1x1, 权重 = arange(reg_max)，无偏置)
            //   → [N,1,4,A] → Reshape [N,4,A] = dbox
            const std::string dscope = n.name + ".dfl";
            const std::string r1 = dscope + ".reshape1";
            const std::string tr = dscope + ".transpose";
            const std::string sm = dscope + ".softmax";
            const std::string anchor_out = dscope + ".anchor";
            const std::string dbox = dscope + ".out";
            {
                const std::string shape1 = dscope + ".shape1";
                add_int64_initializer(g, shape1, {4},
                                      ver::dfl_reshape_in_shape(static_cast<std::size_t>(rm)));
                ++init_count;
                auto rs = std::make_shared<pnn::node>();
                rs->name = dscope + ".Reshape";
                rs->op_type = "Reshape";
                rs->input = {reg_cat, shape1};
                rs->output = {r1};
                g.node.push_back(rs);

                auto tp = std::make_shared<pnn::node>();
                tp->name = dscope + ".Transpose";
                tp->op_type = "Transpose";
                tp->input = {r1};
                tp->output = {tr};
                tp->attribute = {attr_ints("perm", {0, 2, 1, 3})};
                g.node.push_back(tp);

                auto sx = std::make_shared<pnn::node>();
                sx->name = dscope + ".Softmax";
                sx->op_type = "Softmax";
                sx->input = {tr};
                sx->output = {sm};
                sx->attribute = {attr_int("axis", 1)};
                g.node.push_back(sx);

                // anchor 权重 = arange(reg_max)（识别侧按 dfl_anchor 逐值校验）
                const std::string wn = dscope + ".w";
                add_initializer(g, wn,
                                {1, static_cast<std::int64_t>(rm), 1, 1},
                                ver::dfl_anchor(static_cast<std::size_t>(rm)));
                ++init_count;
                elems += static_cast<std::size_t>(rm);

                auto cv = std::make_shared<pnn::node>();
                cv->name = dscope + ".Conv";
                cv->op_type = "Conv";
                cv->input = {sm, wn};
                cv->output = {anchor_out};
                cv->attribute = {attr_ints("kernel_shape", {1, 1}),
                                 attr_ints("strides", {1, 1}),
                                 attr_ints("pads", {0, 0, 0, 0}),
                                 attr_ints("dilations", {1, 1}),
                                 attr_int("group", 1)};
                g.node.push_back(cv);

                const std::string shape2 = dscope + ".shape2";
                add_int64_initializer(g, shape2, {3}, ver::dfl_reshape_out_shape());
                ++init_count;
                auto ro = std::make_shared<pnn::node>();
                ro->name = dscope + ".out.Reshape";
                ro->op_type = "Reshape";
                ro->input = {anchor_out, shape2};
                ro->output = {dbox};
                g.node.push_back(ro);
            }

            // cls 跨尺度拼接 → Sigmoid → 出口 Concat([dbox, cls_prob], axis=1)
            const std::string cls_cat = n.name + ".cls_cat";
            {
                auto c = std::make_shared<pnn::node>();
                c->name = n.name + ".cls.Concat";
                c->op_type = "Concat";
                c->input = cls_flat;
                c->output = {cls_cat};
                c->attribute = {attr_int("axis", 2)};
                g.node.push_back(c);

                const std::string cls_prob = n.name + ".cls_prob";
                auto sg = std::make_shared<pnn::node>();
                sg->name = n.name + ".cls.Sigmoid";
                sg->op_type = "Sigmoid";
                sg->input = {cls_cat};
                sg->output = {cls_prob};
                g.node.push_back(sg);

                auto out = std::make_shared<pnn::node>();
                out->name = n.name + ".out.Concat";
                out->op_type = "Concat";
                out->input = {dbox, cls_prob};
                out->output = {out_v};
                out->attribute = {attr_int("axis", 1)};
                g.node.push_back(out);
            }
            continue;
        }

        // ── pose_head：标准域分解（T2 修复轮；C4 标准域硬要求，不用自定义域）──────────
        // 结构与权重序逐层对齐 PoseHeadOperator::setup / forward_multi，并与
        // matcher::recognize_kpt_branch 的识别判据同源：
        //   逐尺度 [CBS x (branch_depth-1), 1x1 Conv 尾] → Reshape [0,3K,-1] →
        //   Concat(axis=2) → Reshape [0,K,3,-1] → xy/vis 切片、2x、anchor、stride、
        //   Sigmoid → Concat(xy, vis, axis=2) → Reshape [0,3K,-1]。
        // 形状/切片/锚点/步长常量取 graph_ir 的共享函数；参数或权重槽不自洽 ⇒ V3C1032。
        if (n.op_key == "pose_head") {
            std::int64_t kc = 0, bd = 0;
            std::vector<std::int64_t> kpt_shape, strides, in_ch, cbs_ch;
            if (!int_param(n.params, "kpt_channels", kc) ||
                !int_param(n.params, "branch_depth", bd) ||
                !int_list_param(n.params, "kpt_shape", kpt_shape) ||
                !int_list_param(n.params, "strides", strides) ||
                !int_list_param(n.params, "in_channels_list", in_ch) ||
                !int_list_param(n.params, "cbs_channels", cbs_ch)) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1032 导出失败：pose_head 节点 " + n.name +
                        " 缺结构参数（kpt_channels / kpt_shape / strides / "
                        "in_channels_list / decode_folded / branch_depth / cbs_channels）");
            }
            const auto bad = [&n](const std::string& why) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1032 导出失败：pose_head 节点 " + n.name + " " + why);
            };
            const bool decode_folded = bool_param(n.params, "decode_folded", false);
            if (!decode_folded) {
                return bad("的 decode_folded 必须为 true（标准子图只表达图内已解码的 "
                           "letterbox 像素 + vis sigmoid；不做二次解码）");
            }
            if (kpt_shape.size() != 2 || kpt_shape[0] < 1 || kpt_shape[1] != 3) {
                return bad("的 kpt_shape 非法（须为 [K,3]，K >= 1）");
            }
            const std::size_t kpt_points = static_cast<std::size_t>(kpt_shape[0]);
            if (kc <= 0 || kc != kpt_shape[0] * 3) {
                return bad("的 kpt_channels=" + std::to_string(kc) +
                           " 与 kpt_shape=[" + std::to_string(kpt_shape[0]) +
                           ",3] 不互洽（期望 3K=" + std::to_string(kpt_shape[0] * 3) + "）");
            }
            if (strides.size() != 3 || strides[0] <= 0 || strides[1] <= 0 ||
                strides[2] <= 0) {
                return bad("的 strides 必须是 3 个正整数（三尺度）");
            }
            if (!(strides[0] < strides[1] && strides[1] < strides[2])) {
                return bad("的 strides 必须严格递增（v3 识别侧锚点/步长自证要求）");
            }
            if (in_ch.size() != 3 || in_ch[0] <= 0 || in_ch[1] <= 0 || in_ch[2] <= 0) {
                return bad("的 in_channels_list 必须是 3 个正整数（三尺度）");
            }
            if (bd < 1) {
                return bad("的 branch_depth 必须是正整数（>=1）");
            }
            const std::size_t bds = static_cast<std::size_t>(bd);
            if (cbs_ch.size() != bds * 3) {
                return bad("的 cbs_channels 长度 " + std::to_string(cbs_ch.size()) +
                           " 与 3 x branch_depth=" + std::to_string(bds * 3) + " 不一致");
            }
            for (std::size_t i = 0; i < cbs_ch.size(); ++i) {
                if (cbs_ch[i] <= 0) {
                    return bad("的 cbs_channels[" + std::to_string(i) + "] 必须为正");
                }
            }
            for (std::size_t s = 0; s < 3; ++s) {
                if (cbs_ch[s * bds + bds - 1] != kc) {
                    return bad("的尺度 " + std::to_string(s) + " 尾层通道 " +
                               std::to_string(cbs_ch[s * bds + bds - 1]) +
                               " 与 kpt_channels=" + std::to_string(kc) +
                               " 不一致（cbs_channels 末项必须 = 3K）");
                }
            }
            if (n.inputs.size() != 3) {
                return bad("需要三尺度输入（实际 " + std::to_string(n.inputs.size()) +
                           " 个）");
            }
            const std::size_t expect_params = 3 * ((bds - 1) * 4 + 2);
            const std::size_t expect_running = 3 * (bds - 1);
            if (nw->params.size() != expect_params ||
                nw->running_mean.size() != expect_running ||
                nw->running_var.size() != expect_running) {
                return bad("权重槽数不符（参数 " + std::to_string(nw->params.size()) +
                           " / running " + std::to_string(nw->running_mean.size()) +
                           "·" + std::to_string(nw->running_var.size()) +
                           "；按 branch_depth=" + std::to_string(bd) +
                           " × 3 尺度应为 " + std::to_string(expect_params) + " 参数 + " +
                           std::to_string(expect_running) + " running）");
            }
            // 数据输入（端口序）与逐尺度特征图尺寸：形状必须已推导且通道匹配
            std::vector<std::string> data_v(3);
            std::vector<std::size_t> fh(3), fw(3);
            {
                std::size_t si = 0;
                for (const auto& [port, v] : n.inputs) {
                    (void)port;
                    const auto* sh = shape_of(v);
                    if (!sh || sh->size() != 4) {
                        return bad("的第 " + std::to_string(si) +
                                   " 个输入不是 NCHW 四维（无形状）");
                    }
                    if ((*sh)[1] != in_ch[si]) {
                        return bad("的第 " + std::to_string(si) + " 个输入通道数 " +
                                   std::to_string((*sh)[1]) + " 与 in_channels_list[" +
                                   std::to_string(si) + "]=" +
                                   std::to_string(in_ch[si]) + " 不符");
                    }
                    if ((*sh)[2] <= 0 || (*sh)[3] <= 0) {
                        return bad("的第 " + std::to_string(si) +
                                   " 个输入空间维非正（导出需要静态特征图尺寸）");
                    }
                    data_v[si] = v;
                    fh[si] = static_cast<std::size_t>((*sh)[2]);
                    fw[si] = static_cast<std::size_t>((*sh)[3]);
                    ++si;
                }
            }
            // 锚点/步长自证：导出图输入维须静态，且 H_s = H_in / stride_s、W_s = W_in /
            // stride_s（与 matcher 识别侧读出的 strides 常量分段口径一致）。
            if (opts.input_dims.size() != 4 || opts.input_dims[2] <= 0 ||
                opts.input_dims[3] <= 0) {
                return bad("的标准导出要求静态 NCHW 图输入维（opts.input_dims 含正 H/W）");
            }
            for (std::size_t s = 0; s < 3; ++s) {
                const std::int64_t st = strides[s];
                const std::int64_t want_h = opts.input_dims[2] / st;
                const std::int64_t want_w = opts.input_dims[3] / st;
                if (want_h <= 0 || want_w <= 0 ||
                    static_cast<std::int64_t>(fh[s]) != want_h ||
                    static_cast<std::int64_t>(fw[s]) != want_w) {
                    return bad("的尺度 " + std::to_string(s) + " 特征图 " +
                               std::to_string(fh[s]) + "x" + std::to_string(fw[s]) +
                               " 与输入维/stride（" + std::to_string(opts.input_dims[2]) +
                               "x" + std::to_string(opts.input_dims[3]) + " / " +
                               std::to_string(st) + " = " + std::to_string(want_h) + "x" +
                               std::to_string(want_w) + "）不自洽，无法通过 v3 前端回读");
                }
            }

            // 1) 逐尺度分支（权重槽按 scale-major：每 CBS 4 参数 + 1 running，尾层 2 参数）
            std::vector<std::string> raw_v(3);
            std::size_t pidx = 0;
            std::size_t ridx = 0;
            for (std::size_t s = 0; s < 3; ++s) {
                std::string cur = data_v[s];
                std::size_t layer_in = static_cast<std::size_t>(in_ch[s]);
                const std::size_t base = s * bds;
                for (std::size_t b = 0; b + 1 < bds; ++b) {
                    const std::size_t out_c = static_cast<std::size_t>(cbs_ch[base + b]);
                    cbs_weights w;
                    w.conv_w = &nw->params[pidx + 0];
                    w.conv_b = &nw->params[pidx + 1];
                    w.gamma = &nw->params[pidx + 2];
                    w.beta = &nw->params[pidx + 3];
                    w.mean = &nw->running_mean[ridx];
                    w.var = &nw->running_var[ridx];
                    pidx += 4;
                    ++ridx;
                    const std::string cscope = n.name + ".s" + std::to_string(s) +
                                               ".cv" + std::to_string(b + 1);
                    const std::string l_out = cscope + ".out";
                    auto r = emit_std_cbs(g, n.name, w, layer_in, out_c, 3, 1, 1,
                                          cscope, cur, l_out, init_count, elems);
                    if (!r.ok()) return r;
                    cur = l_out;
                    layer_in = out_c;
                }
                const std::size_t tail_out =
                    static_cast<std::size_t>(cbs_ch[base + bds - 1]);
                const std::string tscope = n.name + ".s" + std::to_string(s) + ".tail";
                raw_v[s] = n.name + ".s" + std::to_string(s) + ".raw";
                auto r = emit_std_conv_bias(g, n.name, &nw->params[pidx + 0],
                                            &nw->params[pidx + 1], layer_in, tail_out,
                                            1, 1, 0, tscope, cur, raw_v[s], init_count,
                                            elems);
                if (!r.ok()) return r;
                pidx += 2;
            }
            if (pidx != expect_params || ridx != expect_running) {
                return bad("权重槽切分后计数与结构不一致（内部错误）");
            }

            // 2) 跨尺度拼接口径与解码常量（graph_ir 共享函数，与 matcher 同源）
            std::vector<std::pair<std::size_t, std::size_t>> hw_runs;
            hw_runs.reserve(3);
            for (std::size_t s = 0; s < 3; ++s) hw_runs.emplace_back(fh[s], fw[s]);
            const std::size_t anchors =
                fh[0] * fw[0] + fh[1] * fw[1] + fh[2] * fw[2];
            const std::vector<float> anchor_vals = ver::pose_anchor_grid(hw_runs);
            const std::vector<int> stride_ints = {static_cast<int>(strides[0]),
                                                  static_cast<int>(strides[1]),
                                                  static_cast<int>(strides[2])};
            const std::vector<float> stride_vals =
                ver::pose_stride_values(stride_ints, hw_runs);

            // 3) 逐尺度 Reshape [0,3K,-1] → Concat(axis=2)
            const std::vector<int64_t> flat_shape =
                ver::pose_kpt_flat_shape(static_cast<std::size_t>(kc));
            const std::vector<int64_t> mid_shape = ver::pose_kpt_mid_shape(kpt_points);
            std::vector<std::string> flat_v(3);
            for (std::size_t s = 0; s < 3; ++s) {
                const std::string sscope = n.name + ".s" + std::to_string(s);
                const std::string shape_n = sscope + ".flat.shape";
                add_int64_initializer(g, shape_n, {3}, flat_shape);
                ++init_count;
                flat_v[s] = sscope + ".flat";
                auto rs = std::make_shared<pnn::node>();
                rs->name = sscope + ".Reshape";
                rs->op_type = "Reshape";
                rs->input = {raw_v[s], shape_n};
                rs->output = {flat_v[s]};
                g.node.push_back(rs);
            }
            const std::string kpt_cat = n.name + ".kpt_cat";
            {
                auto c = std::make_shared<pnn::node>();
                c->name = n.name + ".kpt.Concat";
                c->op_type = "Concat";
                c->input = flat_v;
                c->output = {kpt_cat};
                c->attribute = {attr_int("axis", 2)};
                g.node.push_back(c);
            }

            // 4) 展开 Reshape [0,K,3,-1] 与 xy/vis 切片（图内折叠的 kpts_decode）
            const std::string mid_shape_n = n.name + ".kpt_mid.shape";
            add_int64_initializer(g, mid_shape_n, {4}, mid_shape);
            ++init_count;
            const std::string kpt_mid = n.name + ".kpt_mid";
            {
                auto rs = std::make_shared<pnn::node>();
                rs->name = n.name + ".MidReshape";
                rs->op_type = "Reshape";
                rs->input = {kpt_cat, mid_shape_n};
                rs->output = {kpt_mid};
                g.node.push_back(rs);
            }
            auto add_slice = [&](const std::string& tag,
                                 const ver::pose_kpt_slice_spec& spec,
                                 const std::string& out_name) {
                const std::string prefix = n.name + "." + tag;
                const std::string n_starts = prefix + ".starts";
                const std::string n_ends = prefix + ".ends";
                const std::string n_axes = prefix + ".axes";
                const std::string n_steps = prefix + ".steps";
                add_int64_initializer(g, n_starts, {1}, spec.starts);
                add_int64_initializer(g, n_ends, {1}, spec.ends);
                add_int64_initializer(g, n_axes, {1}, spec.axes);
                add_int64_initializer(g, n_steps, {1}, spec.steps);
                init_count += 4;
                auto sl = std::make_shared<pnn::node>();
                sl->name = prefix + ".Slice";
                sl->op_type = "Slice";
                sl->input = {kpt_mid, n_starts, n_ends, n_axes, n_steps};
                sl->output = {out_name};
                g.node.push_back(sl);
            };
            const std::string xy_slice = n.name + ".xy_slice";
            const std::string vis_slice = n.name + ".vis_slice";
            add_slice("xy", ver::pose_kpt_xy_slice(), xy_slice);
            add_slice("vis", ver::pose_kpt_vis_slice(), vis_slice);

            const std::string vis_prob = n.name + ".vis_prob";
            {
                auto sg = std::make_shared<pnn::node>();
                sg->name = n.name + ".vis.Sigmoid";
                sg->op_type = "Sigmoid";
                sg->input = {vis_slice};
                sg->output = {vis_prob};
                g.node.push_back(sg);
            }
            const std::string scale2_n = n.name + ".scale2";
            add_initializer(g, scale2_n, {1}, {ver::kPoseKptCenterScale});
            const std::string anchor_n = n.name + ".anchor";
            add_initializer(g, anchor_n, {2, static_cast<std::int64_t>(anchors)},
                            anchor_vals);
            const std::string strides_n = n.name + ".strides";
            add_initializer(g, strides_n, {1, static_cast<std::int64_t>(anchors)},
                            stride_vals);
            init_count += 3;
            elems += 1 + anchor_vals.size() + stride_vals.size();

            const std::string xy_x2 = n.name + ".xy_x2";
            {
                auto m = std::make_shared<pnn::node>();
                m->name = n.name + ".xy.Mul2";
                m->op_type = "Mul";
                m->input = {xy_slice, scale2_n};
                m->output = {xy_x2};
                g.node.push_back(m);
            }
            const std::string xy_center = n.name + ".xy_center";
            {
                auto a = std::make_shared<pnn::node>();
                a->name = n.name + ".xy.AddAnchor";
                a->op_type = "Add";
                a->input = {xy_x2, anchor_n};
                a->output = {xy_center};
                g.node.push_back(a);
            }
            const std::string xy_pixels = n.name + ".xy_pixels";
            {
                auto m = std::make_shared<pnn::node>();
                m->name = n.name + ".xy.MulStride";
                m->op_type = "Mul";
                m->input = {xy_center, strides_n};
                m->output = {xy_pixels};
                g.node.push_back(m);
            }
            const std::string kpt_concat = n.name + ".kpt_concat";
            {
                auto c = std::make_shared<pnn::node>();
                c->name = n.name + ".KptConcat";
                c->op_type = "Concat";
                c->input = {xy_pixels, vis_prob};
                c->output = {kpt_concat};
                c->attribute = {attr_int("axis", 2)};
                g.node.push_back(c);
            }
            {
                const std::string out_shape_n = n.name + ".out.shape";
                add_int64_initializer(g, out_shape_n, {3}, flat_shape);
                ++init_count;
                auto ro = std::make_shared<pnn::node>();
                ro->name = n.name + ".out.Reshape";
                ro->op_type = "Reshape";
                ro->input = {kpt_concat, out_shape_n};
                ro->output = {out_v};
                g.node.push_back(ro);
            }
            continue;
        }

        auto node = std::make_shared<pnn::node>();
        node->name = n.name;
        node->op_type = "Conv";
        if (n.op_key == "conv2d") {
            std::int64_t oc = 0, ic = 0, k = 0, s = 1, p = 0;
            if (!int_param(n.params, "out_channels", oc) ||
                !int_param(n.params, "in_channels", ic) ||
                !int_param(n.params, "kernel_size", k)) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1032 导出失败：conv2d 节点 " + n.name + " 缺结构参数");
            }
            (void)int_param(n.params, "stride", s);
            (void)int_param(n.params, "padding", p);
            if (nw->params.size() != 2) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1032 导出失败：conv2d 节点 " + n.name + " 权重槽数 " +
                        std::to_string(nw->params.size()) + " != 2");
            }
            const WeightTensor& w = nw->params[0];
            const WeightTensor& b = nw->params[1];
            if (w.values.size() != static_cast<std::size_t>(oc * ic * k * k) ||
                b.values.size() != static_cast<std::size_t>(oc)) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1032 导出失败：conv2d 节点 " + n.name + " 权重元素数与结构不符");
            }
            const std::string wn = next_tensor_name(n.name, "w");
            const std::string bn = next_tensor_name(n.name, "b");
            add_initializer(g, wn, {oc, ic, k, k}, w.values);
            add_initializer(g, bn, {oc}, b.values);
            init_count += 2;
            elems += w.values.size() + b.values.size();
            node->op_type = "Conv";
            node->input = {in_v, wn, bn};
            node->attribute = {attr_ints("kernel_shape", {k, k}),
                               attr_ints("strides", {s, s}),
                               attr_ints("pads", {p, p, p, p}),
                               attr_ints("dilations", {1, 1}),
                               attr_int("group", 1)};
        } else if (n.op_key == "batch_norm") {
            std::int64_t nf = 0;
            if (!int_param(n.params, "num_features", nf)) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1032 导出失败：batch_norm 节点 " + n.name + " 缺 num_features");
            }
            if (nw->params.size() != 2 || nw->running_mean.size() != 1 ||
                nw->running_var.size() != 1) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1032 导出失败：batch_norm 节点 " + n.name +
                        " 权重槽数不符（需 2 参数 + 1 mean + 1 var）");
            }
            const WeightTensor& gamma = nw->params[0];
            const WeightTensor& beta = nw->params[1];
            const WeightTensor& mean = nw->running_mean[0];
            const WeightTensor& var = nw->running_var[0];
            if (gamma.values.size() != static_cast<std::size_t>(nf) ||
                beta.values.size() != static_cast<std::size_t>(nf) ||
                mean.values.size() != static_cast<std::size_t>(nf) ||
                var.values.size() != static_cast<std::size_t>(nf)) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1032 导出失败：batch_norm 节点 " + n.name + " 统计长度与 num_features 不符");
            }
            const std::string gn = next_tensor_name(n.name, "gamma");
            const std::string bnat = next_tensor_name(n.name, "beta");
            const std::string mn = next_tensor_name(n.name, "mean");
            const std::string vn = next_tensor_name(n.name, "var");
            add_initializer(g, gn, {nf}, gamma.values);
            add_initializer(g, bnat, {nf}, beta.values);
            add_initializer(g, mn, {nf}, mean.values);
            add_initializer(g, vn, {nf}, var.values);
            init_count += 4;
            elems += gamma.values.size() + beta.values.size() + mean.values.size() +
                     var.values.size();
            node->op_type = "BatchNormalization";
            node->input = {in_v, gn, bnat, mn, vn};
            node->attribute = {attr_float(
                "epsilon", static_cast<float>(double_param(n.params, "eps", 1e-5)))};
        } else if (n.op_key == "silu") {
            if (!nw->params.empty()) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1032 导出失败：silu 节点 " + n.name + " 不应有参数槽");
            }
            const std::string sig = next_tensor_name(n.name, "sig");
            auto sn = std::make_shared<pnn::node>();
            sn->name = n.name + ".sigmoid";
            sn->op_type = "Sigmoid";
            sn->input = {in_v};
            sn->output = {sig};
            g.node.push_back(sn);
            node->op_type = "Mul";
            node->input = {in_v, sig};
        } else if (n.op_key == "concat") {
            std::int64_t axis = 1;
            (void)int_param(n.params, "dim", axis);
            node->op_type = "Concat";
            node->input.clear();
            for (const auto& [port, v] : n.inputs) {
                (void)port;
                node->input.push_back(v);
            }
            node->attribute = {attr_int("axis", axis)};
        } else if (n.op_key == "upsample") {
            std::int64_t f = 2;
            (void)int_param(n.params, "scale_factor", f);
            std::string mode = "nearest";
            (void)str_param(n.params, "mode", mode);
            const std::string sc = next_tensor_name(n.name, "scales");
            add_initializer(g, sc, {4}, {1.0f, 1.0f, static_cast<float>(f),
                                         static_cast<float>(f)});
            ++init_count;
            elems += 4;
            node->op_type = "Resize";
            node->input = {in_v, "", sc};
            node->attribute = {attr_string("mode", mode),
                               attr_string("coordinate_transformation_mode", "asymmetric"),
                               attr_string("nearest_mode", "floor")};
        } else if (n.op_key == "max_pool2d") {
            std::int64_t k = 0, s = 1, p = 0;
            (void)int_param(n.params, "kernel_size", k);
            (void)int_param(n.params, "stride", s);
            (void)int_param(n.params, "padding", p);
            node->op_type = "MaxPool";
            node->input = {in_v};
            node->attribute = {attr_ints("kernel_shape", {k, k}),
                               attr_ints("strides", {s, s}),
                               attr_ints("pads", {p, p, p, p}),
                               attr_int("ceil_mode", 0)};
        } else {
            return mylib::result<void>::failure(
                mylib::error_code::unsupported,
                "V3C1030 导出失败：节点 " + n.name + " 的算子 " + n.op_key + " 不支持");
        }
        node->output = {out_v};
        g.node.push_back(node);
    }

    // 自定义域 opset import：T4-B2 起所有复合算子都已标准域分解 ⇒ custom_count 恒 0，
    // 本守卫永不写入 com.mylib.v3 声明（保留守卫是为了让不变量在代码里显式可见）。
    if (custom_count > 0) {
        model->opset_import.push_back({kCustomDomain, kCustomDomainVersion, true});
    }

    // 图输出（IR 声明序；单输出拼接与多输出同路径）
    for (const auto& o : ir.outputs) {
        const auto* sh = shape_of(o);
        if (!sh) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "V3C1031 导出失败：图输出 " + o + " 无形状");
        }
        g.output.push_back(make_vi(o, *sh));
    }
    if (g.output.empty()) {
        return mylib::result<void>::failure(mylib::error_code::invalid_argument,
                                            "V3C1030 导出失败：IR 无输出");
    }

    const std::u8string u8 = path.u8string();
    const std::string utf8_path(reinterpret_cast<const char*>(u8.data()), u8.size());

    // 落盘分两步：先由自研序列化器拿到 protobuf 字节，再按宽字符路径写文件
    //（不走 pnn::to_file 的窄字符重载，原因见下）。
    auto buf = pnn::to_buffer(*model);
    if (!buf.ok()) {
        return mylib::result<void>::failure(
            mylib::error_code::io_error,
            "V3C1033 导出写盘失败: " + utf8_path + "（序列化失败: " + buf.error_string() +
                "）");
    }
    const std::vector<uint8_t>& bytes = buf.value();

    // 落盘走 CRT 的宽字符入口：MSVC 的 std::ofstream 窄字符串重载把 UTF-8 字节当 ANSI
    // 代码页解释，含中文的工作区路径打不开文件。Windows 下 _wfopen 收 UTF-16 路径；
    // 其他平台退回窄字符 fopen（路径本身已是本机编码）。
#ifdef _WIN32
    std::FILE* fp = _wfopen(path.c_str(), L"wb");
#else
    std::FILE* fp = std::fopen(path.string().c_str(), "wb");
#endif
    if (fp == nullptr) {
        const int err = errno;
        unsigned long dos = 0;
        _get_doserrno(&dos);
        return mylib::result<void>::failure(
            mylib::error_code::io_error,
            "V3C1033 导出写盘失败: " + utf8_path +
                "（无法写入 ONNX 文件：打开失败 errno=" + std::to_string(err) + " " +
                std::strerror(err) + ", dos=" + std::to_string(dos) + "）");
    }
    const std::size_t wrote = std::fwrite(bytes.data(), 1, bytes.size(), fp);
    const int close_rc = std::fclose(fp);
    if (wrote != bytes.size() || close_rc != 0) {
        const int err = errno;
        unsigned long dos = 0;
        _get_doserrno(&dos);
        return mylib::result<void>::failure(
            mylib::error_code::io_error,
            "V3C1033 导出写盘失败: " + utf8_path + "（写入 " +
                std::to_string(wrote) + "/" + std::to_string(bytes.size()) +
                " 字节时失败, errno=" + std::to_string(err) + ", dos=" + std::to_string(dos) +
                "）");
    }

    if (report) {
        report->nodes = g.node.size();
        // initializers = 全部 initializer 条目（含 Reshape 目标形状这类整型常量）；
        // elements 只统计 float 权重载荷（卷积/BN 权重 + Resize scales + DFL anchor），
        // 整型形状常量不进该窗口。
        report->initializers = init_count;
        report->elements = elems;
        report->outputs = g.output.size();
        report->custom_nodes = custom_count;
        report->ir_hash = canonical_hash;
    }
    return mylib::result<void>::success();
}

}  // namespace AI::neural_network::v3::frontend

