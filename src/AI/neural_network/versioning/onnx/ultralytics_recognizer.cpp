// ultralytics_recognizer.cpp - 标准算子图 → 内部融合 DAG 的反向识别实现（T3）
//
// 取值纪律（勿改）：
// - **规则只从 graph_ir 来**：骨架识别按 `op_expand_table()` 的条目分派，每还原一个内部
//   算子都用 `verify_sequence()` 与 `expand_sequence()` 逐项自证；恒等 BN 用
//   `bn_identity_*` / `is_identity_bn()`，卷积重排用 `conv_weight_from_onnx()`，DFL 锚点用
//   `dfl_anchor()`，结构形状用 `detect_*_flat_shape()` / `dfl_reshape_*()`。本文件不写第二
//   份映射表 —— 导出侧一改，这里立刻自证失败（红），而不是悄悄认错。
// - **只读输入模型**：`parser::onnx::model` 全程 const；产出是内存态 config + 权重。
// - **不静默降级**：任何一处不认识都写进 `recognizer_report::unrecognized` 并给确定性
//   状态码；官方 decode 段的丢弃也是"识别出的形态"（见 absorb_decode_segment）。
// - **不改算子**：不新增/不改算子实现，只填已有算子的 `Parameter` 与 BN running 统计。

#include "AI/neural_network/versioning/onnx/ultralytics_recognizer.h"

#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/composite_operator.h"
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/versioning/checkpoint_io.h"
#include "AI/neural_network/versioning/onnx/onnx_selfdesc.h"
#include "parser/onnx/onnx_parser.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace AI::neural_network::versioning::onnx {

namespace {

namespace pnn = parser::onnx;

// 图输入在内部"张量句柄"里的占位（emit_value 的返回哨兵；不写成 connection）
constexpr const char* kInputHandle = "@graph_input";

// 官方 exporter 在 DFL 之后那段 dist2bbox×stride 解码用到的算子集合。
// 依据：仓内真实 yolov8n.onnx 实测（`onnx_export.md §8.1` 的 Mul/Concat 差额账）——
// 段内只有 Shape/Gather/Constant/Slice/Sub/Add/Div/Mul/Concat，**不含** Reshape/Transpose/
// Softmax/Conv/Sigmoid/Resize/Split。凡超出该集合 → 不当作解码段，按未识别处理。
bool is_decode_op(const std::string& op) {
    static const std::set<std::string> kSet = {
        "Constant", "Shape", "Gather", "Slice", "Sub", "Add", "Div", "Mul", "Concat",
    };
    return kSet.count(op) != 0;
}

// 该内部算子形态是否被映射表声明为"T3 可识别"（`op_expand_rule::recognisable`）。
// 这是识别入口的**门禁**：T2 若把某形态标成不可识别，识别器立刻拒绝而不是照旧硬认。
bool recognisable_form(const char* internal_type) {
    const op_expand_rule* rule = find_op_expand_rule(internal_type);
    return rule != nullptr && rule->recognisable;
}

// ==============================================================================
// 张量 payload 读取（float / double / int64 / int32；typed 与 raw 两种存法都认）
// ==============================================================================

bool tensor_floats(const pnn::tensor& t, std::vector<float>& out) {
    out.clear();
    const size_t n = t.element_count();
    const int32_t dt = t.data_type;
    const auto dtv = [dt](pnn::data_type v) { return dt == static_cast<int32_t>(v); };
    if (dtv(pnn::data_type::float_)) {
        if (!t.float_data.empty()) { out = t.float_data; return out.size() == n; }
        if (t.has_raw && t.raw_data.size() == n * sizeof(float)) {
            out.resize(n);
            if (n) std::memcpy(out.data(), t.raw_data.data(), t.raw_data.size());
            return true;
        }
        return n == 0;
    }
    if (dtv(pnn::data_type::double_)) {
        out.assign(t.double_data.begin(), t.double_data.end());
        return out.size() == n;
    }
    if (dtv(pnn::data_type::int64) || dtv(pnn::data_type::int32)) {
        std::vector<int64_t> iv;
        if (dtv(pnn::data_type::int64)) {
            if (!t.int64_data.empty()) iv = t.int64_data;
            else if (t.has_raw && t.raw_data.size() == n * sizeof(int64_t)) {
                iv.resize(n);
                if (n) std::memcpy(iv.data(), t.raw_data.data(), t.raw_data.size());
            } else return n == 0;
        } else {
            for (int32_t v : t.int32_data) iv.push_back(static_cast<int64_t>(v));
            if (iv.empty() && t.has_raw && t.raw_data.size() == n * sizeof(int32_t)) {
                iv.resize(n);
                if (n) std::memcpy(iv.data(), t.raw_data.data(), t.raw_data.size());
            }
        }
        out.assign(iv.begin(), iv.end());
        return out.size() == n;
    }
    return false;
}

bool tensor_ints(const pnn::tensor& t, std::vector<int64_t>& out) {
    out.clear();
    const size_t n = t.element_count();
    const int32_t dt = t.data_type;
    const auto dtv = [dt](pnn::data_type v) { return dt == static_cast<int32_t>(v); };
    if (dtv(pnn::data_type::int64) || dtv(pnn::data_type::int32)) {
        std::vector<float> f;
        if (!tensor_floats(t, f)) return false;
        out.reserve(f.size());
        for (float v : f) out.push_back(static_cast<int64_t>(std::llround(v)));
        return out.size() == n;
    }
    if (dtv(pnn::data_type::float_) || dtv(pnn::data_type::double_)) {
        std::vector<float> f;
        if (!tensor_floats(t, f)) return false;
        out.reserve(f.size());
        for (float v : f) out.push_back(static_cast<int64_t>(std::llround(v)));
        return out.size() == n;
    }
    return false;
}

// 属性读取
std::vector<int64_t> attr_ints(const pnn::node& n, const char* name, bool& found) {
    found = false;
    const pnn::attribute* a = n.find_attribute(name);
    if (!a) return {};
    found = true;
    return a->ints;
}

bool attr_int(const pnn::node& n, const char* name, int64_t& out, bool& found) {
    found = false;
    const pnn::attribute* a = n.find_attribute(name);
    if (!a) return false;
    found = true;
    out = a->i;
    return true;
}

std::string attr_string(const pnn::node& n, const char* name, bool& found) {
    found = false;
    const pnn::attribute* a = n.find_attribute(name);
    if (!a) return {};
    found = true;
    return a->s;
}

std::string node_display_name(const pnn::node& n, size_t idx) {
    return n.name.empty() ? ("<unnamed#" + std::to_string(idx) + ">") : n.name;
}

// 常量判定：int64 常量序列是否等于给定序列（Reshape 目标形状 / Split 分段等）
bool seq_equals(const std::vector<int64_t>& a, const std::vector<int64_t>& b) {
    return a == b;
}

// 形状约定：第一维为 batch（0 = "保持" 或 1），后续逐位相等；最后一维允许 -1/正数
bool matches_reshape_shape(const std::vector<int64_t>& got, const std::vector<int64_t>& want) {
    if (got.size() != want.size() || got.empty()) return false;
    for (size_t i = 0; i < got.size(); ++i) {
        const int64_t w = want[i];
        const int64_t g = got[i];
        if (i == 0) {
            // 官方导出用静态 `[1, ...]`，本库导出用 `[0, ...]`（保持 batch）；两者等价（batch=1）
            if (!((w == 0 || w == 1) && (g == 0 || g == 1))) return false;
            continue;
        }
        if (w == -1) {
            if (g == 0) return false;   // 该维必须展平，不能"保持"
            continue;
        }
        if (w > 0) {
            if (g != w) return false;
        }
    }
    return true;
}

// ==============================================================================
// 识别中间结构
// ==============================================================================

// 单个卷积（标准图 Conv 节点）
struct conv_unit {
    std::string input;   // conv 的数据输入张量名
    std::string out;     // conv 的输出张量名
    size_t in_c = 0, out_c = 0;
    size_t k = 0, stride = 1, pad = 0;
    std::vector<float> weight;  // 库内布局 [O, I*K*K]
    std::vector<float> bias;    // [O]
    const pnn::node* node = nullptr;
};

// CBS（Conv[→BatchNormalization]→SiLU）单元；seq 为该单元展开的标准算子名序列
struct cbs_unit {
    conv_unit conv;
    // BN 承载：无论标准图里有没有 BN 节点，识别结果都要带一组 γ/β/μ/σ² 与 ε ——
    // 有 BN 节点就如实搬运（并归一到恒等常量，若判定为恒等 BN）；没有就补恒等四元组。
    float bn_eps = 1e-5f;
    std::vector<float> gamma, beta, mean, var;
    std::vector<std::string> seq;  // {"Conv",("BatchNormalization",)"Sigmoid","Mul"}
};

// 检测头单分支（cls 或 reg）
struct branch_unit {
    std::string data_input;
    size_t depth = 0;                  // 0 → branch_depth=1；2 → branch_depth=3
    std::vector<cbs_unit> cbs;         // 输入 → 输出序
    conv_unit tail;                    // 1×1 末端卷积（无激活）
    std::vector<std::string> seq;      // 发射序（CBS×n + Conv）
};

// DFL 表达识别结果
struct dfl_unit {
    size_t reg_max = 0;
    size_t scales = 0;
    std::vector<std::string> reg_flat;   // 逐尺度 reg 展平张量（跨尺度拼接的入边序）
};

// ==============================================================================
// 识别器
// ==============================================================================

class recognizer {
public:
    recognizer(const pnn::model& m, recognizer_report& rep) : m_(m), rep_(rep) {}

    mylib::result<recognized_network> run();

private:
    // 状态码短名（类内大量使用，避免每处写 recognizer_status::）
    static constexpr recognizer_status st_ok = recognizer_status::ok;
    static constexpr recognizer_status st_empty_graph = recognizer_status::empty_graph;
    static constexpr recognizer_status st_fused_graph_input = recognizer_status::fused_graph_input;
    static constexpr recognizer_status st_unsupported_op = recognizer_status::unsupported_op;
    static constexpr recognizer_status st_unrecognized_pattern =
        recognizer_status::unrecognized_pattern;
    static constexpr recognizer_status st_unsupported_variant =
        recognizer_status::unsupported_variant;
    static constexpr recognizer_status st_bad_attribute = recognizer_status::bad_attribute;
    static constexpr recognizer_status st_bad_tensor = recognizer_status::bad_tensor;
    static constexpr recognizer_status st_leftover_nodes = recognizer_status::leftover_nodes;
    // ── 索引与查询 ──
    const pnn::graph& graph() const { return *m_.graph; }
    const pnn::node* node_at(int idx) const {
        return (idx >= 0 && static_cast<size_t>(idx) < graph().node.size())
                   ? graph().node[static_cast<size_t>(idx)].get()
                   : nullptr;
    }
    int producer_index(const std::string& t) const {
        auto it = producer_.find(t);
        return it == producer_.end() ? -1 : it->second;
    }
    const pnn::node* producer(const std::string& t) const {
        return node_at(producer_index(t));
    }
    const pnn::tensor* initializer(const std::string& t) const {
        auto it = inits_.find(t);
        return it == inits_.end() ? nullptr : it->second;
    }
    bool is_constant_output(const std::string& t) const {
        if (initializer(t)) return true;
        const pnn::node* n = producer(t);
        return n && n->op_type == "Constant";
    }
    // 消费者的节点数（分支归属判据：分支内的 CBS 输出在整图里只有一个消费者；
    // 分支的入口张量被同一尺度的 cls 与 reg 两个头同时消费）
    size_t consumer_count(const std::string& t) const {
        auto it = consumers_.find(t);
        return it == consumers_.end() ? 0 : it->second.size();
    }
    // 常量读取：Constant 节点被读到时**同时标记消费**（它是图的组成部分，不是数据流源）
    bool constant_floats(const std::string& t, std::vector<float>& out) {
        if (const pnn::tensor* init = initializer(t)) return tensor_floats(*init, out);
        const pnn::node* n = producer(t);
        if (!n || n->op_type != "Constant") return false;
        const pnn::attribute* a = n->find_attribute(std_attr::kValue);
        if (!a || !a->t) return false;
        const bool ok = tensor_floats(*a->t, out);
        if (ok) mark(n);
        return ok;
    }
    bool constant_ints(const std::string& t, std::vector<int64_t>& out) {
        if (const pnn::tensor* init = initializer(t)) return tensor_ints(*init, out);
        const pnn::node* n = producer(t);
        if (!n || n->op_type != "Constant") return false;
        const pnn::attribute* a = n->find_attribute(std_attr::kValue);
        if (!a || !a->t) return false;
        const bool ok = tensor_ints(*a->t, out);
        if (ok) mark(n);
        return ok;
    }

    // ── 消费标记 ──
    void mark(const pnn::node* n) {
        const int idx = index_of(n);
        if (idx >= 0) consumed_[static_cast<size_t>(idx)] = true;
    }
    int index_of(const pnn::node* n) const {
        if (!n) return -1;
        for (size_t i = 0; i < graph().node.size(); ++i) {
            if (graph().node[i].get() == n) return static_cast<int>(i);
        }
        return -1;
    }

    // ── 失败上报（首个失败点；末尾统一补剩余节点清单）──
    bool fail(recognizer_status st, const pnn::node* n, const std::string& reason) {
        if (failed_) return false;
        failed_ = true;
        rep_.status = st;
        rep_.detail = reason;
        unrecognized_node u;
        if (n) {
            u.name = node_display_name(*n, static_cast<size_t>(std::max(0, index_of(n))));
            u.op_type = n->op_type;
        } else {
            u.name = "<graph>";
        }
        u.reason = reason;
        rep_.unrecognized.push_back(std::move(u));
        return false;
    }

    // ── 发射内部算子 ──
    size_t add_op(const std::string& type, const std::vector<std::string>& deps) {
        OperatorConfig oc;
        oc.type = type;
        oc.name = type + "_" + std::to_string(++counters_[type]);
        net_.config.operators.push_back(oc);
        recognized_operator ro;
        ro.name = oc.name;
        ro.type = type;
        net_.operators.push_back(std::move(ro));
        for (const auto& d : deps) {
            if (d.empty() || d == kInputHandle) continue;   // 图输入不写 connection
            Connection c;
            c.from = d;
            c.to = oc.name;
            c.input_index = -1;
            net_.config.connections.push_back(c);
        }
        return net_.operators.size() - 1;
    }

    static void push_param(recognized_operator& ro, const std::vector<size_t>& shape,
                           std::vector<float> values) {
        recognized_tensor t;
        t.shape = shape;
        t.values = std::move(values);
        ro.params.push_back(std::move(t));
    }
    static void push_running(recognized_operator& ro, const std::vector<float>& mean,
                             const std::vector<float>& var) {
        recognized_tensor m;
        m.shape = {mean.size()};
        m.values = mean;
        ro.running_mean.push_back(std::move(m));
        recognized_tensor v;
        v.shape = {var.size()};
        v.values = var;
        ro.running_var.push_back(std::move(v));
    }

    // ── 逐层识别 ──
    bool parse_conv(const pnn::node& n, conv_unit& u, std::string& err);
    bool recognize_cbs(const std::string& out_tensor, cbs_unit& u);
    bool recognize_plain_conv(const std::string& out_tensor, conv_unit& u);
    bool recognize_branch(const std::string& out_tensor, branch_unit& b);
    bool absorb_decode_segment(const std::string& boxes_tensor, std::string& dfl_out,
                               size_t& dropped_nodes);
    bool recognize_dfl(const std::string& dfl_out, dfl_unit& d);
    bool recognize_detect_head(const std::string& out_tensor);

    // 顶层数据流递归：返回"产出该张量的内部算子名"（图输入返回 kInputHandle）
    std::string emit_value(const std::string& tensor);

    bool emit_c2f(const std::string& out_tensor, const cbs_unit& cv2);
    bool emit_sppf(const std::string& out_tensor, const cbs_unit& cv2);
    std::string emit_concat(const pnn::node& n);
    std::string emit_upsample(const pnn::node& n);

    // ── 数据 ──
    const pnn::model& m_;
    recognizer_report& rep_;
    std::map<std::string, int> producer_;
    std::map<std::string, std::vector<int>> consumers_;
    std::map<std::string, const pnn::tensor*> inits_;
    std::vector<bool> consumed_;
    std::map<std::string, size_t> counters_;   // 算子名序号
    std::map<std::string, std::string> emitted_;  // 张量 → 内部算子名（记忆化）
    std::string input_name_;
    bool identity_bn_synthesized_ = false;   // 是否为"官方已熔融 BN"补过恒等 BN
    recognized_network net_;
    bool failed_ = false;
};

// ==============================================================================
// 卷积解析（标准 ONNX Conv → 库内 conv2d）
// ==============================================================================

bool recognizer::parse_conv(const pnn::node& n, conv_unit& u, std::string& err) {
    u.node = &n;
    u.out = n.output.empty() ? std::string() : n.output[0];
    if (n.input.size() < 2 || n.input.size() > 3) {
        err = "Conv 的输入数应为 (X, W[, B])，实际 " + std::to_string(n.input.size());
        return false;
    }
    u.input = n.input[0];

    // 权重：[O, I, K, K]
    const pnn::tensor* w = initializer(n.input[1]);
    if (!w) {
        err = "Conv 的权重不是 initializer（标准图要求静态权重）: " + n.input[1];
        return false;
    }
    if (w->dims.size() != 4) {
        err = "Conv 权重维度数应为 4（OIHW），实际 " + std::to_string(w->dims.size());
        return false;
    }
    for (int64_t d : w->dims) {
        if (d <= 0) {
            err = "Conv 权重维度含非正数（不支持动态权重）";
            return false;
        }
    }
    u.out_c = static_cast<size_t>(w->dims[0]);
    u.in_c = static_cast<size_t>(w->dims[1]);
    const size_t kh = static_cast<size_t>(w->dims[2]);
    const size_t kw = static_cast<size_t>(w->dims[3]);
    if (kh != kw) {
        err = "Conv 权重非方形核（" + std::to_string(kh) + "×" + std::to_string(kw) +
              "），库内 Conv2dOperator 不支持";
        return false;
    }
    u.k = kh;

    std::vector<float> w_floats;
    if (!tensor_floats(*w, w_floats)) {
        err = "Conv 权重无法读取为 float: " + n.input[1];
        return false;
    }
    auto w4 = conv_weight_from_onnx(w_floats, u.out_c, u.in_c, u.k);
    if (!w4.ok()) {
        err = w4.message();
        return false;
    }
    u.weight = std::move(w4.value());

    // 偏置：缺省补零（库内 conv2d 恒有 bias Parameter）
    u.bias.assign(u.out_c, 0.0f);
    if (n.input.size() == 3 && !n.input[2].empty()) {
        const pnn::tensor* b = initializer(n.input[2]);
        std::vector<float> b_vals;
        if (!constant_floats(n.input[2], b_vals)) {
            err = "Conv 的偏置无法读取为 float（需为 initializer 或 Constant）: " + n.input[2];
            return false;
        }
        if (b_vals.size() != u.out_c) {
            err = "Conv 偏置元数与输出通道不符（" + std::to_string(b_vals.size()) + " vs " +
                  std::to_string(u.out_c) + "）";
            return false;
        }
        u.bias = std::move(b_vals);
        (void)b;
    }

    // 属性：kernel_shape / strides / pads / dilations / group
    bool found = false;
    const std::vector<int64_t> ks = attr_ints(n, std_attr::kKernelShape, found);
    if (found) {
        if (ks.size() != 2 || ks[0] != static_cast<int64_t>(u.k) ||
            ks[1] != static_cast<int64_t>(u.k)) {
            err = "Conv 的 kernel_shape 与权重形状不一致";
            return false;
        }
    }
    const std::vector<int64_t> st = attr_ints(n, std_attr::kStrides, found);
    u.stride = 1;
    if (found) {
        if (st.size() != 2 || st[0] != st[1] || st[0] <= 0) {
            err = "Conv 的 strides 只支持两维相等且为正（库内单 stride）";
            return false;
        }
        u.stride = static_cast<size_t>(st[0]);
    }
    const std::vector<int64_t> dil = attr_ints(n, std_attr::kDilations, found);
    if (found) {
        if (dil.size() != 2 || dil[0] != 1 || dil[1] != 1) {
            err = "Conv 的 dilations 只支持 {1,1}（库内 Conv2dOperator 无膨胀）";
            return false;
        }
    }
    int64_t group = 1;
    bool group_found = false;
    if (attr_int(n, std_attr::kGroup, group, group_found)) {
        if (group != 1) {
            err = "Conv 的 group 只支持 1（库内不支持分组卷积）";
            return false;
        }
    }
    const std::vector<int64_t> pads = attr_ints(n, std_attr::kPads, found);
    u.pad = 0;
    if (found) {
        if (pads.size() != 4 || pads[0] != pads[1] || pads[1] != pads[2] || pads[2] != pads[3] ||
            pads[0] < 0) {
            err = "Conv 的 pads 只支持四边相等且非负（库内单 padding）";
            return false;
        }
        u.pad = static_cast<size_t>(pads[0]);
    }
    // 几何自洽：pads = (k-1)/2 且 stride=1 或 2（yolov8 全部满足：3×3/s1/p1、3×3/s2/p1、1×1/s1/p0）
    const size_t expect_pad = (u.k == 1) ? 0 : (u.k - 1) / 2;
    if (u.pad != expect_pad) {
        err = "Conv 的 padding=" + std::to_string(u.pad) + " 与核 " + std::to_string(u.k) +
              " 的\"同尺寸/半尺寸\"约定不符（期望 " + std::to_string(expect_pad) + "）";
        return false;
    }
    return true;
}

// ==============================================================================
// CBS：Mul(Sigmoid) → Conv[→BatchNormalization]
// ==============================================================================

bool recognizer::recognize_cbs(const std::string& out_tensor, cbs_unit& u) {
    if (!recognisable_form("conv_bn_silu")) {
        fail(st_unsupported_variant, nullptr,
             "映射表把 conv_bn_silu 标记为不可识别（op_expand_rule::recognisable=false）");
        return false;
    }
    const pnn::node* mul = producer(out_tensor);
    if (!mul) {
        std::string err = "张量没有生产者: " + out_tensor;
        fail(st_bad_tensor, nullptr, err);
        return false;
    }
    if (mul->op_type != "Mul" || mul->input.size() != 2) {
        std::string err =
            "不是 CBS 的末端（期望 Mul(x, σ(x))，实际 " + mul->op_type + "）";
        fail(st_unrecognized_pattern, mul, err);
        return false;
    }
    mark(mul);

    // 找出 Sigmoid 侧与 x 侧
    std::string sig_in;
    std::string x;
    const pnn::node* sig = nullptr;
    const pnn::node* n0 = producer(mul->input[0]);
    const pnn::node* n1 = producer(mul->input[1]);
    if (n0 && n0->op_type == "Sigmoid") { sig = n0; sig_in = mul->input[1]; x = mul->input[1]; }
    if (n1 && n1->op_type == "Sigmoid") { sig = n1; sig_in = mul->input[0]; x = mul->input[0]; }
    if (!sig) {
        std::string err = "Mul 的两路输入都没有 Sigmoid（不是 SiLU 形态）";
        fail(st_unrecognized_pattern, mul, err);
        return false;
    }
    if (sig->input.size() != 1 || sig->input[0] != sig_in) {
        std::string err = "Sigmoid 的输入与 Mul 的另一路不同一张量（不是 SiLU 形态）";
        fail(st_unrecognized_pattern, sig, err);
        return false;
    }
    mark(sig);

    // x 的生产者：Conv 或 BatchNormalization
    const pnn::node* xn = producer(x);
    if (!xn) {
        std::string err = "SiLU 的输入没有生产者: " + x;
        fail(st_bad_tensor, sig, err);
        return false;
    }
    u.seq = {"Conv"};
    if (xn->op_type == "BatchNormalization") {
        if (xn->input.size() != 5) {
            std::string err = "BatchNormalization 输入数应为 (X, γ, β, μ, σ²)，实际 " +
                              std::to_string(xn->input.size());
            fail(st_bad_attribute, xn, err);
            return false;
        }
        u.bn_eps = kBnIdentityEps;
        if (const pnn::attribute* eps_attr = xn->find_attribute(std_attr::kEpsilon)) {
            u.bn_eps = eps_attr->f;
        }
        if (!constant_floats(xn->input[1], u.gamma) || !constant_floats(xn->input[2], u.beta) ||
            !constant_floats(xn->input[3], u.mean) || !constant_floats(xn->input[4], u.var)) {
            std::string err = "BatchNormalization 的 γ/β/μ/σ² 无法读取为 float";
            fail(st_bad_tensor, xn, err);
            return false;
        }
        const std::string conv_out = xn->input[0];
        mark(xn);
        const pnn::node* cn = producer(conv_out);
        if (!cn || cn->op_type != "Conv") {
            std::string err = "BatchNormalization 的输入不是 Conv（标准 CBS 形态要求 Conv→BN）";
            fail(st_unrecognized_pattern, xn, err);
            return false;
        }
        std::string err;
        if (!parse_conv(*cn, u.conv, err)) {
            fail(st_bad_attribute, cn, err);
            return false;
        }
        mark(cn);
        if (u.gamma.size() != u.conv.out_c || u.beta.size() != u.conv.out_c ||
            u.mean.size() != u.conv.out_c || u.var.size() != u.conv.out_c) {
            std::string err = "BatchNormalization 的通道数与前置 Conv 输出通道不一致";
            fail(st_bad_attribute, xn, err);
            return false;
        }
        // 恒等 BN 判据复用 graph_ir；判定成立时把四元组**归一到规范常量**（与"图里没有 BN"
        // 的情形同一组数），避免不同导出器在容差内的浮点抖动进入权重表。非恒等则原样保留。
        if (is_identity_bn(u.gamma, u.beta, u.mean, u.var, u.bn_eps)) {
            u.gamma = bn_identity_scale(u.conv.out_c, u.bn_eps);
            u.beta = bn_zeros(u.conv.out_c);
            u.mean = bn_zeros(u.conv.out_c);
            u.var = bn_ones(u.conv.out_c);
        }
        u.seq = {"Conv", "BatchNormalization", "Sigmoid", "Mul"};
    } else if (xn->op_type == "Conv") {
        std::string err;
        if (!parse_conv(*xn, u.conv, err)) {
            fail(st_bad_attribute, xn, err);
            return false;
        }
        mark(xn);
        // 标准图无 BN 节点 ⇒ 按恒等 BN 约定补一组（官方导出已把 BN 融进 Conv）。
        // 序列自证仍按**库内 CBS 的展开形态**（Conv→BN→Sig→Mul）比对：这里的 BN 就是
        // 下面补出的恒等 BN，导出侧一改（例如去掉 BN）本用例立刻红，识别不会悄悄认错。
        u.bn_eps = kBnIdentityEps;
        u.gamma = bn_identity_scale(u.conv.out_c, u.bn_eps);
        u.beta = bn_zeros(u.conv.out_c);
        u.mean = bn_zeros(u.conv.out_c);
        u.var = bn_ones(u.conv.out_c);
        u.seq = {"Conv", "BatchNormalization", "Sigmoid", "Mul"};
        if (!identity_bn_synthesized_) identity_bn_synthesized_ = true;
    } else {
        std::string err = "SiLU 的输入不是 Conv / BatchNormalization（实际 " + xn->op_type + "）";
        fail(st_unrecognized_pattern, xn, err);
        return false;
    }

    // 序列自证：该单元等价于映射表的 conv_bn_silu 形态（识别侧补的恒等 BN 也计入）
    if (!verify_sequence(u.seq, "conv_bn_silu", expand_shape{}).ok()) {
        std::string err =
            "CBS 的标准算子序列与映射表 conv_bn_silu 不一致（实际 [" + join_op_sequence(u.seq) +
            "]）——导出与识别规则不得各写一套";
        fail(st_unrecognized_pattern, mul, err);
        return false;
    }
    return true;
}

bool recognizer::recognize_plain_conv(const std::string& out_tensor, conv_unit& u) {
    const pnn::node* n = producer(out_tensor);
    if (!n || n->op_type != "Conv") {
        std::string err = "期望 1×1 Conv 末端（检测分支尾），实际 " +
                          std::string(n ? n->op_type : "<无生产者>");
        fail(st_unrecognized_pattern, n, err);
        return false;
    }
    std::string err;
    if (!parse_conv(*n, u, err)) {
        fail(st_bad_attribute, n, err);
        return false;
    }
    if (u.k != 1 || u.stride != 1 || u.pad != 0) {
        fail(st_bad_attribute, n, "检测分支的末端卷积必须是 1×1/s1/p0");
        return false;
    }
    if (u.node->input.size() == 3) {
        // 末层 1×1 允许偏置（官方有）；库内 Conv2dOperator 恒有 bias，这里只校验读过即可
    }
    mark(n);
    return true;
}

// 检测分支：1×1 Conv（尾） ← n×CBS ← 数据输入
bool recognizer::recognize_branch(const std::string& out_tensor, branch_unit& b) {
    if (!recognize_plain_conv(out_tensor, b.tail)) return false;
    b.seq = {"Conv"};
    std::string cur = b.tail.input;
    std::vector<cbs_unit> rev;
    while (true) {
        const pnn::node* n = producer(cur);
        if (!n || n->op_type != "Mul") break;
        // 分支归属判据：分支内的 CBS 输出在整图里只有一个消费者；分支入口张量被同一尺度的
        // cls / reg 两个头同时消费 ⇒ 见到多消费者就停（branch_depth=1 时立刻停在入口）
        if (consumer_count(cur) != 1) break;
        const pnn::node* n0 = producer(n->input[0]);
        const pnn::node* n1 = producer(n->input.size() > 1 ? n->input[1] : std::string());
        const bool sig_pair = (n0 && n0->op_type == "Sigmoid") || (n1 && n1->op_type == "Sigmoid");
        if (!sig_pair) break;
        cbs_unit c;
        if (!recognize_cbs(cur, c)) return false;
        rev.push_back(std::move(c));
        cur = rev.back().conv.input;
        if (rev.size() > 4) {
            fail(st_unrecognized_pattern, n, "检测分支的 CBS 层数异常（>4），不可能是 yolov8 检测头");
            return false;
        }
    }
    b.cbs.assign(rev.rbegin(), rev.rend());   // 转成 输入 → 输出 序
    b.depth = b.cbs.size();
    b.data_input = cur;
    if (b.depth != 0 && b.depth != 2) {
        fail(st_unsupported_variant, b.tail.node,
             "检测分支深度只支持 0（branch_depth=1）或 2（branch_depth=3），实际 " +
                 std::to_string(b.depth) + " 层 CBS");
        return false;
    }
    if (consumer_count(cur) < 2) {
        fail(st_unrecognized_pattern, b.tail.node,
             "检测分支的入口张量只被 1 个节点消费——同一尺度的 cls 与 reg 两个头应同时消费它");
        return false;
    }
    // 通道链自洽：data → cbs1 → cbs2 → tail
    size_t expect_in = b.tail.in_c;
    for (size_t i = b.cbs.size(); i-- > 0;) {
        if (b.cbs[i].conv.out_c != expect_in) {
            fail(st_bad_attribute, b.cbs[i].conv.node, "检测分支通道链不连续（CBS 输出与下游输入不符）");
            return false;
        }
        expect_in = b.cbs[i].conv.in_c;
    }
    b.seq.clear();
    for (const auto& c : b.cbs) b.seq.insert(b.seq.end(), c.seq.begin(), c.seq.end());
    b.seq.emplace_back("Conv");
    return true;
}

// ==============================================================================
// 官方 decode 段吸收：DFL 之后的 dist2bbox×stride
// ==============================================================================

bool recognizer::absorb_decode_segment(const std::string& boxes_tensor, std::string& dfl_out,
                                       size_t& dropped_nodes) {
    dropped_nodes = 0;
    std::vector<std::string> stack{boxes_tensor};
    std::set<int> region;
    std::vector<std::string> externals;
    while (!stack.empty()) {
        const std::string t = stack.back();
        stack.pop_back();
        const int idx = producer_index(t);
        if (idx < 0) {                       // 无生产者：图输入或 initializer
            if (is_constant_output(t)) continue;
            if (std::find(externals.begin(), externals.end(), t) == externals.end()) {
                externals.push_back(t);
            }
            continue;
        }
        const pnn::node* n = node_at(idx);
        if (!n) continue;
        if (n->op_type == "Constant") {      // 常量节点：消费掉，不算区域外数据
            consumed_[static_cast<size_t>(idx)] = true;
            continue;
        }
        if (!is_decode_op(n->op_type)) {     // 解码段之外的算子 ⇒ 该张量是外部数据源
            if (std::find(externals.begin(), externals.end(), t) == externals.end()) {
                externals.push_back(t);
            }
            continue;
        }
        if (region.insert(idx).second) {
            for (const auto& in : n->input) {
                if (!in.empty()) stack.push_back(in);
            }
        }
    }
    for (int idx : region) consumed_[static_cast<size_t>(idx)] = true;
    dropped_nodes = region.size();
    if (externals.size() != 1) {
        std::string err =
            "检测头 box 分支的解码段识别失败：期望恰好一个外部数据源（DFL 输出），实际 " +
            std::to_string(externals.size());
        for (const auto& e : externals) err += " [" + e + "]";
        fail(st_unrecognized_pattern, producer(boxes_tensor), err);
        return false;
    }
    dfl_out = externals.front();
    return true;
}

// ==============================================================================
// DFL 表达：Reshape[0,4,reg_max,-1] → Transpose → Softmax → Transpose? → Conv(anchor)
//           → Reshape[0,4,-1]
// ==============================================================================

bool recognizer::recognize_dfl(const std::string& dfl_out, dfl_unit& d) {
    const pnn::node* reshape_out = producer(dfl_out);
    if (!reshape_out || reshape_out->op_type != "Reshape" || reshape_out->input.size() != 2) {
        fail(st_unrecognized_pattern, reshape_out,
             "DFL 出口不是 Reshape（库内 detect_head 的 DFL 表达以 Reshape[0,4,-1] 收尾）");
        return false;
    }
    std::vector<int64_t> out_shape;
    if (!constant_ints(reshape_out->input[1], out_shape)) {
        fail(st_bad_tensor, reshape_out, "DFL 出口 Reshape 的目标形状不是整型常量");
        return false;
    }
    if (!matches_reshape_shape(out_shape, dfl_reshape_out_shape())) {
        fail(st_bad_attribute, reshape_out, "DFL 出口 Reshape 的目标形状不是 [0|1, 4, -1]");
        return false;
    }
    mark(reshape_out);

    // anchor Conv：1×1、无 bias、权重 = arange(0, reg_max-1)
    const pnn::node* conv = producer(reshape_out->input[0]);
    if (!conv || conv->op_type != "Conv") {
        fail(st_unrecognized_pattern, conv, "DFL 出口 Reshape 的输入不是 Conv（DFL 用 Conv 表达）");
        return false;
    }
    if (conv->input.size() != 2) {
        fail(st_bad_attribute, conv, "DFL 的 anchor Conv 不该有偏置（输入应为 W, X 两个）");
        return false;
    }
    const pnn::tensor* w = initializer(conv->input[1]);
    if (!w || w->dims.size() != 4 || w->dims[0] != 1 || w->dims[2] != 1 || w->dims[3] != 1 ||
        w->dims[1] <= 0) {
        fail(st_bad_tensor, conv, "DFL 的 anchor Conv 权重形状不是 [1, reg_max, 1, 1]");
        return false;
    }
    const size_t reg_max = static_cast<size_t>(w->dims[1]);
    std::vector<float> anchor;
    if (!tensor_floats(*w, anchor)) {
        fail(st_bad_tensor, conv, "DFL 的 anchor 权重无法读取为 float");
        return false;
    }
    const std::vector<float> want = dfl_anchor(reg_max);
    for (size_t i = 0; i < want.size(); ++i) {
        if (std::fabs(anchor[i] - want[i]) > 1e-6f) {
            fail(st_bad_attribute, conv,
                 "DFL 的 anchor 权重不是 arange(0, reg_max-1)（graph_ir::dfl_anchor 判据）");
            return false;
        }
    }
    // kernel/stride/pad 必须是 1×1/s1/p0
    {
        bool found = false;
        const std::vector<int64_t> ks = attr_ints(*conv, std_attr::kKernelShape, found);
        if (found && (ks.size() != 2 || ks[0] != 1 || ks[1] != 1)) {
            fail(st_bad_attribute, conv, "DFL 的 anchor Conv 的 kernel_shape 不是 {1,1}");
            return false;
        }
    }
    mark(conv);
    d.reg_max = reg_max;

    // 自 Conv 向上：Transpose? → Softmax → Transpose? → Reshape[0,4,reg_max,-1] → Concat
    std::string cur = conv->input[0];
    const pnn::node* tp_rescale = producer(cur);
    if (tp_rescale && tp_rescale->op_type == "Transpose") {
        bool f = false;
        const std::vector<int64_t> perm = attr_ints(*tp_rescale, std_attr::kPerm, f);
        // 官方：Softmax 之后 [0,3,2,1]（把 reg_max 维搬到 channel 位）
        if (!f || perm.size() != 4 || !(seq_equals(perm, {0, 3, 2, 1}) ||
                                        seq_equals(perm, {0, 2, 1, 3}))) {
            fail(st_bad_attribute, tp_rescale, "DFL 的收尾 Transpose 的 perm 不是受支持的两种之一");
            return false;
        }
        mark(tp_rescale);
        cur = tp_rescale->input[0];
    }
    const pnn::node* softmax = producer(cur);
    if (!softmax || softmax->op_type != "Softmax") {
        fail(st_unrecognized_pattern, softmax, "DFL 段内没有 Softmax（沿 reg_max 归一）");
        return false;
    }
    {
        int64_t axis = 0;
        bool f = false;
        if (attr_int(*softmax, std_attr::kAxis, axis, f) && axis != 1 && axis != 3) {
            fail(st_bad_attribute, softmax, "DFL 的 Softmax 轴只支持 1 或 3（沿 reg_max 归一）");
            return false;
        }
    }
    mark(softmax);
    cur = softmax->input[0];
    const pnn::node* tp_pre = producer(cur);
    if (tp_pre && tp_pre->op_type == "Transpose") {
        bool f = false;
        const std::vector<int64_t> perm = attr_ints(*tp_pre, std_attr::kPerm, f);
        if (!f || perm.size() != 4 ||
            !(seq_equals(perm, {0, 3, 1, 2}) || seq_equals(perm, {0, 2, 1, 3}))) {
            fail(st_bad_attribute, tp_pre, "DFL 的入口 Transpose 的 perm 不是受支持的两种之一");
            return false;
        }
        mark(tp_pre);
        cur = tp_pre->input[0];
    }
    const pnn::node* reshape_in = producer(cur);
    if (!reshape_in || reshape_in->op_type != "Reshape" || reshape_in->input.size() != 2) {
        fail(st_unrecognized_pattern, reshape_in, "DFL 段内缺少 Reshape[0,4,reg_max,-1]");
        return false;
    }
    {
        std::vector<int64_t> shape;
        if (!constant_ints(reshape_in->input[1], shape)) {
            fail(st_bad_tensor, reshape_in, "DFL 入口 Reshape 的目标形状不是整型常量");
            return false;
        }
        if (!matches_reshape_shape(shape, dfl_reshape_in_shape(reg_max))) {
            fail(st_bad_attribute, reshape_in,
                 "DFL 入口 Reshape 的目标形状不是 [0|1, 4, reg_max, -1]");
            return false;
        }
    }
    mark(reshape_in);
    const pnn::node* reg_cat = producer(reshape_in->input[0]);
    if (!reg_cat || reg_cat->op_type != "Concat") {
        fail(st_unrecognized_pattern, reg_cat, "DFL 的输入不是跨尺度 reg 拼接（Concat）");
        return false;
    }
    {
        int64_t axis = 0;
        bool f = false;
        if (!attr_int(*reg_cat, std_attr::kAxis, axis, f) || (axis != 1 && axis != 2 && axis != -1)) {
            fail(st_bad_attribute, reg_cat, "跨尺度 reg 拼接不是沿通道/末轴（axis 需为 1/2/-1）");
            return false;
        }
    }
    mark(reg_cat);
    d.scales = reg_cat->input.size();
    for (const auto& t : reg_cat->input) {
        const pnn::node* r = producer(t);
        if (!r || r->op_type != "Reshape" || r->input.size() != 2) {
            fail(st_unrecognized_pattern, r, "reg 跨尺度拼接的输入不是逐尺度展平 Reshape");
            return false;
        }
        std::vector<int64_t> shape;
        if (!constant_ints(r->input[1], shape)) {
            fail(st_bad_tensor, r, "reg 展平 Reshape 的目标形状不是整型常量");
            return false;
        }
        if (!matches_reshape_shape(shape, detect_reg_flat_shape(reg_max))) {
            fail(st_bad_attribute, r, "reg 展平 Reshape 的目标形状不是 [0|1, 4*reg_max, -1]");
            return false;
        }
        mark(r);
        d.reg_flat.push_back(r->input[0]);
    }
    return true;
}

// ==============================================================================
// 检测头
// ==============================================================================

bool recognizer::recognize_detect_head(const std::string& out_tensor) {
    if (!recognisable_form("detect_head")) {
        fail(st_unsupported_variant, nullptr,
             "映射表把 detect_head 标记为不可识别（op_expand_rule::recognisable=false）");
        return false;
    }
    const pnn::node* out = producer(out_tensor);
    if (!out) {
        fail(st_bad_tensor, nullptr, "图输出张量没有生产者: " + out_tensor);
        return false;
    }
    if (out->op_type != "Concat" || out->input.size() != 2) {
        fail(st_unrecognized_pattern, out,
             "图输出不是 Concat(dbox, cls_prob)（标准 ultralytics 检测图的 output0 形态）");
        return false;
    }
    {
        int64_t axis = 0;
        bool f = false;
        if (!attr_int(*out, std_attr::kAxis, axis, f) || axis != 1) {
            fail(st_bad_attribute, out, "检测头出口 Concat 必须沿 axis=1 拼 dbox 与 cls");
            return false;
        }
    }
    mark(out);

    // cls 侧：Sigmoid(Concat(cls_flat × scales))
    const std::string cls_prob = out->input[1];
    const pnn::node* sig = producer(cls_prob);
    if (!sig || sig->op_type != "Sigmoid" || sig->input.size() != 1) {
        fail(st_unrecognized_pattern, sig, "检测头 cls 分支末端不是 Sigmoid");
        return false;
    }
    mark(sig);
    const pnn::node* cls_cat = producer(sig->input[0]);
    if (!cls_cat || cls_cat->op_type != "Concat") {
        fail(st_unrecognized_pattern, cls_cat, "cls 概率之前不是跨尺度拼接 Concat");
        return false;
    }
    {
        int64_t axis = 0;
        bool f = false;
        if (!attr_int(*cls_cat, std_attr::kAxis, axis, f) || (axis != 1 && axis != 2 && axis != -1)) {
            fail(st_bad_attribute, cls_cat, "跨尺度 cls 拼接不是沿通道/末轴（axis 需为 1/2/-1）");
            return false;
        }
    }
    mark(cls_cat);

    // box 侧：先吸收官方 decode 段，再识别 DFL
    std::string dfl_out;
    size_t dropped = 0;
    if (!absorb_decode_segment(out->input[0], dfl_out, dropped)) return false;
    dfl_unit dfl;
    if (!recognize_dfl(dfl_out, dfl)) return false;

    const size_t scales = dfl.scales;
    if (scales != 3) {
        fail(st_unsupported_variant, out,
             "只支持 yolov8 的三尺度检测头（实际 " + std::to_string(scales) +
                 " 尺度）——四尺度（P2）头等变体不做保证");
        return false;
    }
    if (cls_cat->input.size() != scales) {
        fail(st_unrecognized_pattern, cls_cat,
             "cls 跨尺度拼接的入数与 reg 侧不一致（" + std::to_string(cls_cat->input.size()) +
                 " vs " + std::to_string(scales) + "）");
        return false;
    }

    // cls 逐尺度展平：Reshape[0|1, nc, -1]
    std::vector<std::string> cls_tail(scales);
    size_t nc = 0;
    for (size_t s = 0; s < scales; ++s) {
        const pnn::node* r = producer(cls_cat->input[s]);
        if (!r || r->op_type != "Reshape" || r->input.size() != 2) {
            fail(st_unrecognized_pattern, r, "cls 跨尺度拼接的输入不是逐尺度展平 Reshape");
            return false;
        }
        std::vector<int64_t> shape;
        if (!constant_ints(r->input[1], shape)) {
            fail(st_bad_tensor, r, "cls 展平 Reshape 的目标形状不是整型常量");
            return false;
        }
        if (shape.size() != 3 || (shape[0] != 0 && shape[0] != 1) || shape[1] <= 0) {
            fail(st_bad_attribute, r, "cls 展平 Reshape 的目标形状不是 [0|1, nc, -1]");
            return false;
        }
        const size_t this_nc = static_cast<size_t>(shape[1]);
        if (s == 0) nc = this_nc;
        else if (this_nc != nc) {
            fail(st_bad_attribute, r, "逐尺度 cls 展平通道数不一致");
            return false;
        }
        mark(r);
        cls_tail[s] = r->input[0];
    }

    // 逐尺度分支：cls 与 reg 必须吃同一张特征图（尺度对齐的硬校验）
    std::vector<branch_unit> cls_branch(scales), reg_branch(scales);
    for (size_t s = 0; s < scales; ++s) {
        if (!recognize_branch(dfl.reg_flat[s], reg_branch[s])) return false;
        if (reg_branch[s].tail.out_c != dfl.reg_max * kDflSides) {
            fail(st_bad_attribute, reg_branch[s].tail.node,
                 "reg 分支末端输出通道数不等于 4*reg_max");
            return false;
        }
        if (!recognize_branch(cls_tail[s], cls_branch[s])) return false;
        if (cls_branch[s].tail.out_c != nc) {
            fail(st_bad_attribute, cls_branch[s].tail.node,
                 "cls 分支末端输出通道数不等于 nc");
            return false;
        }
        if (cls_branch[s].data_input != reg_branch[s].data_input) {
            fail(st_unrecognized_pattern, cls_branch[s].tail.node,
                 "同一尺度的 cls 与 reg 分支吃不同特征图（不是 yolov8 检测头形态）");
            return false;
        }
        if (cls_branch[s].depth != reg_branch[s].depth) {
            fail(st_unrecognized_pattern, cls_branch[s].tail.node, "cls/reg 分支深度不一致");
            return false;
        }
    }
    const size_t branch_depth = (reg_branch[0].depth == 0) ? 1 : 3;

    // 结构参数
    std::vector<int> in_channels;
    std::vector<int> cls_ch;
    std::vector<int> reg_ch;
    for (size_t s = 0; s < scales; ++s) {
        size_t in_c = 0;
        if (reg_branch[s].depth > 0) in_c = reg_branch[s].cbs.front().conv.in_c;
        else in_c = reg_branch[s].tail.in_c;
        in_channels.push_back(static_cast<int>(in_c));
        size_t c_ch = (cls_branch[s].depth > 0) ? cls_branch[s].cbs.front().conv.out_c
                                                : cls_branch[s].tail.out_c;
        size_t r_ch = (reg_branch[s].depth > 0) ? reg_branch[s].cbs.front().conv.out_c
                                                : reg_branch[s].tail.out_c;
        cls_ch.push_back(static_cast<int>(c_ch));
        reg_ch.push_back(static_cast<int>(r_ch));
        if (cls_branch[s].depth > 0 &&
            cls_branch[s].cbs.front().conv.in_c != in_c) {
            fail(st_bad_attribute, cls_branch[s].tail.node, "cls 分支输入通道与 reg 分支不一致");
            return false;
        }
    }

    // 锚点总数自洽（静态输入时）：Σ (S/stride)² 应等于展平后的 anchor 数
    {
        const pnn::graph& g = graph();
        const pnn::node* dfl_tail = producer(dfl_out);
        if (dfl_tail && dfl_tail->input.size() == 2 && !g.input.empty() && g.input[0].type &&
            g.input[0].type->tensor && g.input[0].type->tensor->shape.dim.size() == 4) {
            const auto& dims = g.input[0].type->tensor->shape.dim;
            const bool static_spatial = dims[2].dim_value_set && dims[3].dim_value_set;
            if (static_spatial) {
                const int64_t H = dims[2].dim_value;
                const int64_t W = dims[3].dim_value;
                if (H == W && H > 0 && H % 32 == 0) {
                    size_t expect = 0;
                    const int64_t strides[3] = {8, 16, 32};
                    for (int64_t st : strides) {
                        expect += static_cast<size_t>((H / st) * (W / st));
                    }
                    std::vector<int64_t> out_shape;
                    if (constant_ints(dfl_tail->input[1], out_shape) && out_shape.size() == 3 &&
                        out_shape[2] > 0 && static_cast<size_t>(out_shape[2]) != expect) {
                        fail(st_unsupported_variant, dfl_tail,
                             "DFL 出口的 anchor 数（" + std::to_string(out_shape[2]) +
                                 "）与三尺度假设 Σ(S/stride)²（" + std::to_string(expect) +
                                 "）不符——只支持 yolov8 的 8/16/32 三尺度");
                        return false;
                    }
                }
            }
        }
    }

    // 先发射上游数据流（后序：依赖在前），再追加检测头算子
    std::vector<std::string> deps(scales);
    for (size_t s = 0; s < scales; ++s) deps[s] = emit_value(reg_branch[s].data_input);
    if (failed_) return false;

    const size_t op_index = add_op("detect_head", deps);
    auto& oc = net_.config.operators[op_index];
    oc.params["in_channels_list"] = in_channels;
    oc.params["num_classes"] = static_cast<int>(nc);
    oc.params["reg_max"] = static_cast<int>(dfl.reg_max);
    oc.params["branch_depth"] = static_cast<int>(branch_depth);
    oc.params["cls_branch_channels"] = cls_ch;
    oc.params["reg_branch_channels"] = reg_ch;
    auto& ro = net_.operators[op_index];
    for (size_t s = 0; s < scales; ++s) {
        const branch_unit* pair[2] = {&cls_branch[s], &reg_branch[s]};
        for (const branch_unit* b : pair) {
            for (const auto& c : b->cbs) {
                push_param(ro, {c.conv.out_c, c.conv.in_c * c.conv.k * c.conv.k}, c.conv.weight);
                push_param(ro, {c.conv.out_c}, c.conv.bias);
                push_param(ro, {c.gamma.size()}, c.gamma);
                push_param(ro, {c.beta.size()}, c.beta);
                push_running(ro, c.mean, c.var);
            }
            push_param(ro, {b->tail.out_c, b->tail.in_c * b->tail.k * b->tail.k}, b->tail.weight);
            push_param(ro, {b->tail.out_c}, b->tail.bias);
        }
    }

    // 序列自证：按映射表的 detect_head 发射序拼出整段
    {
        std::vector<std::string> seq;
        for (size_t s = 0; s < scales; ++s) {
            seq.insert(seq.end(), cls_branch[s].seq.begin(), cls_branch[s].seq.end());
            seq.insert(seq.end(), reg_branch[s].seq.begin(), reg_branch[s].seq.end());
        }
        for (size_t i = 0; i < scales * 2; ++i) seq.emplace_back("Reshape");
        seq.emplace_back("Concat");
        seq.emplace_back("Reshape");
        seq.emplace_back("Transpose");
        seq.emplace_back("Softmax");
        seq.emplace_back("Conv");
        seq.emplace_back("Reshape");
        seq.emplace_back("Concat");
        seq.emplace_back("Sigmoid");
        seq.emplace_back("Concat");
        expand_shape shape;
        shape.scales = scales;
        shape.branch_depth = static_cast<int>(branch_depth);
        auto v = verify_sequence(seq, "detect_head", shape);
        if (!v.ok()) {
            fail(st_unrecognized_pattern, out,
                 "检测头的标准算子序列与映射表 detect_head 不一致: " + v.message());
            return false;
        }
    }

    net_.detect.num_classes = nc;
    net_.detect.reg_max = dfl.reg_max;
    net_.detect.scales = scales;
    net_.detect.branch_depth = branch_depth;
    net_.detect.in_channels.assign(in_channels.begin(), in_channels.end());
    net_.detect.decode_segment_dropped = (dropped > 0);
    net_.detect.dropped_decode_nodes = dropped;
    emitted_[out_tensor] = ro.name;
    return true;
}

// ==============================================================================
// 数据流递归
// ==============================================================================

bool recognizer::emit_c2f(const std::string& out_tensor, const cbs_unit& cv2) {
    if (!recognisable_form("c2f")) {
        fail(st_unsupported_variant, nullptr,
             "映射表把 c2f 标记为不可识别（op_expand_rule::recognisable=false）");
        return false;
    }
    // cv2 的输入是 Concat(flows...)，flows[0..1] 来自 Split(cv1)，其余为各 Bottleneck 输出
    const pnn::node* cat = producer(cv2.conv.input);
    if (!cat || cat->op_type != "Concat") {
        fail(st_unrecognized_pattern, cat, "c2f 的 cv2 输入不是 Concat");
        return false;
    }
    {
        int64_t axis = 0;
        bool f = false;
        if (!attr_int(*cat, std_attr::kAxis, axis, f) || axis != 1) {
            fail(st_bad_attribute, cat, "c2f 的 Concat 必须沿 axis=1");
            return false;
        }
    }
    if (cat->input.size() < 3) {
        fail(st_unrecognized_pattern, cat, "c2f 的 Concat 至少有 (split×2 + 1 个 Bottleneck) 三路");
        return false;
    }
    mark(cat);

    // Split：cv1 输出 → 两半
    const pnn::node* split = producer(cat->input[0]);
    if (!split || split->op_type != "Split" || split->output.size() != 2 ||
        split->input.size() != 1) {
        fail(st_unrecognized_pattern, split, "c2f 的首个 Concat 输入不是来自 Split(2)");
        return false;
    }
    {
        int64_t axis = 0;
        bool f = false;
        if (attr_int(*split, std_attr::kAxis, axis, f) && axis != 1) {
            fail(st_bad_attribute, split, "c2f 的 Split 必须沿 axis=1");
            return false;
        }
        if (split->output[0] != cat->input[0] || split->output[1] != cat->input[1]) {
            fail(st_unrecognized_pattern, split,
                 "c2f 的 Split 两半没有按序成为 Concat 的前两路");
            return false;
        }
    }
    mark(split);

    cbs_unit cv1;
    if (!recognize_cbs(split->input[0], cv1)) return false;
    if (cv1.conv.out_c % 2 != 0) {
        fail(st_bad_attribute, cv1.conv.node, "c2f 的 cv1 输出通道数必须为偶数（chunk(2)）");
        return false;
    }
    const size_t hidden = cv1.conv.out_c / 2;
    const size_t blocks = cat->input.size() - 2;

    std::vector<cbs_unit> block_cv1, block_cv2;
    bool shortcut = false;
    std::string flow = cat->input[1];
    for (size_t j = 0; j < blocks; ++j) {
        const std::string t = cat->input[2 + j];
        const pnn::node* n = producer(t);
        if (!n) {
            fail(st_bad_tensor, nullptr, "Bottleneck 输出没有生产者: " + t);
            return false;
        }
        std::string cbs_out = t;
        if (n->op_type == "Add") {
            if (n->input.size() != 2) {
                fail(st_bad_attribute, n, "c2f 的残差 Add 输入数应为 2");
                return false;
            }
            std::string other;
            if (n->input[0] == flow) other = n->input[1];
            else if (n->input[1] == flow) other = n->input[0];
            else {
                fail(st_unrecognized_pattern, n,
                     "c2f 的残差 Add 的一路不是上一段 flow（bottom-up 接线不符）");
                return false;
            }
            shortcut = true;
            mark(n);
            cbs_out = other;
        }
        cbs_unit b1, b2;
        if (!recognize_cbs(cbs_out, b2)) return false;   // 该 Bottleneck 的 cv2（外层 Silu）
        if (b2.conv.k != 3) {
            fail(st_bad_attribute, b2.conv.node, "c2f 的 Bottleneck cv2 必须是 3×3");
            return false;
        }
        if (!recognize_cbs(b2.conv.input, b1)) return false;  // 该 Bottleneck 的 cv1
        if (b1.conv.k != 3) {
            fail(st_bad_attribute, b1.conv.node, "c2f 的 Bottleneck cv1 必须是 3×3");
            return false;
        }
        if (b1.conv.input != flow) {
            fail(st_unrecognized_pattern, b1.conv.node,
                 "c2f 的 Bottleneck 输入不是上一段 flow（bottom-up 接线不符）");
            return false;
        }
        if (b1.conv.out_c != hidden || b2.conv.out_c != hidden ||
            b1.conv.in_c != hidden || b2.conv.in_c != hidden) {
            fail(st_bad_attribute, b1.conv.node,
                 "c2f 的 Bottleneck 通道与其 hidden（out/2）不符");
            return false;
        }
        block_cv1.push_back(std::move(b1));
        block_cv2.push_back(std::move(b2));
        flow = t;
    }
    if (cv1.conv.k != 1) {
        fail(st_bad_attribute, cv1.conv.node, "c2f 的 cv1 必须是 1×1");
        return false;
    }
    if (cv2.conv.k != 1) {
        fail(st_bad_attribute, cv2.conv.node, "c2f 的 cv2 必须是 1×1");
        return false;
    }
    if (cv2.conv.in_c != (blocks + 2) * hidden || cv2.conv.out_c != hidden * 2) {
        fail(st_bad_attribute, cv2.conv.node, "c2f 的 cv2 通道与 (n+2)*hidden / out 不符");
        return false;
    }
    // 全 block 残差开关一致
    {
        bool first_has_add = false;
        {
            const pnn::node* n = producer(cat->input[2]);
            first_has_add = (n && n->op_type == "Add");
        }
        if (shortcut != first_has_add) {
            fail(st_unrecognized_pattern, cat, "c2f 的 Bottleneck 残差开关不一致（部分有 Add、部分没有）");
            return false;
        }
    }

    // 序列自证
    {
        std::vector<std::string> seq;
        seq.insert(seq.end(), cv1.seq.begin(), cv1.seq.end());
        seq.emplace_back("Split");
        for (size_t j = 0; j < blocks; ++j) {
            seq.insert(seq.end(), block_cv1[j].seq.begin(), block_cv1[j].seq.end());
            seq.insert(seq.end(), block_cv2[j].seq.begin(), block_cv2[j].seq.end());
            if (shortcut) seq.emplace_back("Add");
        }
        seq.emplace_back("Concat");
        seq.insert(seq.end(), cv2.seq.begin(), cv2.seq.end());
        expand_shape shape;
        shape.blocks = blocks;
        shape.shortcut = shortcut;
        auto v = verify_sequence(seq, "c2f", shape);
        if (!v.ok()) {
            fail(st_unrecognized_pattern, cat, "c2f 的标准算子序列与映射表不一致: " + v.message());
            return false;
        }
    }

    const std::string in_handle = emit_value(cv1.conv.input);
    if (failed_) return false;
    const size_t idx = add_op("c2f", {in_handle});
    {
        auto& oc = net_.config.operators[idx];
        oc.params["in_channels"] = static_cast<int>(cv1.conv.in_c);
        oc.params["out_channels"] = static_cast<int>(cv2.conv.out_c);
        oc.params["n"] = static_cast<int>(blocks);
        oc.params["shortcut"] = shortcut;
        auto& ro = net_.operators[idx];
        // 参数递归序：cv1 → n×(block.cv1, block.cv2) → cv2（与 C2fOperator::setup 的注册序一致）
        std::vector<const cbs_unit*> chain;
        chain.push_back(&cv1);
        for (size_t j = 0; j < blocks; ++j) {
            chain.push_back(&block_cv1[j]);
            chain.push_back(&block_cv2[j]);
        }
        chain.push_back(&cv2);
        for (const cbs_unit* c : chain) {
            push_param(ro, {c->conv.out_c, c->conv.in_c * c->conv.k * c->conv.k}, c->conv.weight);
            push_param(ro, {c->conv.out_c}, c->conv.bias);
            push_param(ro, {c->gamma.size()}, c->gamma);
            push_param(ro, {c->beta.size()}, c->beta);
            push_running(ro, c->mean, c->var);
        }
    }
    emitted_[out_tensor] = net_.operators[idx].name;
    return true;
}

bool recognizer::emit_sppf(const std::string& out_tensor, const cbs_unit& cv2) {
    if (!recognisable_form("sppf")) {
        fail(st_unsupported_variant, nullptr,
             "映射表把 sppf 标记为不可识别（op_expand_rule::recognisable=false）");
        return false;
    }
    const pnn::node* cat = producer(cv2.conv.input);
    if (!cat || cat->op_type != "Concat" || cat->input.size() != 4) {
        fail(st_unrecognized_pattern, cat, "sppf 的 cv2 输入不是 4 路 Concat");
        return false;
    }
    {
        int64_t axis = 0;
        bool f = false;
        if (!attr_int(*cat, std_attr::kAxis, axis, f) || axis != 1) {
            fail(st_bad_attribute, cat, "sppf 的 Concat 必须沿 axis=1");
            return false;
        }
    }
    mark(cat);
    // mp1/mp2/mp3 串行
    std::vector<const pnn::node*> mps;
    std::string prev = cat->input[0];
    size_t k = 0, stride = 0, pad = 0;
    for (size_t i = 1; i < 4; ++i) {
        const pnn::node* mp = producer(cat->input[i]);
        if (!mp || mp->op_type != "MaxPool" || mp->input.size() != 1 || mp->input[0] != prev) {
            fail(st_unrecognized_pattern, mp, "sppf 的 MaxPool 不是三连串行（mp[i] 吃 mp[i-1]）");
            return false;
        }
        bool f = false;
        const std::vector<int64_t> ks = attr_ints(*mp, std_attr::kKernelShape, f);
        if (!f || ks.size() != 2 || ks[0] != ks[1] || ks[0] <= 0 || ks[0] % 2 == 0) {
            fail(st_bad_attribute, mp, "sppf 的 MaxPool 核必须是相等的奇数");
            return false;
        }
        const std::vector<int64_t> st = attr_ints(*mp, std_attr::kStrides, f);
        const std::vector<int64_t> pd = attr_ints(*mp, std_attr::kPads, f);
        const size_t mk = static_cast<size_t>(ks[0]);
        const size_t ms = (st.size() == 2 && st[0] == st[1] && st[0] > 0)
                              ? static_cast<size_t>(st[0]) : 1;
        const size_t mp_pad = (pd.size() == 4 && pd[0] == pd[1] && pd[1] == pd[2] &&
                               pd[2] == pd[3] && pd[0] >= 0) ? static_cast<size_t>(pd[0])
                                                            : static_cast<size_t>(mk / 2);
        if (ms != 1 || mp_pad != mk / 2) {
            fail(st_bad_attribute, mp, "sppf 的 MaxPool 只支持 stride=1、pads=kernel/2");
            return false;
        }
        int64_t ceil_mode = 0;
        bool cf = false;
        if (attr_int(*mp, std_attr::kCeilMode, ceil_mode, cf) && ceil_mode != 0) {
            fail(st_bad_attribute, mp, "sppf 的 MaxPool ceil_mode 只支持 0");
            return false;
        }
        if (i == 1) { k = mk; stride = ms; pad = mp_pad; }
        else if (mk != k) {
            fail(st_bad_attribute, mp, "sppf 的三个 MaxPool 核不一致");
            return false;
        }
        mark(mp);
        mps.push_back(mp);
        prev = cat->input[i];
    }
    cbs_unit cv1;
    if (!recognize_cbs(cat->input[0], cv1)) return false;
    if (cv1.conv.k != 1 || cv2.conv.k != 1) {
        fail(st_bad_attribute, cv1.conv.node, "sppf 的 cv1/cv2 必须是 1×1");
        return false;
    }
    if (cv2.conv.in_c != cv1.conv.out_c * 4 || cv2.conv.out_c == 0) {
        fail(st_bad_attribute, cv2.conv.node, "sppf 的 cv2 输入通道应为 4×mid_channels");
        return false;
    }
    {
        std::vector<std::string> seq;
        seq.insert(seq.end(), cv1.seq.begin(), cv1.seq.end());
        seq.emplace_back("MaxPool");
        seq.emplace_back("MaxPool");
        seq.emplace_back("MaxPool");
        seq.emplace_back("Concat");
        seq.insert(seq.end(), cv2.seq.begin(), cv2.seq.end());
        auto v = verify_sequence(seq, "sppf", expand_shape{});
        if (!v.ok()) {
            fail(st_unrecognized_pattern, cat, "sppf 的标准算子序列与映射表不一致: " + v.message());
            return false;
        }
    }

    const std::string in_handle = emit_value(cv1.conv.input);
    if (failed_) return false;
    const size_t idx = add_op("sppf", {in_handle});
    {
        auto& oc = net_.config.operators[idx];
        oc.params["in_channels"] = static_cast<int>(cv1.conv.in_c);
        oc.params["out_channels"] = static_cast<int>(cv2.conv.out_c);
        oc.params["kernel_size"] = static_cast<int>(k);
        oc.params["mid_channels"] = static_cast<int>(cv1.conv.out_c);
        auto& ro = net_.operators[idx];
        const cbs_unit* pair[2] = {&cv1, &cv2};
        for (const cbs_unit* c : pair) {
            push_param(ro, {c->conv.out_c, c->conv.in_c * c->conv.k * c->conv.k}, c->conv.weight);
            push_param(ro, {c->conv.out_c}, c->conv.bias);
            push_param(ro, {c->gamma.size()}, c->gamma);
            push_param(ro, {c->beta.size()}, c->beta);
            push_running(ro, c->mean, c->var);
        }
    }
    emitted_[out_tensor] = net_.operators[idx].name;
    return true;
}

std::string recognizer::emit_concat(const pnn::node& n) {
    std::vector<std::string> deps;
    deps.reserve(n.input.size());
    for (const auto& t : n.input) {
        deps.push_back(emit_value(t));
        if (failed_) return std::string();
    }
    const size_t idx = add_op("concat", deps);
    net_.config.operators[idx].params["dim"] = 1;
    mark(&n);
    return net_.operators[idx].name;
}

std::string recognizer::emit_upsample(const pnn::node& n) {
    // Resize（opset 13）：(X, roi, scales)，只支持 nearest ×2 + asymmetric + floor
    if (n.input.size() < 3) {
        fail(st_bad_attribute, &n, "Resize 的输入数不足（期望 X, roi, scales）");
        return std::string();
    }
    bool f = false;
    const std::string mode = attr_string(n, std_attr::kMode, f);
    if (!f || mode != "nearest") {
        fail(st_unsupported_variant, &n, "只支持 nearest 上采样（实际 mode=" +
                                          (f ? mode : std::string("<缺省>")) + "）");
        return std::string();
    }
    const std::string ctm = attr_string(n, std_attr::kCoordTransform, f);
    if (!f || ctm != "asymmetric") {
        fail(st_unsupported_variant, &n,
             "只支持 coordinate_transformation_mode=asymmetric（与库内最近邻口径一致）");
        return std::string();
    }
    const std::string nm = attr_string(n, std_attr::kNearestMode, f);
    if (f && nm != "floor") {
        fail(st_unsupported_variant, &n, "只支持 nearest_mode=floor");
        return std::string();
    }
    std::vector<float> scales;
    if (!constant_floats(n.input[2], scales) || scales.size() != 4) {
        fail(st_bad_tensor, &n, "Resize 的 scales 不是长度 4 的 float 常量");
        return std::string();
    }
    // roi（opset 13 的第二个输入）：只接受"空张量"常量（= 不做坐标裁剪）
    if (!n.input[1].empty()) {
        std::vector<float> roi;
        if (!constant_floats(n.input[1], roi)) {
            fail(st_bad_tensor, &n, "Resize 的 roi 不是常量（标准图应为空张量常量）");
            return std::string();
        }
        if (!roi.empty()) {
            fail(st_unsupported_variant, &n, "Resize 的 roi 非空（不支持带裁剪的 Resize）");
            return std::string();
        }
    }
    if (!(scales[0] == 1.0f && scales[1] == 1.0f && scales[2] == 2.0f && scales[3] == 2.0f)) {
        fail(st_unsupported_variant, &n, "只支持 NCHW 上采样 ×2（scales 需为 [1,1,2,2]）");
        return std::string();
    }
    const std::string in = emit_value(n.input[0]);
    if (failed_) return std::string();
    const size_t idx = add_op("upsample", {in});
    auto& oc = net_.config.operators[idx];
    oc.params["mode"] = std::string("nearest");
    oc.params["scale_factor"] = 2;
    mark(&n);
    return net_.operators[idx].name;
}

std::string recognizer::emit_value(const std::string& tensor) {
    if (tensor == input_name_) return kInputHandle;
    auto memo = emitted_.find(tensor);
    if (memo != emitted_.end()) return memo->second;

    const pnn::node* n = producer(tensor);
    if (!n) {
        fail(st_bad_tensor, nullptr, "张量没有生产者（既非图输入也非算子输出）: " + tensor);
        return std::string();
    }
    if (is_constant_output(tensor)) {
        fail(st_unrecognized_pattern, n, "常量张量被当作数据流求值: " + tensor);
        return std::string();
    }

    if (n->op_type == "Mul") {
        // CBS 末端：按输入形态分派 c2f / sppf / 普通 CBS
        cbs_unit c;
        if (!recognize_cbs(tensor, c)) return std::string();
        const pnn::node* feeder = producer(c.conv.input);
        if (feeder && feeder->op_type == "Concat") {
            // 判 c2f：首个入力来自 Split(2)
            const pnn::node* first = producer(feeder->input.empty() ? std::string() : feeder->input[0]);
            if (first && first->op_type == "Split") {
                if (!emit_c2f(tensor, c)) return std::string();
                return emitted_[tensor];
            }
            // 判 sppf：4 路且后 3 路为串行 MaxPool
            if (feeder->input.size() == 4) {
                const pnn::node* mp = producer(feeder->input[1]);
                if (mp && mp->op_type == "MaxPool") {
                    if (!emit_sppf(tensor, c)) return std::string();
                    return emitted_[tensor];
                }
            }
        }
        // 普通 CBS：conv → bn → silu
        const std::string dep = emit_value(c.conv.input);
        if (failed_) return std::string();
        const size_t conv_i = add_op("conv2d", {dep});
        {
            auto& oc = net_.config.operators[conv_i];
            oc.params["in_channels"] = static_cast<int>(c.conv.in_c);
            oc.params["out_channels"] = static_cast<int>(c.conv.out_c);
            oc.params["kernel_size"] = static_cast<int>(c.conv.k);
            oc.params["stride"] = static_cast<int>(c.conv.stride);
            oc.params["padding"] = static_cast<int>(c.conv.pad);
            auto& ro = net_.operators[conv_i];
            push_param(ro, {c.conv.out_c, c.conv.in_c * c.conv.k * c.conv.k}, c.conv.weight);
            push_param(ro, {c.conv.out_c}, c.conv.bias);
        }
        const size_t bn_i = add_op("batch_norm", {net_.operators[conv_i].name});
        {
            auto& oc = net_.config.operators[bn_i];
            oc.params["num_features"] = static_cast<int>(c.conv.out_c);
            if (std::fabs(c.bn_eps - kBnIdentityEps) > 1e-12f) oc.params["eps"] = c.bn_eps;
            auto& ro = net_.operators[bn_i];
            push_param(ro, {c.gamma.size()}, c.gamma);
            push_param(ro, {c.beta.size()}, c.beta);
            push_running(ro, c.mean, c.var);
        }
        const size_t silu_i = add_op("silu", {net_.operators[bn_i].name});
        emitted_[tensor] = net_.operators[silu_i].name;
        return emitted_[tensor];
    }

    if (n->op_type == "Concat") {
        int64_t axis = 0;
        bool f = false;
        if (!attr_int(*n, std_attr::kAxis, axis, f) || axis != 1) {
            fail(st_bad_attribute, n, "顶层 Concat 只支持沿 axis=1（bottom-up 跳连拼接）");
            return std::string();
        }
        const std::string name = emit_concat(*n);
        if (failed_) return std::string();
        emitted_[tensor] = name;
        return name;
    }

    if (n->op_type == "Resize") {
        const std::string name = emit_upsample(*n);
        if (failed_) return std::string();
        emitted_[tensor] = name;
        return name;
    }

    fail(st_unrecognized_pattern, n,
         "顶层的 " + n->op_type + " 不属于任何已登记形态（支持面：yolov8 检测系列的 "
         "Conv/SiLU/Split/Concat/Add/MaxPool/Resize + detect 头）");
    return std::string();
}

// ==============================================================================
// 主流程
// ==============================================================================

mylib::result<recognized_network> recognizer::run() {
    if (!m_.graph) {
        fail(st_empty_graph, nullptr, "ONNX 模型缺少 graph");
        return mylib::result<recognized_network>::failure(recognizer_error_code(rep_.status),
                                                          rep_.detail);
    }
    const pnn::graph& g = graph();
    rep_.node_count = g.node.size();
    if (g.node.empty()) {
        fail(st_empty_graph, nullptr, "ONNX graph 没有任何节点");
        return mylib::result<recognized_network>::failure(recognizer_error_code(rep_.status),
                                                          rep_.detail);
    }

    // 索引
    consumed_.assign(g.node.size(), false);
    for (size_t i = 0; i < g.node.size(); ++i) {
        const auto& n = g.node[i];
        if (!n) {
            fail(st_empty_graph, nullptr, "节点为空（index " + std::to_string(i) + "）");
            return mylib::result<recognized_network>::failure(recognizer_error_code(rep_.status),
                                                              rep_.detail);
        }
        for (const auto& out : n->output) {
            if (!out.empty()) producer_.emplace(out, static_cast<int>(i));
        }
        for (const auto& in : n->input) {
            if (!in.empty()) consumers_[in].push_back(static_cast<int>(i));
        }
    }
    for (const auto& t : g.initializer) inits_.emplace(t.name, &t);

    // 形态判别：库内融合图（domain=mylib 或 metadata 标记）不是标准算子图
    if (const std::string* form = m_.get_metadata("mylib_graph_form");
        form && *form == kGraphFormFused) {
        fail(st_fused_graph_input, g.node.front().get(),
             "输入是库内融合图（metadata mylib_graph_form=fused），不是标准算子图；"
             "库内融合图请改用 load_network_config_from_onnx + CheckpointIO::load_into");
        for (size_t i = 0; i < g.node.size(); ++i) {
            if (static_cast<int>(i) == 0) continue;
            rep_.unrecognized.push_back(
                {node_display_name(*g.node[i], i), g.node[i]->op_type,
                 "库内融合图节点（domain=" + g.node[i]->domain + "），非标准算子图"});
        }
        return mylib::result<recognized_network>::failure(recognizer_error_code(rep_.status),
                                                          rep_.detail);
    }
    for (size_t i = 0; i < g.node.size(); ++i) {
        if (!g.node[i]->domain.empty()) {
            fail(st_fused_graph_input, g.node[i].get(),
                 "节点属于自定义算子域 \"" + g.node[i]->domain + "\"，不是标准 ONNX 域");
            return mylib::result<recognized_network>::failure(recognizer_error_code(rep_.status),
                                                              rep_.detail);
        }
    }

    // 允许集合门禁（与导出侧同一份 allowed_std_ops）
    for (size_t i = 0; i < g.node.size(); ++i) {
        const std::string& op = g.node[i]->op_type;
        if (!is_allowed_std_op(op)) {
            fail(st_unsupported_op, g.node[i].get(),
                 "算子 " + op + " 不在 graph_ir::allowed_std_ops() 允许集合内");
            return mylib::result<recognized_network>::failure(recognizer_error_code(rep_.status),
                                                              rep_.detail);
        }
    }

    // 单输入 / 单输出
    if (g.input.size() != 1) {
        fail(st_unsupported_variant, g.node.front().get(),
             "只支持单图输入（实际 " + std::to_string(g.input.size()) + " 个）");
        return mylib::result<recognized_network>::failure(recognizer_error_code(rep_.status),
                                                          rep_.detail);
    }
    if (g.output.size() != 1) {
        fail(st_unsupported_variant, g.node.back().get(),
             "只支持单图输出（实际 " + std::to_string(g.output.size()) + " 个）");
        return mylib::result<recognized_network>::failure(recognizer_error_code(rep_.status),
                                                          rep_.detail);
    }
    input_name_ = g.input[0].name;

    // 识别检测头（内部递归发射上游）
    if (!recognize_detect_head(g.output[0].name)) {
        return mylib::result<recognized_network>::failure(recognizer_error_code(rep_.status),
                                                          rep_.detail);
    }
    if (failed_) {
        return mylib::result<recognized_network>::failure(recognizer_error_code(rep_.status),
                                                          rep_.detail);
    }

    // 消费核对：任何未被消费的节点都是"没认出来的东西"，必须显式报出
    size_t consumed = 0;
    std::vector<size_t> leftovers;
    for (size_t i = 0; i < g.node.size(); ++i) {
        if (consumed_[i]) ++consumed;
        else leftovers.push_back(i);
    }
    rep_.consumed_nodes = consumed;
    if (!leftovers.empty()) {
        const pnn::node* first = node_at(static_cast<int>(leftovers.front()));
        fail(st_leftover_nodes, first,
             "识别完成后仍有 " + std::to_string(leftovers.size()) +
                 " 个节点未被任何规则消费（图形态超出支持面或存在冗余子图）");
        for (size_t li : leftovers) {
            rep_.unrecognized.push_back(
                {node_display_name(*g.node[li], li), g.node[li]->op_type,
                 "未被任何识别规则消费"});
        }
        return mylib::result<recognized_network>::failure(recognizer_error_code(rep_.status),
                                                          rep_.detail);
    }

    // 配置收尾
    net_.config.name = g.name.empty() ? std::string("ultralytics") : g.name;
    net_.config.version = "1.0";
    net_.config.operator_fusion = false;   // 与离线脚本口径一致：保持扁平拓扑
    net_.config.dataset.type = "yolo";
    {
        int64_t img_size = 0;
        if (g.input[0].type && g.input[0].type->tensor &&
            g.input[0].type->tensor->shape.dim.size() == 4) {
            const auto& dims = g.input[0].type->tensor->shape.dim;
            if (dims[2].dim_value_set && dims[3].dim_value_set && dims[2].dim_value == dims[3].dim_value) {
                img_size = dims[2].dim_value;
            }
        }
        net_.config.dataset.img_size = static_cast<int>(img_size > 0 ? img_size : 640);
    }
    net_.config.loss.type = "yolov8";
    net_.detect.identity_bn_synthesized = identity_bn_synthesized_;

    rep_.status = recognizer_status::ok;
    rep_.detail.clear();
    rep_.unrecognized.clear();
    return mylib::result<recognized_network>::success(std::move(net_));
}

// ==============================================================================
// BN 统计的遍历契约（与 checkpoint_io.cpp 的 collect_bn_in_tree 同一规则）
// ==============================================================================

void collect_bns(OperatorBase* op, std::vector<operators::BatchNormOperator*>& out) {
    if (!op) return;
    if (auto* bn = dynamic_cast<operators::BatchNormOperator*>(op)) {
        out.push_back(bn);
        return;
    }
    if (auto* comp = dynamic_cast<operators::CompositeOperator*>(op)) {
        for (auto& sub : comp->sub_operators()) collect_bns(sub.get(), out);
    }
}

} // namespace

// ==============================================================================
// 对外接口
// ==============================================================================

const char* recognizer_status_name(recognizer_status s) {
    switch (s) {
        case recognizer_status::ok: return "ok";
        case recognizer_status::empty_graph: return "empty_graph";
        case recognizer_status::fused_graph_input: return "fused_graph_input";
        case recognizer_status::unsupported_op: return "unsupported_op";
        case recognizer_status::unrecognized_pattern: return "unrecognized_pattern";
        case recognizer_status::unsupported_variant: return "unsupported_variant";
        case recognizer_status::bad_attribute: return "bad_attribute";
        case recognizer_status::bad_tensor: return "bad_tensor";
        case recognizer_status::leftover_nodes: return "leftover_nodes";
    }
    return "unknown";
}

mylib::error_code recognizer_error_code(recognizer_status s) {
    switch (s) {
        case recognizer_status::ok: return mylib::error_code::success;
        case recognizer_status::empty_graph: return mylib::error_code::invalid_argument;
        case recognizer_status::fused_graph_input: return mylib::error_code::invalid_argument;
        case recognizer_status::unsupported_op: return mylib::error_code::unsupported;
        case recognizer_status::unrecognized_pattern: return mylib::error_code::unsupported;
        case recognizer_status::unsupported_variant: return mylib::error_code::unsupported;
        case recognizer_status::bad_attribute: return mylib::error_code::serialization_error;
        case recognizer_status::bad_tensor: return mylib::error_code::serialization_error;
        case recognizer_status::leftover_nodes: return mylib::error_code::unsupported;
    }
    return mylib::error_code::unknown;
}

mylib::result<recognized_network> recognize_ultralytics(const parser::onnx::model& m,
                                                        recognizer_report* report) {
    recognizer_report local;
    recognizer_report& rep = report ? *report : local;
    rep = recognizer_report{};
    recognizer rec(m, rep);
    auto res = rec.run();
    if (!res.ok()) {
        // message 带上状态名与首个失败点，调用方只看 result 也能定位
        std::string msg = "ultralytics_recognizer: [" +
                          std::string(recognizer_status_name(rep.status)) + "] " + rep.detail;
        if (!rep.unrecognized.empty()) {
            msg += "（未识别节点 " + std::to_string(rep.unrecognized.size()) + " 个）";
        }
        return mylib::result<recognized_network>::failure(res.error(), msg);
    }
    return res;
}

mylib::result<recognized_network> load_ultralytics_onnx(const std::string& path,
                                                        recognizer_report* report) {
    auto parsed = parser::onnx::parse_from_file(path);
    if (!parsed.ok()) {
        if (report) {
            report->status = recognizer_status::bad_tensor;
            report->detail = "无法解析 ONNX 文件: " + path + "（" + parsed.error_string() + "）";
        }
        return mylib::result<recognized_network>::failure(
            mylib::error_code::parse_error,
            "ultralytics_recognizer: 无法解析 ONNX 文件: " + path + "（" +
                parsed.error_string() + "）");
    }
    return recognize_ultralytics(parsed.value(), report);
}

mylib::result<void> apply_recognized_weights(const recognized_network& net,
                                             const std::vector<std::shared_ptr<OperatorBase>>& ops) {
    if (ops.size() != net.operators.size()) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "ultralytics_recognizer: 算子数与识别结果不一致（当前 " +
                std::to_string(ops.size()) + " / 识别 " + std::to_string(net.operators.size()) +
                "）——请先用 net.config 建 DAG");
    }
    for (size_t i = 0; i < ops.size(); ++i) {
        const auto& ro = net.operators[i];
        if (!ops[i]) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "ultralytics_recognizer: 算子列表含空指针（index " + std::to_string(i) + "）");
        }
        if (ops[i]->type() != ro.type) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "ultralytics_recognizer: 算子类型不一致（index " + std::to_string(i) + "，当前 " +
                    ops[i]->type() + " / 识别 " + ro.type + "）");
        }
        auto& params = ops[i]->parameters();
        if (params.size() != ro.params.size()) {
            return mylib::result<void>::failure(
                mylib::error_code::serialization_error,
                "ultralytics_recognizer: 参数个数不一致（" + ro.name + " type=" + ro.type +
                    "，当前 " + std::to_string(params.size()) + " / 识别 " +
                    std::to_string(ro.params.size()) + "）");
        }
        for (size_t p = 0; p < params.size(); ++p) {
            if (!params[p]) {
                return mylib::result<void>::failure(
                    mylib::error_code::internal_error,
                    "ultralytics_recognizer: 参数指针为空（" + ro.name + " p=" +
                        std::to_string(p) + "）");
            }
            auto& dst = params[p]->value().values();
            if (dst.size() != ro.params[p].values.size()) {
                return mylib::result<void>::failure(
                    mylib::error_code::serialization_error,
                    "ultralytics_recognizer: 参数元数不一致（" + ro.name + " p=" +
                        std::to_string(p) + "，当前 " + std::to_string(dst.size()) +
                        " / 识别 " + std::to_string(ro.params[p].values.size()) + "）");
            }
            std::copy(ro.params[p].values.begin(), ro.params[p].values.end(), dst.begin());
            params[p]->touch();
        }
        // BN running 统计：按与 CheckpointIO 同一 DFS 序回填
        if (!ro.running_mean.empty() || !ro.running_var.empty()) {
            std::vector<operators::BatchNormOperator*> bns;
            collect_bns(ops[i].get(), bns);
            if (bns.size() != ro.running_mean.size() ||
                bns.size() != ro.running_var.size()) {
                return mylib::result<void>::failure(
                    mylib::error_code::serialization_error,
                    "ultralytics_recognizer: 算子内 BN 数与识别结果不一致（" + ro.name +
                        "，当前 " + std::to_string(bns.size()) + " / 识别 " +
                        std::to_string(ro.running_mean.size()) + "）");
            }
            for (size_t k = 0; k < bns.size(); ++k) {
                const auto& mean = ro.running_mean[k].values;
                const auto& var = ro.running_var[k].values;
                core::aligned_vector<float> mv(mean.begin(), mean.end());
                core::aligned_vector<float> vv(var.begin(), var.end());
                auto r = bns[k]->set_running(mv, vv);
                if (!r.ok()) {
                    return mylib::result<void>::failure(
                        r.error(), "ultralytics_recognizer: 回填 BN 统计失败（" + ro.name +
                                       " bn#" + std::to_string(k) + "）: " + r.message());
                }
            }
        }
    }
    return mylib::result<void>::success();
}

mylib::result<void> save_recognized_onnx(const recognized_network& net, const std::string& path) {
    auto dag_res = runtime::DAGBuilder::build(net.config);
    if (!dag_res.ok()) {
        return mylib::result<void>::failure(
            dag_res.error(),
            "ultralytics_recognizer: 按识别结果建图失败: " + dag_res.message());
    }
    auto& dag = *dag_res.value();
    auto applied = apply_recognized_weights(net, dag.operators);
    if (!applied.ok()) {
        return mylib::result<void>::failure(applied.error(), applied.message());
    }
    OnnxSaveContext ctx;
    ctx.config = &net.config;
    ctx.operator_names = &dag.operator_names;
    ctx.connections = &dag.connections;
    auto saved = CheckpointIO::save_onnx(dag.operators, path, nullptr, &ctx);
    if (!saved.ok()) {
        return mylib::result<void>::failure(
            saved.error(), "ultralytics_recognizer: 融合形态写盘失败: " + saved.message());
    }
    return mylib::result<void>::success();
}

} // namespace AI::neural_network::versioning::onnx
