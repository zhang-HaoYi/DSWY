// exec_plan.cpp - ExecPlan 规范化序列化 / plan_hash / 缓存键 / 位图派生
//
// 确定性口径（C12）：
// - canonical_json 只含结构字段：variant / ir_hash / rule_set_version /
//   bitmap_version / nodes（执行序）/ values（按名升序）/ bridges（按名升序）/
//   outputs / input_values / bitmap / schedule / memory / backward_order
// - 排除：operators（算子实例与权重字节）、指针、时间戳
// - nlohmann::json 对象按键有序（std::map）⇒ 同内容同文本
// - 位图成本模型全程整数（无浮点）⇒ 跨进程无舍入漂移（检查点决策 22）

#include "AI/neural_network/v3/compile/exec_plan.h"

#include <algorithm>
#include <nlohmann/json.hpp>
#include <set>
#include <sstream>

#include "AI/neural_network/v3/ir/hash.h"

namespace AI::neural_network::v3 {

using json = nlohmann::json;

const char* plan_variant_name(PlanVariant v) noexcept {
    switch (v) {
        case PlanVariant::infer: return "infer";
        case PlanVariant::train: return "train";
    }
    return "unknown";
}

bool plan_variant_from_name(const std::string& s, PlanVariant& out) noexcept {
    if (s == "infer") { out = PlanVariant::infer; return true; }
    if (s == "train") { out = PlanVariant::train; return true; }
    return false;
}

namespace {

// ── 类型化参数 → 显式标签 JSON（与 IR 序列化同风格；往返无歧义） ─────────────
bool param_to_json(const ParamValue& p, json& out) {
    if (const auto* b = std::get_if<bool>(&p)) {
        out["t"] = "bool"; out["v"] = *b; return true;
    }
    if (const auto* i = std::get_if<std::int64_t>(&p)) {
        out["t"] = "i64"; out["v"] = *i; return true;
    }
    if (const auto* d = std::get_if<double>(&p)) {
        out["t"] = "f64"; out["v"] = *d; return true;
    }
    if (const auto* s = std::get_if<std::string>(&p)) {
        out["t"] = "str"; out["v"] = *s; return true;
    }
    if (const auto* vi = std::get_if<std::vector<std::int64_t>>(&p)) {
        out["t"] = "i64s"; out["v"] = *vi; return true;
    }
    if (const auto* vd = std::get_if<std::vector<double>>(&p)) {
        out["t"] = "f64s"; out["v"] = *vd; return true;
    }
    return false;
}

json params_to_json(const Params& ps) {
    json j = json::object();
    for (const auto& [k, v] : ps) {
        json cell;
        if (!param_to_json(v, cell)) continue;  // 不可达：compile 前置扫描已拒非有限/未知
        j[k] = cell;
    }
    return j;
}

// ── 整数成本模型（op_key + params → 成本；无形状依赖，确定性） ───────────────
std::int64_t int_param(const Params& p, const char* key, std::int64_t def) {
    auto it = p.find(key);
    if (it == p.end()) return def;
    const ParamValue& v = it->second;
    if (const auto* i = std::get_if<std::int64_t>(&v)) return *i;
    if (const auto* d = std::get_if<double>(&v)) return static_cast<std::int64_t>(*d);
    if (const auto* b = std::get_if<bool>(&v)) return *b ? 1 : 0;
    if (const auto* vi = std::get_if<std::vector<std::int64_t>>(&v)) {
        std::int64_t sum = 0;
        for (std::int64_t x : *vi) sum += x;
        return sum;
    }
    if (const auto* vd = std::get_if<std::vector<double>>(&v)) {
        std::int64_t sum = 0;
        for (double x : *vd) sum += static_cast<std::int64_t>(x);
        return sum;
    }
    return def;
}

constexpr std::int64_t kGrain = 4096;  // 块粒度（整数成本单位 / 块）

std::int64_t node_cost(const PlanNode& n) {
    const Params& p = n.params;
    const std::string& k = n.op_key;
    if (k == "conv2d" || k == "conv_bn_silu") {
        return int_param(p, "in_channels", 1) * int_param(p, "out_channels", 1) *
               int_param(p, "kernel_size", 1) * int_param(p, "kernel_size", 1);
    }
    if (k == "batch_norm") return int_param(p, "num_features", 1) * 16;
    if (k == "silu" || k == "activation") return 64;
    if (k == "max_pool2d" || k == "avg_pool2d") return 32;
    if (k == "upsample") return 16;
    if (k == "concat") return 16;
    if (k == "dense") {
        return int_param(p, "in_features", 1) * int_param(p, "out_features", 1);
    }
    if (k == "c2f") {
        const std::int64_t in = int_param(p, "in_channels", 1);
        const std::int64_t out = int_param(p, "out_channels", 1);
        const std::int64_t n = int_param(p, "n", 1);
        return (in * out) * (n + 1) / 2 + 4096;
    }
    if (k == "sppf") {
        return int_param(p, "in_channels", 1) * int_param(p, "out_channels", 1) * 3 +
               2048;
    }
    if (k == "detect_head") {
        return int_param(p, "in_channels_list", 0) * 512 + 4096;
    }
    if (k == "pose_head") {
        // 与 detect_head 同款：**只由 IR params 派生的整数成本**（无浮点、无形状/
        // 运行期依赖、无随机或时间项）⇒ 同一 IR 在不同进程/不同运行下逐位相同，
        // pose 图的 bitmap/schedule/plan_hash 因此可复现（C12）。算力主项是 cv4 三尺度
        // CBS（每层 in×out）：Σ(in_channels_list) × kpt_channels × branch_depth × 256，
        // 常数项 8192 与 detect_head 的 4096 同量级；det-only 图无 pose_head ⇒ 既有
        // 5 个 plan_hash 台账不受影响。
        return int_param(p, "in_channels_list", 0) * int_param(p, "kpt_channels", 1) *
                   int_param(p, "branch_depth", 1) * 256 +
               8192;
    }
    return 512;
}

int clamp_budget(int b) {
    if (b < 1) b = 1;
    if (b > 64) b = 64;
    return b;
}

}  // namespace

// ── 位图派生（C10） ──────────────────────────────────────────────────────────
Bitmap derive_bitmap(const std::vector<PlanNode>& nodes,
                     const std::vector<Value>& values,
                     int thread_budget) {
    Bitmap bm;
    bm.thread_budget = clamp_budget(thread_budget);

    std::map<std::string, BitmapSpace> space_of;
    for (const auto& v : values) space_of[v.name] = v.bitmap_space;

    bm.entries.reserve(nodes.size());
    for (const auto& n : nodes) {
        BitmapEntry e;
        e.node = n.name;
        e.cost = node_cost(n);
        // 输出 value 的位图空间（无输出绑定 = none）
        e.space = BitmapSpace::none;
        if (!n.outputs.empty()) {
            auto it = space_of.find(n.outputs.begin()->second);
            if (it != space_of.end()) e.space = it->second;
        }
        std::int64_t blocks = (e.cost + kGrain - 1) / kGrain;  // 向上取整
        if (blocks < 1) blocks = 1;
        if (blocks > bm.thread_budget) blocks = bm.thread_budget;
        e.blocks = static_cast<int>(blocks);
        e.width = e.blocks;
        bm.entries.push_back(std::move(e));
    }
    bm.version = bitmap_version_of(bm);
    return bm;
}

std::string bitmap_version_of(const Bitmap& bm) {
    std::ostringstream oss;
    oss << "budget=" << clamp_budget(bm.thread_budget) << "\n";
    for (const auto& e : bm.entries) {
        oss << e.node << '|' << bitmap_space_name(e.space) << '|'
            << e.blocks << '|' << e.width << '|' << e.cost << '\n';
    }
    return fnv1a64_hex(oss.str());
}

// ── 规范化结构文本 / hash / 缓存键 ──────────────────────────────────────────
std::string ExecPlan::canonical_json() const {
    json root;
    root["schema"] = schema_version;
    root["ir_hash"] = ir_hash;
    root["rule_set_version"] = rule_set_version;
    root["bitmap_version"] = bitmap_version;
    root["variant"] = plan_variant_name(variant);
    root["input_values"] = input_values;
    root["outputs"] = outputs;

    json nodes_j = json::array();
    for (const auto& n : nodes) {
        json jn;
        jn["name"] = n.name;
        jn["op_key"] = n.op_key;
        jn["version"] = n.version;
        json ins = json::object();
        for (const auto& [p, v] : n.inputs) ins[p] = v;
        json outs = json::object();
        for (const auto& [p, v] : n.outputs) outs[p] = v;
        jn["inputs"] = ins;
        jn["outputs"] = outs;
        jn["params"] = params_to_json(n.params);
        jn["weight_axis_perm"] = n.weight_axis_perm;
        nodes_j.push_back(std::move(jn));
    }
    root["nodes"] = nodes_j;

    // values 按名升序（执行/诊断用，语义无关顺序 ⇒ 规范化排序）
    std::vector<const Value*> vs;
    vs.reserve(values.size());
    for (const auto& v : values) vs.push_back(&v);
    std::sort(vs.begin(), vs.end(), [](const Value* a, const Value* b) {
        return a->name < b->name;
    });
    json vals = json::array();
    for (const Value* v : vs) {
        json jv;
        jv["name"] = v->name;
        jv["kind"] = value_kind_name(v->kind);
        jv["dtype"] = dtype_name(v->dtype);
        json shape = json::array();
        for (auto d : v->shape) shape.push_back(d);
        jv["shape"] = shape;
        jv["layout"] = layout_name(v->layout);
        jv["bitmap_space"] = bitmap_space_name(v->bitmap_space);
        jv["producer"] = v->producer;
        json cons = json::array();
        std::vector<std::string> cs = v->consumers;
        std::sort(cs.begin(), cs.end());
        cs.erase(std::unique(cs.begin(), cs.end()), cs.end());
        for (const auto& c : cs) cons.push_back(c);
        jv["consumers"] = cons;
        vals.push_back(std::move(jv));
    }
    root["values"] = vals;

    // bridges 按名升序
    std::vector<const PlanBridge*> brs;
    for (const auto& b : bridges) brs.push_back(&b);
    std::sort(brs.begin(), brs.end(), [](const PlanBridge* a, const PlanBridge* b) {
        return a->name < b->name;
    });
    json brs_j = json::array();
    for (const PlanBridge* b : brs) {
        json jb;
        jb["name"] = b->name;
        jb["bridge_key"] = b->bridge_key;
        jb["input"] = b->input;
        jb["output"] = b->output;
        jb["params"] = params_to_json(b->params);
        brs_j.push_back(std::move(jb));
    }
    root["bridges"] = brs_j;

    json bm_j;
    bm_j["thread_budget"] = bitmap.thread_budget;
    json entries = json::array();
    for (const auto& e : bitmap.entries) {
        json je;
        je["node"] = e.node;
        je["space"] = bitmap_space_name(e.space);
        je["blocks"] = e.blocks;
        je["width"] = e.width;
        je["cost"] = e.cost;
        entries.push_back(std::move(je));
    }
    bm_j["entries"] = entries;
    bm_j["version"] = bitmap.version;
    root["bitmap"] = bm_j;

    json sch = json::array();
    for (const auto& s : schedule) {
        json js;
        js["node"] = s.node;
        js["blocks"] = s.blocks;
        js["width"] = s.width;
        js["cost"] = s.cost;
        sch.push_back(std::move(js));
    }
    root["schedule"] = sch;

    json mem;
    mem["peak_bytes"] = memory.peak_bytes;
    mem["arena_bytes"] = memory.arena_bytes;
    json slots = json::array();
    for (const auto& s : memory.slots) {
        json js;
        js["slot"] = s.slot;
        js["value"] = s.value;
        js["size_bytes"] = s.size_bytes;
        js["dynamic"] = s.dynamic;
        js["first_step"] = s.first_step;
        js["last_step"] = s.last_step;
        slots.push_back(std::move(js));
    }
    mem["slots"] = slots;
    json aliases = json::array();
    std::vector<std::pair<std::string, int>> al = memory.aliases;
    std::sort(al.begin(), al.end());
    for (const auto& [v, s] : al) {
        aliases.push_back(json::array({v, s}));
    }
    mem["aliases"] = aliases;
    root["memory"] = mem;

    root["backward_order"] = backward_order;

    return root.dump();
}

std::string ExecPlan::plan_hash() const {
    const std::string text = canonical_json();
    if (text.empty()) return std::string();
    return fnv1a64_hex(text);
}

std::string ExecPlan::cache_key() const {
    return ir_hash + "|" + rule_set_version + "|" + bitmap_version;
}

}  // namespace AI::neural_network::v3
