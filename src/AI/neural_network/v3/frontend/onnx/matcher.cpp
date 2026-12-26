// matcher.cpp - V3 ONNX 结构匹配器（T5：从 v1 硬编码识别器迁入 v3，规则驱动）
//
// 取值纪律（勿改）：
// - **规则从 v3 注册表来**：每个内部形态的标准 ONNX 算子序列由 OnnxRuleDesc::pattern
//   推导（CBS = conv2d/batch_norm/silu 规则拼接；c2f/sppf 由 CBS 原子 + 复合规则
//   pattern 拼出；detect_head 的 DFL/出口原子必须出现在其规则 pattern），观察序列逐项
//   比对 ⇒ pattern 是匹配依据，不是存在性闸门。缺规则 ⇒ V3C1022 确定性拒绝。
// - 数值换算只读复用 v1 graph_ir 助手（conv_weight_from_onnx / bn_identity_* /
//   dfl_anchor / std_attr / 形状常量）：它们不是识别器，v1 行为零改动。
// - 只读输入模型：parser::onnx::model 全程 const；产出内存态 config + 权重，不落盘。
// - 不静默降级：任何未识别节点进入 matcher_report::unrecognized 并给确定性状态码。
// - 不调用 v1 识别器（ultralytics_recognizer.*）：本文件零引用（A 项闭环判据）。

#include "AI/neural_network/v3/frontend/onnx/matcher.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "AI/neural_network/versioning/onnx/graph_ir.h"

namespace AI::neural_network::v3::frontend {

namespace {

namespace pnn = parser::onnx;
namespace g = ::AI::neural_network::versioning::onnx;
namespace std_attr = ::AI::neural_network::versioning::onnx::std_attr;

using g::bn_identity_scale;
using g::bn_ones;
using g::bn_zeros;
using g::conv_weight_from_onnx;
using g::dfl_anchor;
using g::dfl_reshape_in_shape;
using g::dfl_reshape_out_shape;
using g::detect_reg_flat_shape;
using g::is_allowed_std_op;
using g::is_identity_bn;
using g::kDflSides;
using g::expand_shape;
using g::kBnIdentityEps;
using g::kPoseKptCenterScale;
using g::pose_anchor_grid;
using g::pose_kpt_flat_shape;
using g::pose_kpt_mid_shape;
using g::pose_kpt_slice_spec;
using g::pose_kpt_vis_slice;
using g::pose_kpt_xy_slice;
using g::kGraphFormFused;
// 图输入在内部"张量句柄"里的前缀（emit_value 的返回哨兵；不写成 connection）。
// T5 修复轮 P1：句柄**携带源图输入张量的真实名字**，前端才能把源节点输入绑定到正确的
// 图输入 value 并把「同一图输入喂多个源节点」去重成一个 IR 输入。
constexpr const char* kInputPrefix = "@graph_input:";

bool is_input_handle(const std::string& s) {
    const std::size_t n = std::strlen(kInputPrefix);
    return s.size() > n && s.compare(0, n, kInputPrefix) == 0;
}

std::string input_handle(const std::string& tensor) {
    return std::string(kInputPrefix) + tensor;
}

std::string input_tensor_of(const std::string& handle) {
    return handle.substr(std::strlen(kInputPrefix));
}

std::string join_seq(const std::vector<std::string>& ops) {
    std::string out;
    for (const auto& o : ops) {
        if (!out.empty()) out += ",";
        out += o;
    }
    return out;
}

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

// kpt 分支（pose 出口第三路）识别结果。
// 通道口径：关键点维 D 恒为 3（x, y, vis），K 点 ⇒ 通道数 3K；kpt_shape = {K, 3}。
struct kpt_unit {
    size_t kpt_channels = 0;              // 3K（x/y/vis 三通道 × K 点）
    std::vector<int> kpt_shape;           // {K, 3}
    std::vector<int> strides;             // 逐尺度 stride（由 Mul 常量内容读出并自证）
    std::vector<int> in_channels;         // cv4 首层输入通道（逐尺度，= 同尺度特征图通道）
    std::vector<branch_unit> branch;      // 逐尺度 cv4 分支（输入 → 输出序）
    size_t absorbed = 0;                  // 本段消费的源节点数（cv4 21 + 后段 29 = 50）
};

// ==============================================================================
// 识别器
// ==============================================================================

class matcher {
public:
    matcher(const pnn::model& m, const registry::Registry& rules, matcher_report& rep)
        : m_(m), rules_(rules), rep_(rep) {}

    mylib::result<matched_network> run();

private:
    // 状态码短名（类内大量使用，避免每处写 matcher_status::）
    static constexpr matcher_status st_ok = matcher_status::ok;
    static constexpr matcher_status st_empty_graph = matcher_status::empty_graph;
    static constexpr matcher_status st_fused_graph_input = matcher_status::fused_graph_input;
    static constexpr matcher_status st_unsupported_op = matcher_status::unsupported_op;
    static constexpr matcher_status st_unrecognized_pattern =
        matcher_status::unrecognized_pattern;
    static constexpr matcher_status st_unsupported_variant =
        matcher_status::unsupported_variant;
    static constexpr matcher_status st_bad_attribute = matcher_status::bad_attribute;
    static constexpr matcher_status st_bad_tensor = matcher_status::bad_tensor;
    static constexpr matcher_status st_leftover_nodes = matcher_status::leftover_nodes;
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
    bool fail(matcher_status st, const pnn::node* n, const std::string& reason) {
        if (failed_) return false;
        failed_ = true;
        rep_.status = st;
        rep_.detail = reason;
        matcher_unrecognized u;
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
        matched_operator ro;
        ro.name = oc.name;
        ro.type = type;
        net_.operators.push_back(std::move(ro));
        size_t input_deps = 0;
        for (const auto& d : deps) {
            if (d.empty()) continue;
            if (is_input_handle(d)) {
                // 图输入不是节点：记下真实张量名（前端据此建/去重 IR 图输入），不写 connection
                op_graph_inputs_[oc.name].push_back(input_tensor_of(d));
                ++input_deps;
                continue;
            }
            Connection c;
            c.from = d;
            c.to = oc.name;
            c.input_index = -1;
            net_.config.connections.push_back(c);
        }
        if (input_deps > 0 && deps.size() != 1) {
            // 源节点以外的图输入消费形态：lowering 只能为「无连接的源节点」绑定图输入，
            // 其余形态会静默丢边 ⇒ 确定性拒绝（P1）
            fail(st_unsupported_variant, nullptr,
                 "V3C1021 内部算子 " + oc.name + " 同时消费图输入与算子输出（" +
                     std::to_string(input_deps) + " 个图输入 / " +
                     std::to_string(deps.size() - input_deps) +
                     " 个算子输入）：前端只支持图输入作为源节点的唯一数据输入");
        }
        return net_.operators.size() - 1;
    }

    static void push_param(matched_operator& ro, const std::vector<size_t>& shape,
                           std::vector<float> values) {
        matched_tensor t;
        t.shape = shape;
        t.values = std::move(values);
        ro.params.push_back(std::move(t));
    }
    static void push_running(matched_operator& ro, const std::vector<float>& mean,
                             const std::vector<float>& var) {
        matched_tensor m;
        m.shape = {mean.size()};
        m.values = mean;
        ro.running_mean.push_back(std::move(m));
        matched_tensor v;
        v.shape = {var.size()};
        v.values = var;
        ro.running_var.push_back(std::move(v));
    }

    // ── 注册表规则（T5：matcher/expander 键） ──
    bool rule_present(const char* internal_type) const;
    bool rules_ready(std::initializer_list<const char*> types) const;
    std::vector<std::string> rule_pattern(const char* internal_type) const;
    mylib::result<void> verify_rule_sequence(const std::vector<std::string>& observed,
                                             const std::string& op_type,
                                             const ::AI::neural_network::versioning::onnx::expand_shape& shape,
                                             bool sppf_cv1_act = true) const;

    // ── 逐层识别 ──
    bool check_graph_inputs();
    bool parse_conv(const pnn::node& n, conv_unit& u, std::string& err);
    bool recognize_cbs(const std::string& out_tensor, cbs_unit& u);
    bool recognize_plain_conv(const std::string& out_tensor, conv_unit& u);
    bool recognize_branch(const std::string& out_tensor, branch_unit& b);
    bool absorb_decode_segment(const std::string& boxes_tensor, std::string& dfl_out,
                               size_t& dropped_nodes);
    bool recognize_dfl(const std::string& dfl_out, dfl_unit& d);
    // pose 出口第三路（kpt 分支）：识别并吸收 cv4 三尺度 CBS + 图内已折叠的 kpts_decode
    bool recognize_kpt_branch(const std::string& kpt_tensor, kpt_unit& k);
    // 出口识别：out_tensor 是检测出口 Concat(dbox, cls)。pose 形态下 kpt 分支可
    // 来自同一出口的第三路（单输出 3 输入 Concat，kpt_tensor 留空）或独立图输出
    // （det+kpt 双输出，导出件形态；kpt_tensor = 另一路图输出的张量名）。
    bool recognize_detect_head(const std::string& out_tensor,
                               const std::string& kpt_tensor = std::string());

    // 顶层数据流递归：返回"产出该张量的内部算子名"（图输入返回 kInputHandle）
    std::string emit_value(const std::string& tensor);

    bool emit_c2f(const std::string& out_tensor, const cbs_unit& cv2);
    bool emit_sppf(const std::string& out_tensor, const cbs_unit& cv2);
    bool require_composite_bn_eps(const cbs_unit& c, const char* composite);  // M2：复合内部 BN ε 须 1e-5
    std::string emit_concat(const pnn::node& n);
    std::string emit_upsample(const pnn::node& n);

    // ── 数据 ──
    const pnn::model& m_;
    const registry::Registry& rules_;
    matcher_report& rep_;
    std::map<std::string, int> producer_;
    std::map<std::string, std::vector<int>> consumers_;
    std::map<std::string, const pnn::tensor*> inits_;
    std::vector<bool> consumed_;
    std::map<std::string, size_t> counters_;   // 算子名序号
    std::map<std::string, std::string> emitted_;  // 张量 → 内部算子名（记忆化）
    // 内部算子名 → 它直接消费的图输入张量名（P1：源节点绑定；一个源算子最多一个）
    std::map<std::string, std::vector<std::string>> op_graph_inputs_;
    std::set<std::string> input_names_;
    bool identity_bn_synthesized_ = false;   // 是否为"官方已熔融 BN"补过恒等 BN
    matched_network net_;
    bool failed_ = false;
};

// ==============================================================================
// 图输入形态核对（P1：多输入语义不静默变化）
// ==============================================================================
//
// 支持面（与 frontend_onnx.h / frontend_onnx.md §6 同口径）：
//   每个 graph.input 的每个消费节点都满足——
//   (a) 图输入是该节点的**首输入**（lowering 只为源节点绑定 input_00）；
//   (b) 该节点除图输入外的输入全是 initializer / Constant（即该节点是源节点），
//       不得与任何算子输出混合；
//   (c) 一个节点最多消费**一个**图输入；
//   (d) 每个图输入至少被一个节点消费（未用输入不静默丢弃）。
// 违反任一条 ⇒ 确定性 V3C1021，detail 逐条列节点名 + 输入名（清单进 report）。

bool matcher::check_graph_inputs() {
    std::vector<std::string> problems;
    std::vector<const pnn::node*> bad_nodes;
    auto add = [&problems, &bad_nodes](const pnn::node* n, std::string msg) {
        problems.push_back(std::move(msg));
        bad_nodes.push_back(n);
    };

    for (size_t gi = 0; gi < graph().input.size(); ++gi) {
        const pnn::value_info& vi = graph().input[gi];
        if (vi.name.empty()) {
            add(nullptr, "graph.input 第 " + std::to_string(gi + 1) + " 项缺少名字");
            continue;
        }
        auto cit = consumers_.find(vi.name);
        if (cit == consumers_.end() || cit->second.empty()) {
            add(nullptr, "图输入 \"" + vi.name + "\" 未被任何节点消费");
            continue;
        }
        for (int idx : cit->second) {
            const pnn::node& n = *graph().node[static_cast<size_t>(idx)];
            const std::string disp = node_display_name(n, static_cast<size_t>(idx));
            size_t pos = n.input.size();
            size_t gi_in_node = 0;
            std::string other_gi;
            for (size_t k = 0; k < n.input.size(); ++k) {
                const std::string& t = n.input[k];
                if (t == vi.name && pos == n.input.size()) pos = k;
                if (input_names_.count(t)) {
                    ++gi_in_node;
                    if (t != vi.name) other_gi = t;
                }
            }
            if (gi_in_node > 1) {
                add(&n, "节点 \"" + disp + "\" 同时消费图输入 \"" + vi.name + "\" 与 \"" +
                            other_gi + "\"");
                continue;
            }
            if (pos != 0) {
                add(&n, "节点 \"" + disp + "\" 的第 " + std::to_string(pos + 1) +
                            " 个输入是图输入 \"" + vi.name + "\"（只支持首输入位）");
                continue;
            }
            for (size_t k = 1; k < n.input.size(); ++k) {
                const std::string& t = n.input[k];
                if (t.empty()) continue;
                if (producer(t) && !is_constant_output(t)) {
                    add(&n, "节点 \"" + disp + "\" 的输入 \"" + t + "\" 与图输入 \"" +
                                vi.name + "\" 混合（图输入 + 算子输出）");
                    break;
                }
            }
        }
    }
    if (problems.empty()) return true;

    std::string detail;
    for (size_t i = 0; i < problems.size(); ++i) {
        detail += (i == 0 ? "" : "；") + problems[i];
    }
    fail(st_unsupported_variant, bad_nodes.front(),
         "V3C1021 图输入形态不支持：" + detail + "（清单 " +
             std::to_string(problems.size()) + " 项）");
    for (size_t i = 1; i < bad_nodes.size(); ++i) {
        if (!bad_nodes[i]) continue;
        matcher_unrecognized u;
        u.name = node_display_name(
            *bad_nodes[i], static_cast<size_t>(std::max(0, index_of(bad_nodes[i]))));
        u.op_type = bad_nodes[i]->op_type;
        u.reason = problems[i];
        rep_.unrecognized.push_back(std::move(u));
    }
    return false;
}

// ==============================================================================
// 卷积解析（标准 ONNX Conv → 库内 conv2d）
// ==============================================================================
bool matcher::parse_conv(const pnn::node& n, conv_unit& u, std::string& err) {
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

bool matcher::recognize_cbs(const std::string& out_tensor, cbs_unit& u) {
    if (!rules_ready({"conv2d", "batch_norm", "silu"})) {
        fail(st_unsupported_variant, nullptr,
             "V3C1022 注册表缺 onnx_expand 规则（conv2d/batch_norm/silu），CBS 结构无法按规则匹配");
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
    if (!verify_rule_sequence(u.seq, "conv_bn_silu", expand_shape{}).ok()) {
        std::string err =
            "CBS 的标准算子序列与映射表 conv_bn_silu 不一致（实际 [" + join_seq(u.seq) +
            "]）——导出与识别规则不得各写一套";
        fail(st_unrecognized_pattern, mul, err);
        return false;
    }
    return true;
}

bool matcher::recognize_plain_conv(const std::string& out_tensor, conv_unit& u) {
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
bool matcher::recognize_branch(const std::string& out_tensor, branch_unit& b) {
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

bool matcher::absorb_decode_segment(const std::string& boxes_tensor, std::string& dfl_out,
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
// pose 出口第三路：kpt 分支（cv4 三尺度 CBS + 图内已折叠的 kpts_decode）
// ==============================================================================
//
// 观察形态（库内魔改 pose 与原生 pose 同形，事实见 T1 取证报告 §2.4）：
//   出口 Concat(axis=1)[0]=dbox  [1]=cls  [2]=kpt
//   kpt ← Reshape[0|1, 3K, -1] ← Concat(axis=2)[xy, vis]
//        xy  ← Mul(strides[1,A]) ← Add(anchor[2,A]) ← Mul(2.0) ← Slice[0:2]
//        vis ← Sigmoid ← Slice[2:3]
//        两个 Slice 的数据源都是 Reshape[0|1, K, 3, -1] ← Concat(axis=2) ← 逐尺度
//        Reshape[0|1, 3K, -1] ← cv4.s.2（1×1，3K 通道）；cv4.s = 3×3 CBS → 3×3 CBS → 1×1
//
// 两个口径（不要放宽）：
// - **判据显式**：Reshape 目标形状、Slice 的 starts/ends/axes/steps、Mul/Add 的常量内容
//   （2.0 / anchor 网格 / strides 分段）都逐项核对**实测值**（由 build/t14_pose_evidence/
//   s10_t2_kpt_consts.json 与 s11_t2_kpt_wiring.json 读出），任一项不符 ⇒ 确定性拒绝。
// - **折叠语义（C7）**：坐标在图内已是 letterbox 像素（(2*pred + grid)*stride）、vis 已
//   sigmoid ⇒ 下游不得再 dfl_decode / 再 sigmoid。该约定的载体是 pose_head 的
//   decode_folded=true 参数。
//
// 与 cls/reg 分支的关系：cv4.s 与 cv2.s/cv3.s 同构（CBS 深度 2 + 1×1 尾），因此逐尺度
// 复用 recognize_branch 吸收（cv4 的 9 Conv + 6 Sigmoid + 6 Mul = 21 节点），本函数只
// 额外吸收后段 29 节点 ⇒ 整段 50 节点（T1 的 kpt_segment_inventory 口径）。
bool matcher::recognize_kpt_branch(const std::string& kpt_tensor, kpt_unit& k) {
    // 吸收计数口径：本函数进入前/后被 consumed_ 标记的节点数之差 = 本段吸收的源节点数
    // （cv4 三尺度 21 + 后段 29 = 50，与 T1 的 kpt_segment_inventory 同口径）。
    const size_t consumed_before =
        static_cast<size_t>(std::count(consumed_.begin(), consumed_.end(), true));
    k.absorbed = 0;
    auto shape_text = [](const std::vector<int64_t>& v) {
        std::string s = "[";
        for (size_t i = 0; i < v.size(); ++i) {
            if (i) s += ",";
            s += std::to_string(v[i]);
        }
        return s + "]";
    };
    auto is_const_side = [this](const std::string& t) { return is_constant_output(t); };

    // ── 末段 Reshape：目标形状必须是 [0|1, 3K, -1]（K = 关键点数，通道恒为 3K）──
    const pnn::node* tail = producer(kpt_tensor);
    if (!tail || tail->op_type != "Reshape" || tail->input.size() != 2) {
        fail(st_unrecognized_pattern, tail,
             "pose 出口 Concat 的第三路不是 Reshape（kpt 分支以 Reshape[0|1,3K,-1] 收尾）");
        return false;
    }
    std::vector<int64_t> tail_shape;
    if (!constant_ints(tail->input[1], tail_shape)) {
        fail(st_bad_tensor, tail, "kpt 分支末段 Reshape 的目标形状不是整型常量");
        return false;
    }
    if (tail_shape.size() != 3 || (tail_shape[0] != 0 && tail_shape[0] != 1) ||
        tail_shape[1] <= 0 || tail_shape[1] % 3 != 0) {
        fail(st_bad_attribute, tail,
             "kpt 分支末段 Reshape 的目标形状不是 [0|1, 3K, -1]（实际 " +
                 shape_text(tail_shape) + "）");
        return false;
    }
    {
        const std::vector<int64_t> want_flat =
            pose_kpt_flat_shape(static_cast<size_t>(tail_shape[1]));
        if (tail_shape[1] != want_flat[1] || tail_shape[2] != want_flat[2]) {
            fail(st_bad_attribute, tail,
                 "kpt 分支末段 Reshape 的目标形状不是 [0|1, 3K, -1]（实际 " +
                     shape_text(tail_shape) + "；graph_ir::pose_kpt_flat_shape 判据）");
            return false;
        }
    }
    k.kpt_channels = static_cast<size_t>(tail_shape[1]);
    const size_t kpt_points = k.kpt_channels / 3;
    mark(tail);

    // ── xy|vis 拼接：axis=2 即 3D 张量的末轴（这里拼的是坐标维，x/y 2 通道 + vis 1 通道）──
    const pnn::node* cat = producer(tail->input[0]);
    if (!cat || cat->op_type != "Concat" || cat->input.size() != 2) {
        fail(st_unrecognized_pattern, cat,
             "kpt 分支末段 Reshape 的输入不是 (xy, vis) 两路 Concat");
        return false;
    }
    {
        int64_t axis = 0;
        bool f = false;
        if (!attr_int(*cat, std_attr::kAxis, axis, f) || (axis != 2 && axis != -1)) {
            fail(st_bad_attribute, cat,
                 "kpt 分支的 (xy, vis) 拼接不是沿坐标维（axis 需为 2 或 -1）");
            return false;
        }
    }
    mark(cat);

    // 两路按实测顺序定死：[0]=xy（strides 乘完）、[1]=vis（sigmoid 之后）
    const pnn::node* vis_sig = producer(cat->input[1]);
    if (!vis_sig || vis_sig->op_type != "Sigmoid" || vis_sig->input.size() != 1) {
        fail(st_unrecognized_pattern, vis_sig,
             "kpt 分支的 vis 一路不是 Sigmoid(Slice[2:3])");
        return false;
    }
    const pnn::node* xy_scale_mul = producer(cat->input[0]);
    if (!xy_scale_mul || xy_scale_mul->op_type != "Mul" || xy_scale_mul->input.size() != 2) {
        fail(st_unrecognized_pattern, xy_scale_mul,
             "kpt 分支的 xy 一路末端不是 Mul(…, strides)");
        return false;
    }

    // ── vis 侧：Sigmoid ← Slice[2:3]（坐标维最后一通道 = 可见度）──
    mark(vis_sig);
    const pnn::node* vis_slice = producer(vis_sig->input[0]);
    if (!vis_slice || vis_slice->op_type != "Slice" || vis_slice->input.size() != 5) {
        fail(st_unrecognized_pattern, vis_slice,
             "kpt 分支的 vis 侧不是 Slice[2:3]（Sigmoid 必须作用在 vis 切片上）");
        return false;
    }
    // Slice 的四元组（opset 13 的输入序：data, starts, ends, axes, steps）
    auto read_slice = [this](const pnn::node& n, std::vector<int64_t>& starts,
                             std::vector<int64_t>& ends, std::vector<int64_t>& axes,
                             std::vector<int64_t>& steps) {
        return constant_ints(n.input[1], starts) && constant_ints(n.input[2], ends) &&
               constant_ints(n.input[3], axes) && constant_ints(n.input[4], steps);
    };
    {
        std::vector<int64_t> st, en, ax, sp;
        if (!read_slice(*vis_slice, st, en, ax, sp)) {
            fail(st_bad_tensor, vis_slice,
                 "kpt 分支 vis 侧 Slice 的 starts/ends/axes/steps 不是整型常量");
            return false;
        }
        const pose_kpt_slice_spec want_spec = pose_kpt_vis_slice();
        if (!seq_equals(st, want_spec.starts) || !seq_equals(en, want_spec.ends) ||
            !seq_equals(ax, want_spec.axes) || !seq_equals(sp, want_spec.steps)) {
            fail(st_bad_attribute, vis_slice,
                 "kpt 分支 vis 侧 Slice 的切法不是 starts=[2] ends=[3] axes=[2] steps=[1]"
                 "（实际 starts=" + shape_text(st) + " ends=" + shape_text(en) +
                     " axes=" + shape_text(ax) + " steps=" + shape_text(sp) + "）");
            return false;
        }
    }
    mark(vis_slice);

    // ── xy 侧：Mul(strides) ← Add(anchor) ← Mul(2.0) ← Slice[0:2] ──
    std::string stride_const;
    {
        const bool c0 = is_const_side(xy_scale_mul->input[0]);
        const bool c1 = is_const_side(xy_scale_mul->input[1]);
        if (c0 == c1) {
            fail(st_unrecognized_pattern, xy_scale_mul,
                 "kpt 分支 xy 侧的 Mul 必须是一路数据、一路 strides 常量");
            return false;
        }
        stride_const = c0 ? xy_scale_mul->input[0] : xy_scale_mul->input[1];
    }
    mark(xy_scale_mul);
    const pnn::node* xy_anchor_add = producer(
        is_const_side(xy_scale_mul->input[0]) ? xy_scale_mul->input[1]
                                             : xy_scale_mul->input[0]);
    if (!xy_anchor_add || xy_anchor_add->op_type != "Add" || xy_anchor_add->input.size() != 2) {
        fail(st_unrecognized_pattern, xy_anchor_add,
             "kpt 分支 xy 侧的 strides 乘之前不是 Add(…, anchor_grid)");
        return false;
    }
    std::string anchor_const;
    {
        const bool c0 = is_const_side(xy_anchor_add->input[0]);
        const bool c1 = is_const_side(xy_anchor_add->input[1]);
        if (c0 == c1) {
            fail(st_unrecognized_pattern, xy_anchor_add,
                 "kpt 分支的 anchor Add 必须是一路数据、一路 anchor 网格常量");
            return false;
        }
        anchor_const = c0 ? xy_anchor_add->input[0] : xy_anchor_add->input[1];
    }
    mark(xy_anchor_add);
    const pnn::node* xy_center_mul = producer(
        is_const_side(xy_anchor_add->input[0]) ? xy_anchor_add->input[1]
                                              : xy_anchor_add->input[0]);
    if (!xy_center_mul || xy_center_mul->op_type != "Mul" || xy_center_mul->input.size() != 2) {
        fail(st_unrecognized_pattern, xy_center_mul,
             "kpt 分支 xy 侧的 anchor Add 之前不是 Mul(…, 2.0)（kpts_decode 的 2*pred 折叠）");
        return false;
    }
    {
        // 2.0 常量：内容必须是标量 2（图内折叠 (2*pred + grid)*stride 的系数）
        const bool c0 = is_const_side(xy_center_mul->input[0]);
        const bool c1 = is_const_side(xy_center_mul->input[1]);
        if (c0 == c1) {
            fail(st_unrecognized_pattern, xy_center_mul,
                 "kpt 分支 xy 侧的 2*pred 乘必须是一路数据、一路标量常量");
            return false;
        }
        const std::string cst = c0 ? xy_center_mul->input[0] : xy_center_mul->input[1];
        std::vector<float> v;
        if (!constant_floats(cst, v) || v.size() != 1 || v[0] != kPoseKptCenterScale) {
            fail(st_bad_attribute, xy_center_mul,
                 "kpt 分支 xy 侧的 2*pred 常量不是标量 2.0（kpts_decode 折叠判据）");
            return false;
        }
    }
    mark(xy_center_mul);
    const pnn::node* xy_slice = producer(
        is_const_side(xy_center_mul->input[0]) ? xy_center_mul->input[1]
                                              : xy_center_mul->input[0]);
    if (!xy_slice || xy_slice->op_type != "Slice" || xy_slice->input.size() != 5) {
        fail(st_unrecognized_pattern, xy_slice, "kpt 分支的 xy 侧不是 Slice[0:2]");
        return false;
    }
    {
        std::vector<int64_t> st, en, ax, sp;
        if (!read_slice(*xy_slice, st, en, ax, sp)) {
            fail(st_bad_tensor, xy_slice,
                 "kpt 分支 xy 侧 Slice 的 starts/ends/axes/steps 不是整型常量");
            return false;
        }
        const pose_kpt_slice_spec want_spec = pose_kpt_xy_slice();
        if (!seq_equals(st, want_spec.starts) || !seq_equals(en, want_spec.ends) ||
            !seq_equals(ax, want_spec.axes) || !seq_equals(sp, want_spec.steps)) {
            fail(st_bad_attribute, xy_slice,
                 "kpt 分支 xy 侧 Slice 的切法不是 starts=[0] ends=[2] axes=[2] steps=[1]"
                 "（实际 starts=" + shape_text(st) + " ends=" + shape_text(en) +
                     " axes=" + shape_text(ax) + " steps=" + shape_text(sp) + "）");
            return false;
        }
    }
    mark(xy_slice);

    // 两个 Slice 必须吃同一份 Reshape[0|1, K, 3, -1]（xy 与 vis 同源）
    if (xy_slice->input[0] != vis_slice->input[0]) {
        fail(st_unrecognized_pattern, xy_slice,
             "kpt 分支的 xy 与 vis 两个 Slice 不是同一个 Reshape[0|1,K,3,-1] 的切片");
        return false;
    }
    const pnn::node* mid = producer(xy_slice->input[0]);
    if (!mid || mid->op_type != "Reshape" || mid->input.size() != 2) {
        fail(st_unrecognized_pattern, mid,
             "kpt 分支的两个 Slice 的数据源不是 Reshape[0|1, K, 3, -1]");
        return false;
    }
    {
        std::vector<int64_t> shape;
        if (!constant_ints(mid->input[1], shape)) {
            fail(st_bad_tensor, mid, "kpt 分支 Reshape[0|1,K,3,-1] 的目标形状不是整型常量");
            return false;
        }
        const std::vector<int64_t> want_mid = pose_kpt_mid_shape(kpt_points);
        if (shape.size() != want_mid.size() || (shape[0] != 0 && shape[0] != 1) ||
            shape[1] <= 0 || shape[2] != want_mid[2] || shape[3] != want_mid[3]) {
            fail(st_bad_attribute, mid,
                 "kpt 分支的展开 Reshape 目标形状不是 [0|1, K, 3, -1]（实际 " +
                     shape_text(shape) + "）");
            return false;
        }
        if (static_cast<size_t>(shape[1]) != kpt_points) {
            fail(st_bad_attribute, mid,
                 "kpt 分支的关键点数与通道数不自洽（K=" + std::to_string(shape[1]) +
                     " vs 3K=" + std::to_string(k.kpt_channels) + "）");
            return false;
        }
    }
    mark(mid);

    // ── 跨尺度拼接 Concat(axis=2)：逐尺度 Reshape[0|1, 3K, -1] ← cv4.s.2 ──
    const pnn::node* scale_cat = producer(mid->input[0]);
    if (!scale_cat || scale_cat->op_type != "Concat" || scale_cat->input.size() < 2) {
        fail(st_unrecognized_pattern, scale_cat,
             "kpt 分支的跨尺度拼接不是 Concat(≥2 路)");
        return false;
    }
    {
        int64_t axis = 0;
        bool f = false;
        if (!attr_int(*scale_cat, std_attr::kAxis, axis, f) || (axis != 2 && axis != -1)) {
            fail(st_bad_attribute, scale_cat,
                 "kpt 分支的跨尺度拼接不是沿末轴（axis 需为 2 或 -1）");
            return false;
        }
    }
    mark(scale_cat);
    const size_t scales = scale_cat->input.size();

    k.branch.resize(scales);
    k.in_channels.assign(scales, 0);
    for (size_t s = 0; s < scales; ++s) {
        const pnn::node* r = producer(scale_cat->input[s]);
        if (!r || r->op_type != "Reshape" || r->input.size() != 2) {
            fail(st_unrecognized_pattern, r,
                 "kpt 跨尺度拼接的输入不是逐尺度展平 Reshape");
            return false;
        }
        std::vector<int64_t> shape;
        if (!constant_ints(r->input[1], shape)) {
            fail(st_bad_tensor, r, "kpt 逐尺度展平 Reshape 的目标形状不是整型常量");
            return false;
        }
        // 逐尺度形状 [0|1, 3K, -1]（与末段 Reshape 同形，K 必须一致）
        const std::vector<int64_t> want_flat = pose_kpt_flat_shape(k.kpt_channels);
        if (shape.size() != want_flat.size() || (shape[0] != 0 && shape[0] != 1) ||
            shape[1] != want_flat[1] || shape[2] != want_flat[2]) {
            fail(st_bad_attribute, r,
                 "kpt 逐尺度展平 Reshape 的目标形状不是 [0|1, " +
                     std::to_string(k.kpt_channels) + ", -1]（实际 " + shape_text(shape) +
                     "）");
            return false;
        }
        mark(r);
        if (!recognize_branch(r->input[0], k.branch[s])) return false;
        if (k.branch[s].tail.k != 1 || k.branch[s].tail.stride != 1 ||
            k.branch[s].tail.pad != 0) {
            fail(st_bad_attribute, k.branch[s].tail.node,
                 "cv4 分支末端卷积必须是 1×1/s1/p0");
            return false;
        }
        if (k.branch[s].tail.out_c != k.kpt_channels) {
            fail(st_bad_attribute, k.branch[s].tail.node,
                 "cv4 分支末端输出通道数不等于 3K（" +
                     std::to_string(k.branch[s].tail.out_c) + " vs " +
                     std::to_string(k.kpt_channels) + "）");
            return false;
        }
        k.in_channels[s] = static_cast<int>(k.branch[s].depth > 0
                                                ? k.branch[s].cbs.front().conv.in_c
                                                : k.branch[s].tail.in_c);
    }

    // ── strides 常量：[1, A] 的逐尺度分段（实测 8×6400 / 16×1600 / 32×400）──
    std::vector<float> stride_vals;
    if (!constant_floats(stride_const, stride_vals)) {
        fail(st_bad_tensor, xy_scale_mul, "kpt 分支的 strides 常量无法读取为 float");
        return false;
    }
    const size_t anchors = stride_vals.size();
    if (anchors == 0) {
        fail(st_bad_attribute, xy_scale_mul, "kpt 分支的 strides 常量是空张量");
        return false;
    }
    // 静态输入维度：逐尺度锚点数 = (H/stride)×(W/stride)，strides 分段长度必须逐尺度吻合
    size_t in_h = 0, in_w = 0;
    {
        const pnn::graph& g = graph();
        if (g.input.empty() || !g.input[0].type || !g.input[0].type->tensor ||
            g.input[0].type->tensor->shape.dim.size() != 4) {
            fail(st_unsupported_variant, xy_scale_mul,
                 "kpt 分支的锚点/步长自证需要静态 [1,3,H,W] 图输入（当前图输入维度不可静态确定）");
            return false;
        }
        const auto& dims = g.input[0].type->tensor->shape.dim;
        if (!dims[2].dim_value_set || !dims[3].dim_value_set || dims[2].dim_value <= 0 ||
            dims[3].dim_value <= 0) {
            fail(st_unsupported_variant, xy_scale_mul,
                 "kpt 分支的锚点/步长自证需要静态 H/W（当前图输入为动态尺寸）");
            return false;
        }
        in_h = static_cast<size_t>(dims[2].dim_value);
        in_w = static_cast<size_t>(dims[3].dim_value);
    }
    struct stride_run {
        int stride;
        size_t count;
        size_t w;
        size_t h;
    };
    std::vector<stride_run> runs;
    for (float v : stride_vals) {
        if (v <= 0.0f || std::fabs(v - std::round(v)) > 1e-6f) {
            fail(st_bad_attribute, xy_scale_mul,
                 "kpt 分支的 strides 常量含非正整数（" + std::to_string(v) + "）");
            return false;
        }
        const int sv = static_cast<int>(std::lround(v));
        if (runs.empty() || runs.back().stride != sv) {
            runs.push_back({sv, 1, 0, 0});
        } else {
            ++runs.back().count;
        }
    }
    if (runs.size() != scales) {
        fail(st_unsupported_variant, xy_scale_mul,
             "kpt 分支的 strides 常量分段数（" + std::to_string(runs.size()) +
                 "）与 cv4 尺度数（" + std::to_string(scales) + "）不一致");
        return false;
    }
    k.strides.resize(scales);
    for (size_t s = 0; s < scales; ++s) {
        const size_t st = static_cast<size_t>(runs[s].stride);
        if (s > 0 && runs[s].stride <= runs[s - 1].stride) {
            fail(st_bad_attribute, xy_scale_mul,
                 "kpt 分支的 strides 分段不是递增（" + std::to_string(runs[s - 1].stride) +
                     " → " + std::to_string(runs[s].stride) + "）");
            return false;
        }
        if (in_h < st || in_w < st) {
            fail(st_bad_attribute, xy_scale_mul,
                 "kpt 分支的 strides=" + std::to_string(runs[s].stride) +
                     " 与输入尺寸 " + std::to_string(in_h) + "×" + std::to_string(in_w) +
                     " 不兼容");
            return false;
        }
        runs[s].h = in_h / st;
        runs[s].w = in_w / st;
        if (runs[s].count != runs[s].h * runs[s].w) {
            fail(st_bad_attribute, xy_scale_mul,
                 "kpt 分支的 strides 分段长度（" + std::to_string(runs[s].count) +
                     "）与三尺度假设 (S/stride)²（" + std::to_string(runs[s].h) + "×" +
                     std::to_string(runs[s].w) + "）不符");
            return false;
        }
        k.strides[s] = runs[s].stride;
    }

    // ── anchor 网格常量：[2, A]，row0 = x 索引、row1 = y 索引（逐尺度按 (h,w) 行优先展开）──
    std::vector<float> anchor_vals;
    if (!constant_floats(anchor_const, anchor_vals)) {
        fail(st_bad_tensor, xy_anchor_add, "kpt 分支的 anchor 网格常量无法读取为 float");
        return false;
    }
    std::vector<std::pair<size_t, size_t>> hw_runs;
    hw_runs.reserve(scales);
    for (size_t s = 0; s < scales; ++s) hw_runs.emplace_back(runs[s].h, runs[s].w);
    const std::vector<float> want_anchor = pose_anchor_grid(hw_runs);
    if (anchor_vals.size() != 2 * anchors || anchor_vals.size() != want_anchor.size()) {
        fail(st_bad_attribute, xy_anchor_add,
             "kpt 分支的 anchor 网格元素数（" + std::to_string(anchor_vals.size()) +
                 "）不是 2×锚点数（" + std::to_string(2 * anchors) + "）");
        return false;
    }
    for (size_t i = 0; i < want_anchor.size(); ++i) {
        if (anchor_vals[i] == want_anchor[i]) continue;
        // 布局：[2, A] 的 row-major ⇒ 前 A 项为 x 索引、后 A 项为 y 索引
        const bool row_y = i >= anchors;
        size_t local = row_y ? i - anchors : i;
        size_t s_idx = 0;
        while (s_idx < scales && local >= runs[s_idx].count) {
            local -= runs[s_idx].count;
            ++s_idx;
        }
        fail(st_bad_attribute, xy_anchor_add,
             "kpt 分支的 anchor 网格第 " + std::to_string(s_idx) + " 段第 " +
                 std::to_string(local) + " 项的 " + (row_y ? "y" : "x") +
                 " 不是期望值（实际 " + std::to_string(anchor_vals[i]) + "，期望 " +
                 std::to_string(want_anchor[i]) + "；graph_ir::pose_anchor_grid 判据）");
        return false;
    }

    k.kpt_shape = {static_cast<int>(kpt_points), 3};
    k.absorbed = static_cast<size_t>(std::count(consumed_.begin(), consumed_.end(), true)) -
                 consumed_before;
    return true;
}

// ==============================================================================
// DFL 表达：Reshape[0,4,reg_max,-1] → Transpose → Softmax → Transpose? → Conv(anchor)
//           → Reshape[0,4,-1]
// ==============================================================================

bool matcher::recognize_dfl(const std::string& dfl_out, dfl_unit& d) {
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

bool matcher::recognize_detect_head(const std::string& out_tensor,
                                    const std::string& kpt_tensor) {
    if (!rule_present("detect_head")) {
        fail(st_unsupported_variant, nullptr,
             "V3C1022 注册表缺 onnx_expand 规则（detect_head），无法按 pattern 匹配");
        return false;
    }
    const pnn::node* out = producer(out_tensor);
    if (!out) {
        fail(st_bad_tensor, nullptr, "图输出张量没有生产者: " + out_tensor);
        return false;
    }
    if (out->op_type != "Concat" || (out->input.size() != 2 && out->input.size() != 3)) {
        fail(st_unrecognized_pattern, out,
             "图输出不是 Concat(dbox, cls_prob[, kpt])（标准 ultralytics 检测/pose 图的 "
             "output0 形态；实际入数 " + std::to_string(out->input.size()) + "）");
        return false;
    }
    // pose 形态：单输出 3 输入出口的第三路，或 det+kpt 双输出里由 kpt_tensor 指认的
    // 独立 kpt 输出（T2 修复轮：导出件 = detect_head + pose_head 两个图输出）。
    const bool pose_form = (out->input.size() == 3) || !kpt_tensor.empty();
    const std::string kpt_source =
        (out->input.size() == 3) ? out->input[2] : kpt_tensor;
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

    // pose 形态：出口第三路是 kpt 分支（cv4 三尺度 CBS + 图内已解码的 kpts_decode）。
    // 识别放在发射之前：先把 21（cv4）+ 29（后段）= 50 个源节点整段标记为已消费，
    // 否则它们会落到 emit_value 的通用路径上（Reshape/Slice 等无归属 ⇒ V3C1021）。
    kpt_unit kpt;
    if (pose_form) {
        if (!recognize_kpt_branch(kpt_source, kpt)) return false;
        // 三尺度对齐：kpt 分支与 det 分支必须吃同一张特征图（照 cls/reg 的同款硬校验）
        if (kpt.branch.size() != scales) {
            fail(st_unrecognized_pattern, out,
                 "pose 出口的 kpt 分支尺度数（" + std::to_string(kpt.branch.size()) +
                     "）与 det 分支（" + std::to_string(scales) + "）不一致");
            return false;
        }
        for (size_t s = 0; s < scales; ++s) {
            if (kpt.branch[s].data_input != reg_branch[s].data_input) {
                fail(st_unrecognized_pattern, kpt.branch[s].tail.node,
                     "同一尺度的 kpt 与 reg 分支吃不同特征图（不是 yolov8-pose 头形态）");
                return false;
            }
            if (kpt.in_channels[s] != in_channels[s]) {
                fail(st_bad_attribute, kpt.branch[s].tail.node,
                     "kpt 分支输入通道与 det 分支不一致（" +
                         std::to_string(kpt.in_channels[s]) + " vs " +
                         std::to_string(in_channels[s]) + "）");
                return false;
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
    // add_op 会 push_back 到 net_.operators ⇒ 上面的引用在发射 pose_head 之后失效，
    // 名前缀先取出来（detect_head 的输出 value 名 = 该节点名）。
    const std::string detect_op_name = ro.name;
    for (size_t s = 0; s < scales; ++s) {
        const branch_unit* pair[2] = {&cls_branch[s], &reg_branch[s]};
        for (const branch_unit* b : pair) {
            for (const auto& c : b->cbs) {
                // M2：检测头内部 BN 的 epsilon 必须缺省（v1 DetectHeadOperator 固定 1e-5）
                if (!require_composite_bn_eps(c, "detect_head")) return false;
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
        auto v = verify_rule_sequence(seq, "detect_head", shape);
        if (!v.ok()) {
            fail(st_unrecognized_pattern, out,
                 "检测头的标准算子序列与映射表 detect_head 不一致: " + v.message());
            return false;
        }
    }

    // ── pose_head：kpt 分支的复合算子节点（与 detect_head 同款 composite 手法）──
    //
    // 边界：本节点只在 IR 层出现（与 detect_head 并列，两个图输出）；它的算子契约
    // （ports/params_schema/backends/CPU 前向）由 T3/T5 登记。T3 起
    // `ensure_builtin_registered` 同时登记 pose_head 的图级 onnx_expand 规则（operator
    // 级 snapshot_visible=false ⇒ 规则不进 RuleSetVersion），因此 check_expand_rules
    // 不再拒绝该节点；执行器前向属 T5。
    if (pose_form) {
        // ── 分支结构参数（C11-④：执行器必须能「纯由 params 构造自身」，照 detect_head 的表法）──
        // branch_depth：每尺度分支的层数（cv4 = CBS×n + 1×1 尾）。实测 n=2（3×3→3×3→1×1）
        //   ⇒ branch_depth=3；深度由图上事实（cbs 个数）推出，不写字面量。
        // cbs_channels：每尺度逐层输出通道，**scale-major 展平**（每尺度 branch_depth 项）。
        //   实测 3 尺度 × [16,16,9]（16=cv4.s.0/cv4.s.1 输出，9=3K=cv4.s.2 输出）⇒ 9 项，
        //   由 /model.22/cv4.{s}.{0,1,2}/conv/Conv 的权重形状读出
        //   （证据：build/t14_pose_evidence/s5_head_anatomy_compact.txt 的
        //    "cv4 (keypoint branch) CONV CHANNELS PER SCALE"）。
        //   末项即 3K 尾通道，与 kpt_channels 互为自证。
        const size_t pose_depth = kpt.branch[0].depth + 1;
        std::vector<int> cbs_channels;
        cbs_channels.reserve(scales * pose_depth);
        for (size_t s = 0; s < scales; ++s) {
            // 防御式断言：recognize_branch 已在（本文件前部）把每个分支的 depth 限死为
            // {0,2} ⇒ 三尺度必然同形，本分支实际不可达（T2 修复审查轮指出的措辞偏差，
            // 已改为「既有约束的断言」而非新增判据）。保留代码：若将来放宽
            // recognize_branch 的深度约束，单一 branch_depth 仍需在此确定性拒绝。
            if (kpt.branch[s].depth + 1 != pose_depth) {
                fail(st_unrecognized_pattern, kpt.branch[s].tail.node,
                     "cv4 逐尺度分支深度不一致（尺度 " + std::to_string(s) + " 为 " +
                         std::to_string(kpt.branch[s].depth + 1) + " 层，尺度 0 为 " +
                         std::to_string(pose_depth) +
                         " 层）——单一 branch_depth 无法表达，拒绝");
                return false;
            }
            for (const auto& c : kpt.branch[s].cbs) {
                cbs_channels.push_back(static_cast<int>(c.conv.out_c));
            }
            cbs_channels.push_back(static_cast<int>(kpt.branch[s].tail.out_c));
        }
        const size_t pose_index = add_op("pose_head", deps);
        auto& pc = net_.config.operators[pose_index];
        // 参数 schema 与 detect_head 分离（D1 已否：不改 detect_head 的参数 schema）
        //
        // 「非缺省才写」的一致性说明（T2 质量轮追问）：detect_head / sppf 的变点参数有
        // **既有缺省结构**可回落（不写键 = 旧结构），所以那些键只在值 ≠ 缺省时才写
        // （先例 batch_norm.eps，见 lower.cpp:187-193）。pose_head 是**新增算子**，它的
        // 每个参数都是 schema 里的必填构造项（C11-④：执行器要纯由 params 造出自身），
        // 不存在「不写键 = 某个兼容结构」的分支 ⇒ 全部无条件写出，少了任何一个都应被
        // 参数 schema 判定为非法。且该节点只出现在 pose 图里，office（det-only）图不会
        // 产出它 ⇒ 不影响任何既有 plan_hash（本轮 test_v3_acceptance 已复现 041c8bda42cf7007）。
        pc.params["kpt_channels"] = static_cast<int>(kpt.kpt_channels);
        pc.params["kpt_shape"] = kpt.kpt_shape;                  // {K, 3}
        pc.params["strides"] = kpt.strides;                      // {8,16,32}（实测常量读出）
        pc.params["in_channels_list"] = kpt.in_channels;         // {64,128,256}
        pc.params["branch_depth"] = static_cast<int>(pose_depth);  // 3（实测 CBS×2 + 1×1）
        pc.params["cbs_channels"] = cbs_channels;                // {16,16,9} × 3 尺度（展平）
        pc.params["decode_folded"] = true;                       // 图内已解码（C7）
        // 权重：cv4 三尺度分支（逐尺度 CBS×n + 1×1 尾），顺序与 detect_head 同构
        auto& pro = net_.operators[pose_index];
        for (size_t s = 0; s < scales; ++s) {
            for (const auto& c : kpt.branch[s].cbs) {
                if (!require_composite_bn_eps(c, "pose_head")) return false;
                push_param(pro, {c.conv.out_c, c.conv.in_c * c.conv.k * c.conv.k}, c.conv.weight);
                push_param(pro, {c.conv.out_c}, c.conv.bias);
                push_param(pro, {c.gamma.size()}, c.gamma);
                push_param(pro, {c.beta.size()}, c.beta);
                push_running(pro, c.mean, c.var);
            }
            const conv_unit& t = kpt.branch[s].tail;
            push_param(pro, {t.out_c, t.in_c * t.k * t.k}, t.weight);
            push_param(pro, {t.out_c}, t.bias);
        }
        net_.pose.kpt_channels = kpt.kpt_channels;
        net_.pose.kpt_shape = kpt.kpt_shape;
        net_.pose.strides = kpt.strides;
        net_.pose.branch_depth = pose_depth;
        net_.pose.cbs_channels = cbs_channels;
        net_.pose.decode_folded = true;
        net_.pose.absorbed_nodes = kpt.absorbed;
        // 独立 kpt 图输出（det+kpt 双输出形态）：把该输出张量记到 pose_head 算子名下，
        // 供 run() 按 graph.output 声明序回填 source_outputs（多输出导入）。
        if (out->input.size() != 3) emitted_[kpt_source] = net_.operators[pose_index].name;
        // 诊断（T2 质量门的「吸收前后计数差」）：kpt 段吸收的源节点数
        rep_.pose_form = true;
        rep_.kpt_segment_absorbed = kpt.absorbed;
    }

    net_.detect.num_classes = nc;
    net_.detect.reg_max = dfl.reg_max;
    net_.detect.scales = scales;
    net_.detect.branch_depth = branch_depth;
    net_.detect.in_channels.assign(in_channels.begin(), in_channels.end());
    net_.detect.decode_segment_dropped = (dropped > 0);
    net_.detect.dropped_decode_nodes = dropped;
    emitted_[out_tensor] = detect_op_name;
    return true;
}

// ==============================================================================
// 数据流递归
// ==============================================================================

bool matcher::emit_c2f(const std::string& out_tensor, const cbs_unit& cv2) {
    if (!rule_present("c2f")) {
        fail(st_unsupported_variant, nullptr,
             "V3C1022 注册表缺 onnx_expand 规则（c2f），无法按 pattern 匹配");
        return false;
    }
    if (!require_composite_bn_eps(cv2, "c2f")) return false;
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

    // Split：cv1 输出 → 两半。
    // 两种导出形态都认（判据等价，不得各写一套）：
    //   - opset 13 早期导出（库内 office 资产）：分段走 `split` **属性**，input.size()==1；
    //   - opset 17 导出（库内 pose 资产）：分段走**第二输入**的 int64 常量，input.size()==2。
    // 分段内容必须严格等于 (hidden, hidden)：这既是 chunk(2) 的语义，也让「导出侧一改
    // 分段就红」，识别不会悄悄认错。
    const pnn::node* split = producer(cat->input[0]);
    if (!split || split->op_type != "Split" || split->output.size() != 2 ||
        (split->input.size() != 1 && split->input.size() != 2)) {
        fail(st_unrecognized_pattern, split, "c2f 的首个 Concat 输入不是来自 Split(2)");
        return false;
    }
    // 分段来源：属性优先（存在时以属性为准），否则读第二输入常量
    std::vector<int64_t> split_sizes;
    bool split_sizes_known = false;
    {
        bool f = false;
        const std::vector<int64_t> attr_split = attr_ints(*split, std_attr::kSplit, f);
        if (f) {
            split_sizes = attr_split;
            split_sizes_known = true;
        } else if (split->input.size() == 2) {
            if (!constant_ints(split->input[1], split_sizes)) {
                fail(st_bad_tensor, split,
                     "c2f 的 Split 分段（第二输入）不是整型常量: " + split->input[1]);
                return false;
            }
            split_sizes_known = true;
        }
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
    if (split_sizes_known) {
        if (split_sizes.size() != 2 ||
            split_sizes[0] != static_cast<int64_t>(hidden) ||
            split_sizes[1] != static_cast<int64_t>(hidden)) {
            std::string got = "[";
            for (size_t i = 0; i < split_sizes.size(); ++i) {
                if (i) got += ",";
                got += std::to_string(split_sizes[i]);
            }
            got += "]";
            fail(st_bad_attribute, split,
                 "c2f 的 Split 分段不是 (hidden, hidden) = [" + std::to_string(hidden) +
                     "," + std::to_string(hidden) + "]（实际 " + got + "）");
            return false;
        }
    }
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
        auto v = verify_rule_sequence(seq, "c2f", shape);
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
        // M2：cv2 已在入口检查；此处覆盖 cv1 与各 Bottleneck 的 cbs（漏检任一就是静默错算）
        for (const cbs_unit* c : chain) {
            if (!require_composite_bn_eps(*c, "c2f")) return false;
        }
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

bool matcher::emit_sppf(const std::string& out_tensor, const cbs_unit& cv2) {
    if (!rule_present("sppf")) {
        fail(st_unsupported_variant, nullptr,
             "V3C1022 注册表缺 onnx_expand 规则（sppf），无法按 pattern 匹配");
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
    // 变体判别（T3）：结构**由图上事实决定**，参数写进 IR 交算子按参数构造自身。
    //   - cat->input[0] 的生产者直接是 Conv（裸 Conv 形态）⇒ cv1 = Conv（无激活），
    //     补恒等 BN 四元组（导出侧已把 BN 折进 Conv 权重），`cv1_act=false`；
    //     该形态来自 ultralytics 新版 SPPF(cv1 act=False) 的导出。
    //   - 否则走既有 CBS 三连识别（标准图含 BN 或补恒等四元组的既有分支）⇒ 缺省结构，
    //     **不写 cv1_act 键**（显式写缺省 true 会进 ir_hash/canonical_json，必破台账）。
    bool cv1_act = true;
    {
        const pnn::node* cv1_feeder = producer(cat->input[0]);
        if (cv1_feeder && cv1_feeder->op_type == "Conv") {
            std::string err;
            if (!parse_conv(*cv1_feeder, cv1.conv, err)) {
                fail(st_bad_attribute, cv1_feeder, err);
                return false;
            }
            mark(cv1_feeder);
            cv1.bn_eps = kBnIdentityEps;
            cv1.gamma = bn_identity_scale(cv1.conv.out_c, cv1.bn_eps);
            cv1.beta = bn_zeros(cv1.conv.out_c);
            cv1.mean = bn_zeros(cv1.conv.out_c);
            cv1.var = bn_ones(cv1.conv.out_c);
            cv1.seq = {"Conv"};
            cv1_act = false;
        } else if (!recognize_cbs(cat->input[0], cv1)) {
            return false;
        }
    }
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
        auto v = verify_rule_sequence(seq, "sppf", expand_shape{}, cv1_act);
        if (!v.ok()) {
            fail(st_unrecognized_pattern, cat, "sppf 的标准算子序列与映射表不一致: " + v.message());
            return false;
        }
    }

    // M2：sppf 的两个内部 CBS 都必须是缺省 epsilon（v1 SPPFOperator 内部 BN 固定 1e-5）
    if (!require_composite_bn_eps(cv1, "sppf") || !require_composite_bn_eps(cv2, "sppf"))
        return false;

    const std::string in_handle = emit_value(cv1.conv.input);
    if (failed_) return false;
    const size_t idx = add_op("sppf", {in_handle});
    {
        auto& oc = net_.config.operators[idx];
        oc.params["in_channels"] = static_cast<int>(cv1.conv.in_c);
        oc.params["out_channels"] = static_cast<int>(cv2.conv.out_c);
        oc.params["kernel_size"] = static_cast<int>(k);
        oc.params["mid_channels"] = static_cast<int>(cv1.conv.out_c);
        // 写键铁律（T3 质量门）：只在 cv1_act ≠ 缺省(true) 时写。IR params 恒进
        // ir_hash（serialize.cpp）与 canonical_json（exec_plan.cpp），对 office/CBS
        // 形态显式写 true 会破坏 bb0067336ec62d80 / 041c8bda42cf7007。先例：
        // batch_norm.eps（lower.cpp）。
        if (!cv1_act) oc.params["cv1_act"] = false;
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

std::string matcher::emit_concat(const pnn::node& n) {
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

std::string matcher::emit_upsample(const pnn::node& n) {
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

std::string matcher::emit_value(const std::string& tensor) {
    if (input_names_.count(tensor)) return input_handle(tensor);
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

mylib::result<matched_network> matcher::run() {
    if (!m_.graph) {
        fail(st_empty_graph, nullptr, "ONNX 模型缺少 graph");
        return mylib::result<matched_network>::failure(matcher_error_code(rep_.status),
                                                          rep_.detail);
    }
    const pnn::graph& g = graph();
    rep_.node_count = g.node.size();
    if (g.node.empty()) {
        fail(st_empty_graph, nullptr, "ONNX graph 没有任何节点");
        return mylib::result<matched_network>::failure(matcher_error_code(rep_.status),
                                                          rep_.detail);
    }

    // 索引
    consumed_.assign(g.node.size(), false);
    for (size_t i = 0; i < g.node.size(); ++i) {
        const auto& n = g.node[i];
        if (!n) {
            fail(st_empty_graph, nullptr, "节点为空（index " + std::to_string(i) + "）");
            return mylib::result<matched_network>::failure(matcher_error_code(rep_.status),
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
        return mylib::result<matched_network>::failure(matcher_error_code(rep_.status),
                                                          rep_.detail);
    }
    for (size_t i = 0; i < g.node.size(); ++i) {
        if (!g.node[i]->domain.empty()) {
            fail(st_fused_graph_input, g.node[i].get(),
                 "节点属于自定义算子域 \"" + g.node[i]->domain + "\"，不是标准 ONNX 域");
            return mylib::result<matched_network>::failure(matcher_error_code(rep_.status),
                                                              rep_.detail);
        }
    }

    // 允许集合门禁（与导出侧同一份 allowed_std_ops）
    for (size_t i = 0; i < g.node.size(); ++i) {
        const std::string& op = g.node[i]->op_type;
        if (!is_allowed_std_op(op)) {
            fail(st_unsupported_op, g.node[i].get(),
                 "算子 " + op + " 不在 graph_ir::allowed_std_ops() 允许集合内");
            return mylib::result<matched_network>::failure(matcher_error_code(rep_.status),
                                                              rep_.detail);
        }
    }

    // 多输入 / 多输出（T5 C 项）：
    // - 多输入：每个图输入是一个独立数据流源（lowering 会为每个源节点建一个 IR 图输入）；
    // - 单输出：走 detect_head 结构识别（yolov8 检测家族）；
    // - 多输出：逐输出按数据流形态发射（CBS/Concat/Resize 叶子）；detect_head 多输出
    //   不在此列（其内部节点会被判为未消费 ⇒ 确定性拒绝 + 清单）。
    if (g.input.empty()) {
        fail(st_unsupported_variant, g.node.front().get(), "图没有输入");
        return mylib::result<matched_network>::failure(matcher_error_code(rep_.status),
                                                          rep_.detail);
    }
    if (g.output.empty()) {
        fail(st_unsupported_variant, g.node.back().get(), "图没有输出");
        return mylib::result<matched_network>::failure(matcher_error_code(rep_.status),
                                                          rep_.detail);
    }
    for (const auto& in : g.input) input_names_.insert(in.name);
    // 图输入使用分析（P1）：真实名字/声明顺序 + 源节点绑定 + 不支持形态确定性拒绝
    if (!check_graph_inputs()) {
        return mylib::result<matched_network>::failure(matcher_error_code(rep_.status),
                                                       rep_.detail);
    }

    if (g.output.size() == 1) {
        // 单输出：检测/pose 头形态（出口 Concat(dbox, Sigmoid(cls)[, kpt])）走 detect_head
        // 识别；其余单输出图（如两个 CBS 分支 Concat 拼通道）走通用数据流发射。
        //
        // pose 分流口径（T2）：出口 Concat 为 3 输入时，第三路必须**确实**能被
        // recognize_kpt_branch 识别（Reshape/Concat/Slice/Sigmoid/Mul/Add 全链 + cv4 三尺度）；
        // 识别不了不做"弱条件放行"——直接按未识别形态确定性拒绝并给节点清单，
        // 避免把任意 3 路拼接图误当 pose 头。
        const pnn::node* out = producer(g.output[0].name);
        const size_t exit_arity =
            (out && out->op_type == "Concat") ? out->input.size() : 0;
        const pnn::node* cls_side = (exit_arity == 2 || exit_arity == 3)
                                        ? producer(out->input[1])
                                        : nullptr;
        // 2 输入 = 现有 det 形态（判据与改前逐字一致，office 零回归）；
        // 3 输入 = pose 形态，末路的可识别性由 recognize_detect_head → recognize_kpt_branch
        // 显式判定（识别不了 ⇒ 明确失败 + 节点清单，不做弱条件放行）。
        const bool detect_like = out && out->op_type == "Concat" &&
                                 (exit_arity == 2 || exit_arity == 3) && cls_side &&
                                 cls_side->op_type == "Sigmoid";
        if (detect_like) {
            if (!recognize_detect_head(g.output[0].name)) {
                return mylib::result<matched_network>::failure(
                    matcher_error_code(rep_.status), rep_.detail);
            }
            // 出口张量的生产算子：recognize_detect_head 记的是 detect_head（pose 形态下
            // 后面还追加了 pose_head，不能用 operators.back()）。
            const auto emit_it = emitted_.find(g.output[0].name);
            const std::string producer_op =
                (emit_it != emitted_.end()) ? emit_it->second : net_.operators.back().name;
            net_.source_outputs.emplace_back(g.output[0].name, producer_op);
        } else {
            const std::string handle = emit_value(g.output[0].name);
            if (failed_) {
                return mylib::result<matched_network>::failure(
                    matcher_error_code(rep_.status), rep_.detail);
            }
            net_.source_outputs.emplace_back(g.output[0].name, handle);
        }
    } else {
        // T2 修复轮：det+kpt 双输出形态（导出件 = detect_head 出口 Concat(dbox,cls) 与
        // pose_head 的 kpt 分支两个图输出，与 IR 的 outputs[] 声明序同序）。
        // 结构显著才走 pose 双输出识别：两路输出分别是一个 2 输入检测出口
        // Concat(dbox, cls_prob) 与一个形如 Reshape[0|1, 3K, -1] 的 kpt 根；否则按
        // 通用多输出逐叶发射。
        bool pose_pair = false;
        std::string det_out_name, kpt_out_name;
        if (g.output.size() == 2) {
            auto peek_reshape_shape = [this](const pnn::node* r,
                                              std::vector<int64_t>& shape) -> bool {
                if (!r || r->op_type != "Reshape" || r->input.size() != 2) return false;
                if (const pnn::tensor* init = initializer(r->input[1])) {
                    return tensor_ints(*init, shape);
                }
                const pnn::node* c = producer(r->input[1]);
                if (c && c->op_type == "Constant") {
                    const pnn::attribute* a = c->find_attribute(std_attr::kValue);
                    if (a && a->t) return tensor_ints(*a->t, shape);
                }
                return false;
            };
            auto is_detect_exit = [this](const pnn::node* out) {
                if (!out || out->op_type != "Concat" || out->input.size() != 2) return false;
                const pnn::node* cls_side = producer(out->input[1]);
                return cls_side && cls_side->op_type == "Sigmoid";
            };
            auto is_kpt_root = [&](const pnn::node* out) {
                std::vector<int64_t> shape;
                if (!out || !peek_reshape_shape(out, shape)) return false;
                return shape.size() == 3 && (shape[0] == 0 || shape[0] == 1) &&
                       shape[1] > 0 && shape[1] % 3 == 0 && shape[2] == -1;
            };
            for (const auto& o : g.output) {
                const pnn::node* out = producer(o.name);
                if (is_detect_exit(out) && det_out_name.empty()) {
                    det_out_name = o.name;
                } else if (is_kpt_root(out) && kpt_out_name.empty()) {
                    kpt_out_name = o.name;
                }
            }
            pose_pair = !det_out_name.empty() && !kpt_out_name.empty();
        }
        if (pose_pair) {
            if (!recognize_detect_head(det_out_name, kpt_out_name)) {
                return mylib::result<matched_network>::failure(
                    matcher_error_code(rep_.status), rep_.detail);
            }
            // source_outputs 必须按 graph.output 声明序（前端据此还原 IR.outputs）：
            // 用 emitted_ 取各输出张量对应的内部算子名（detect / pose 各一）。
            for (const auto& o : g.output) {
                auto it = emitted_.find(o.name);
                if (it == emitted_.end()) {
                    fail(st_bad_tensor, producer(o.name),
                         "pose 双输出形态的图输出 \"" + o.name +
                             "\" 未映射到内部算子（detect_head / pose_head）");
                    return mylib::result<matched_network>::failure(
                        matcher_error_code(rep_.status), rep_.detail);
                }
                net_.source_outputs.emplace_back(o.name, it->second);
            }
        } else {
            for (const auto& o : g.output) {
                const std::string handle = emit_value(o.name);
                if (failed_) {
                    return mylib::result<matched_network>::failure(
                        matcher_error_code(rep_.status), rep_.detail);
                }
                net_.source_outputs.emplace_back(o.name, handle);
            }
        }
    }
    if (failed_) {
        return mylib::result<matched_network>::failure(matcher_error_code(rep_.status),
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
        return mylib::result<matched_network>::failure(matcher_error_code(rep_.status),
                                                          rep_.detail);
    }

    // 图输入清单（P1）：按 ONNX 声明序 + 真实名字 + 直接消费它的内部算子名（IR 源节点名）
    for (const auto& vi : g.input) {
        matched_graph_input gi;
        gi.name = vi.name;
        for (const auto& op : net_.operators) {
            auto it = op_graph_inputs_.find(op.name);
            if (it == op_graph_inputs_.end()) continue;
            if (std::find(it->second.begin(), it->second.end(), vi.name) != it->second.end()) {
                gi.consumers.push_back(op.name);
            }
        }
        if (gi.consumers.empty()) {
            fail(st_unsupported_variant, nullptr,
                 "V3C1021 图输入 \"" + vi.name +
                     "\" 没有对应的 IR 源算子（识别结果与图输入清单不一致）");
            return mylib::result<matched_network>::failure(matcher_error_code(rep_.status),
                                                          rep_.detail);
        }
        net_.inputs.push_back(std::move(gi));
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

    rep_.status = matcher_status::ok;
    rep_.detail.clear();
    rep_.unrecognized.clear();
    return mylib::result<matched_network>::success(std::move(net_));
}

// ==============================================================================
// 规则驱动匹配（T5：OnnxRuleDesc::matcher / ::expander）
// ==============================================================================

bool matcher::rule_present(const char* internal_type) const {
    return rules_.find_onnx_rule(internal_type) != nullptr;
}

bool matcher::rules_ready(std::initializer_list<const char*> types) const {
    for (const char* t : types) {
        if (!rule_present(t)) return false;
    }
    return true;
}

std::vector<std::string> matcher::rule_pattern(const char* internal_type) const {
    const registry::OnnxRuleDesc* r = rules_.find_onnx_rule(internal_type);
    return r ? r->pattern : std::vector<std::string>{};
}

mylib::result<void> matcher::verify_rule_sequence(
    const std::vector<std::string>& observed, const std::string& op_type,
    const ::AI::neural_network::versioning::onnx::expand_shape& shape,
    bool sppf_cv1_act) const {
    // CBS 三连（conv_bn_silu）在 ONNX 图上不发射融合节点：序列由三条子规则 pattern
    // 拼接，融合规则（fold_cbs_conv_bn_silu）在编译期才生效（C11 无 mode 字段）。
    const bool cbs_only = (op_type == "conv_bn_silu");
    const registry::OnnxRuleDesc* rule = rules_.find_onnx_rule(op_type);
    if (!rule && !cbs_only) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "V3C1022 注册表缺 onnx_expand 规则: " + op_type +
                "（T5 matcher 以规则 pattern 为匹配依据）");
    }
    const std::vector<std::string>& pat =
        rule ? rule->pattern : std::vector<std::string>{};
    const std::string rule_name = rule ? rule->name : std::string("conv_bn_silu(cbs)");

    // 规则原子查找：必须出现在该规则 pattern 里（pattern 参与匹配的第一层）
    auto atom = [&pat, &op_type](const char* name) -> std::string {
        for (const auto& p : pat) {
            if (p == name) return p;
        }
        return std::string();
    };
    // 子形态规则拼接（CBS 三连 = conv2d + batch_norm + silu 三条规则的 pattern）
    std::vector<std::string> cbs;
    for (const char* sub : {"conv2d", "batch_norm", "silu"}) {
        const registry::OnnxRuleDesc* sr = rules_.find_onnx_rule(sub);
        if (!sr) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "V3C1022 注册表缺 onnx_expand 规则: " + std::string(sub) +
                    "（CBS 序列由三条子规则拼接）");
        }
        cbs.insert(cbs.end(), sr->pattern.begin(), sr->pattern.end());
    }

    std::vector<std::string> expected;
    auto expect_atom = [&](const char* name) -> mylib::result<void> {
        const std::string a = atom(name);
        if (a.empty()) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "V3C1022 规则 \"" + rule_name + "\" 的 pattern 缺少标准算子 \"" +
                    std::string(name) + "\"（观察序列里出现了它）");
        }
        expected.push_back(a);
        return mylib::result<void>::success();
    };
    auto push_cbs = [&]() { expected.insert(expected.end(), cbs.begin(), cbs.end()); };

    if (op_type == "conv_bn_silu") {
        // CBS 三连在 ONNX 图上不发射融合节点：序列由三条子规则 pattern 拼接，
        // 融合规则（fold_cbs_conv_bn_silu）在编译期才生效（C11 无 mode 字段）。
        expected = cbs;
    } else if (op_type == "conv2d" || op_type == "batch_norm" || op_type == "silu" ||
               op_type == "concat" || op_type == "upsample") {
        expected = pat;  // 单算子规则：pattern 即标准展开序列
    } else if (op_type == "c2f") {
        push_cbs();
        auto s = expect_atom("Split");
        if (!s.ok()) return s;
        for (std::size_t j = 0; j < shape.blocks; ++j) {
            push_cbs();
            push_cbs();
            if (shape.shortcut) {
                auto a = expect_atom("Add");
                if (!a.ok()) return a;
            }
        }
        auto c = expect_atom("Concat");
        if (!c.ok()) return c;
        push_cbs();
    } else if (op_type == "sppf") {
        // cv1 的形态由图上事实决定（`sppf` 算子的 cv1_act 配置）：CBS ⇒ 三连；
        // 裸 Conv ⇒ 只有 Conv（其 BN 由识别侧补恒等四元组，不参与标准算子序列）。
        // 这是「同一算子两态」的结构自证，不是按模型/版本分支。
        if (sppf_cv1_act) {
            push_cbs();
        } else {
            auto cv = expect_atom("Conv");
            if (!cv.ok()) return cv;
        }
        for (int i = 0; i < 3; ++i) {
            auto m = expect_atom("MaxPool");
            if (!m.ok()) return m;
        }
        auto c = expect_atom("Concat");
        if (!c.ok()) return c;
        push_cbs();
    } else if (op_type == "detect_head") {
        const size_t depth = shape.branch_depth > 1
                                 ? static_cast<size_t>(shape.branch_depth - 1)
                                 : 0;
        for (size_t s = 0; s < shape.scales; ++s) {
            for (int branch = 0; branch < 2; ++branch) {  // cls 再 reg
                for (size_t d = 0; d < depth; ++d) push_cbs();
                auto conv = expect_atom("Conv");
                if (!conv.ok()) return conv;
            }
        }
        for (size_t i = 0; i < shape.scales * 2; ++i) {
            auto r = expect_atom("Reshape");
            if (!r.ok()) return r;
        }
        for (const char* a : {"Concat", "Reshape", "Transpose", "Softmax", "Conv",
                              "Reshape", "Concat", "Sigmoid", "Concat"}) {
            auto e = expect_atom(a);
            if (!e.ok()) return e;
        }
    } else {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "V3C1022 规则 \"" + rule_name + "\" 的 matcher 键未知: " + (rule ? rule->matcher : std::string("<无>")));
    }

    if (expected != observed) {
        return mylib::result<void>::failure(
            mylib::error_code::serialization_error,
            "V3C1022 标准算子序列与规则 \"" + rule_name + "\" 不一致：观察到 [" +
                join_seq(observed) + "]，规则推导 [" + join_seq(expected) +
                "]（导出与识别不得各写一套规则）");
    }
    return mylib::result<void>::success();
}

// 哲学修复轮 M2（gate 1「唯一真源」/性质④）：
// v1 的复合算子 c2f/sppf/detect_head 内部 BN 的 epsilon 是**固定 1e-5**且不可注入
// （IR/权重包没有 eps 通道；改它属于 v1 算子契约改动，C1 禁止）。源模型里的
// BatchNormalization.epsilon ≠ 1e-5 时若照常发射，数值会静默按 1e-5 计算——恒等 BN
// 还会因 γ=√(1+ε) 与内部 1e-5 二次缩放产生 ~ε/2 相对偏差。因此这里确定性拒绝并
// 报出节点名与实测 eps，不让 IR 成为「不完整的唯一真源」。
bool matcher::require_composite_bn_eps(const cbs_unit& c, const char* composite) {
    if (std::fabs(c.bn_eps - kBnIdentityEps) <= 1e-12f) return true;
    const pnn::node* n = c.conv.node;
    const std::string node_name =
        n ? node_display_name(*n, static_cast<size_t>(std::max(0, index_of(n))))
          : std::string("<graph>");
    const std::string eps_text = std::to_string(c.bn_eps);
    fail(st_unsupported_variant, n,
         "V3C1021 复合算子 " + std::string(composite) +
             " 内部的 BatchNormalization.epsilon=" + eps_text + "（节点 " + node_name +
             "）不是库内复合算子支持的 1e-5：v1 复合算子的内部 BN epsilon 固定且不可注入"
             "（C1 不改 v1 算子契约），继续发射会静默按 1e-5 计算。请在源模型把 epsilon "
             "改为 1e-5，或改用独立的 batch_norm 形态（独立 BN 的 eps 由 IR 承载）。");
    return false;
}

}  // namespace

// ==============================================================================
// 状态码
// ==============================================================================

const char* matcher_status_name(matcher_status s) noexcept {
    switch (s) {
        case matcher_status::ok: return "ok";
        case matcher_status::empty_graph: return "empty_graph";
        case matcher_status::fused_graph_input: return "fused_graph_input";
        case matcher_status::unsupported_op: return "unsupported_op";
        case matcher_status::unrecognized_pattern: return "unrecognized_pattern";
        case matcher_status::unsupported_variant: return "unsupported_variant";
        case matcher_status::bad_attribute: return "bad_attribute";
        case matcher_status::bad_tensor: return "bad_tensor";
        case matcher_status::leftover_nodes: return "leftover_nodes";
        case matcher_status::missing_rule: return "missing_rule";
    }
    return "unknown";
}

mylib::error_code matcher_error_code(matcher_status s) noexcept {
    switch (s) {
        case matcher_status::ok: return mylib::error_code::success;
        case matcher_status::unsupported_op:
        case matcher_status::unrecognized_pattern:
        case matcher_status::unsupported_variant:
        case matcher_status::leftover_nodes: return mylib::error_code::unsupported;
        case matcher_status::bad_attribute:
        case matcher_status::bad_tensor: return mylib::error_code::serialization_error;
        case matcher_status::empty_graph:
        case matcher_status::fused_graph_input:
        case matcher_status::missing_rule: return mylib::error_code::invalid_argument;
    }
    return mylib::error_code::unknown;
}

// ==============================================================================
// 公共入口（v3 matcher；不调用 v1 识别器）
// ==============================================================================

mylib::result<matched_network> match_onnx_model(const parser::onnx::model& m,
                                                const registry::Registry& rules,
                                                matcher_report* report) {
    matcher_report local;
    matcher_report& rep = report ? *report : local;
    rep = matcher_report{};
    matcher rec(m, rules, rep);
    auto res = rec.run();
    if (!res.ok()) {
        std::string msg = "v3 matcher: [" + std::string(matcher_status_name(rep.status)) +
                          "] " + rep.detail;
        if (!rep.unrecognized.empty()) {
            msg += "（未识别节点 " + std::to_string(rep.unrecognized.size()) + " 个）";
        }
        return mylib::result<matched_network>::failure(res.error(), msg);
    }
    return res;
}

}  // namespace AI::neural_network::v3::frontend
