// registry.cpp - V3 统一注册表实现（含 RuleSetVersion 快照哈希）

#include "AI/neural_network/v3/registry/registry.h"

#include <algorithm>

#include <nlohmann/json.hpp>

#include "AI/neural_network/v3/ir/hash.h"

namespace AI::neural_network::v3::registry {

const char* param_type_name(ParamType t) noexcept {
    switch (t) {
        case ParamType::boolean:      return "bool";
        case ParamType::int64:        return "i64";
        case ParamType::float64:      return "f64";
        case ParamType::string:       return "str";
        case ParamType::int64_list:   return "i64s";
        case ParamType::float64_list: return "f64s";
    }
    return "unknown";
}

const char* port_dir_name(PortDir d) noexcept {
    return d == PortDir::input ? "in" : "out";
}

namespace {

using json = nlohmann::json;

mylib::result<void> check_key(const std::string& key, const char* what) {
    if (key.empty()) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            std::string(what) + " key must not be empty");
    }
    return mylib::result<void>::success();
}

}  // namespace

Registry& Registry::global() {
    static Registry inst;
    return inst;
}

// ── 注册 ────────────────────────────────────────────────────────────────────

mylib::result<void> Registry::register_operator(OperatorDesc desc) {
    auto chk = check_key(desc.op_key, "operator");
    if (!chk.ok()) return chk;
    if (desc.shared_state && desc.shared_state_contract.empty())
        return mylib::result<void>::failure(mylib::error_code::invalid_argument,
            "V3C1024 算子 " + desc.op_key + " 声明 shared_state=true 但未给 shared_state_contract 并发契约文本");
    if (operators_.count(desc.op_key)) {
        return mylib::result<void>::failure(
            mylib::error_code::already_exists,
            "operator already registered: " + desc.op_key);
    }
    std::string key = desc.op_key;
    operators_.emplace(key, std::move(desc));
    return mylib::result<void>::success();
}

mylib::result<void> Registry::register_fusion(FusionRule rule) {
    auto chk = check_key(rule.name, "fusion rule");
    if (!chk.ok()) return chk;
    if (fusions_.count(rule.name)) {
        return mylib::result<void>::failure(
            mylib::error_code::already_exists,
            "fusion rule already registered: " + rule.name);
    }
    std::string key = rule.name;
    fusions_.emplace(key, std::move(rule));
    return mylib::result<void>::success();
}

mylib::result<void> Registry::register_subgraph(SubgraphTemplate tmpl) {
    auto chk = check_key(tmpl.name, "subgraph template");
    if (!chk.ok()) return chk;
    if (subgraphs_.count(tmpl.name)) {
        return mylib::result<void>::failure(
            mylib::error_code::already_exists,
            "subgraph template already registered: " + tmpl.name);
    }
    std::string key = tmpl.name;
    subgraphs_.emplace(key, std::move(tmpl));
    return mylib::result<void>::success();
}

mylib::result<void> Registry::register_onnx_rule(OnnxRuleDesc desc) {
    auto chk = check_key(desc.internal_op, "onnx expand rule internal_op");
    if (!chk.ok()) return chk;
    auto chk_name = check_key(desc.name, "onnx expand rule name");
    if (!chk_name.ok()) return chk_name;
    if (onnx_rules_.count(desc.internal_op)) {
        return mylib::result<void>::failure(
            mylib::error_code::already_exists,
            "onnx expand rule already registered for op: " + desc.internal_op);
    }
    std::string key = desc.internal_op;
    onnx_rules_.emplace(key, std::move(desc));
    return mylib::result<void>::success();
}

mylib::result<void> Registry::register_task_kind(TaskKindDesc desc) {
    auto chk = check_key(desc.kind, "task kind");
    if (!chk.ok()) return chk;
    if (task_kinds_.count(desc.kind)) {
        return mylib::result<void>::failure(
            mylib::error_code::already_exists,
            "task kind already registered: " + desc.kind);
    }
    std::string key = desc.kind;
    task_kinds_.emplace(key, std::move(desc));
    return mylib::result<void>::success();
}

mylib::result<void> Registry::register_bridge(BridgeDesc desc) {
    auto chk = check_key(desc.key, "bridge");
    if (!chk.ok()) return chk;
    if (bridges_.count(desc.key)) {
        return mylib::result<void>::failure(
            mylib::error_code::already_exists,
            "bridge already registered: " + desc.key);
    }
    std::string key = desc.key;
    bridges_.emplace(key, std::move(desc));
    return mylib::result<void>::success();
}

mylib::result<void> Registry::register_processor(ProcessorDesc desc) {
    auto chk = check_key(desc.key, "processor");
    if (!chk.ok()) return chk;
    if (processors_.count(desc.key)) {
        return mylib::result<void>::failure(
            mylib::error_code::already_exists,
            "processor already registered: " + desc.key);
    }
    std::string key = desc.key;
    processors_.emplace(key, std::move(desc));
    return mylib::result<void>::success();
}

// ── 查找 ────────────────────────────────────────────────────────────────────

const OperatorDesc* Registry::find_operator(const std::string& op_key) const noexcept {
    auto it = operators_.find(op_key);
    return it == operators_.end() ? nullptr : &it->second;
}

const FusionRule* Registry::find_fusion(const std::string& name) const noexcept {
    auto it = fusions_.find(name);
    return it == fusions_.end() ? nullptr : &it->second;
}

const SubgraphTemplate* Registry::find_subgraph(const std::string& name) const noexcept {
    auto it = subgraphs_.find(name);
    return it == subgraphs_.end() ? nullptr : &it->second;
}

const OnnxRuleDesc* Registry::find_onnx_rule(const std::string& internal_op) const noexcept {
    auto it = onnx_rules_.find(internal_op);
    return it == onnx_rules_.end() ? nullptr : &it->second;
}

std::vector<std::string> Registry::onnx_rule_names() const {
    std::vector<std::string> out;
    out.reserve(onnx_rules_.size());
    for (const auto& [k, _] : onnx_rules_) out.push_back(k);
    return out;  // std::map 已按键升序
}

const TaskKindDesc* Registry::find_task_kind(const std::string& kind) const noexcept {
    auto it = task_kinds_.find(kind);
    return it == task_kinds_.end() ? nullptr : &it->second;
}

const BridgeDesc* Registry::find_bridge(const std::string& key) const noexcept {
    auto it = bridges_.find(key);
    return it == bridges_.end() ? nullptr : &it->second;
}

const ProcessorDesc* Registry::find_processor(const std::string& key) const noexcept {
    auto it = processors_.find(key);
    return it == processors_.end() ? nullptr : &it->second;
}

std::vector<std::string> Registry::operator_keys() const {
    std::vector<std::string> out;
    out.reserve(operators_.size());
    for (const auto& [k, _] : operators_) out.push_back(k);  // std::map 已按键升序
    return out;
}

std::vector<std::string> Registry::processor_keys() const {
    std::vector<std::string> out;
    out.reserve(processors_.size());
    for (const auto& [k, _] : processors_) out.push_back(k);  // std::map 已按键升序
    return out;
}

// ── 快照与 RuleSetVersion ───────────────────────────────────────────────────
// 只含声明式字段：函数对象（shape_fn / layout_rule / setup / weight_transform /
// validate）仅记存在性 0/1，绝不写指针（C12）。

std::string Registry::snapshot() const {
    json root;

    json ops = json::array();
    for (const auto& [key, d] : operators_) {
        // T3：operator 级开关（语义同 ParamSpec::snapshot_visible）——只影响快照/
        // 编译缓存版本，不改变既有 IR 的编译结果。pose_head 整条描述（ports/params/
        // has_shape_fn/backends…）都不进快照，故既有 plan_hash 台账不变。
        if (!d.snapshot_visible) continue;
        json o;
        o["op_key"] = key;
        o["version"] = d.version;
        json ports = json::array();
        for (const auto& p : d.ports) {
            json pe;
            pe["dir"] = port_dir_name(p.dir);
            pe["name"] = p.name;
            pe["required"] = p.required;
            ports.push_back(pe);
        }
        o["ports"] = ports;
        json params = json::array();
        for (const auto& p : d.params_schema) {
            // T9：只做类型校验放宽、不改变既有 IR 编译结果的声明不进快照
            // （见 registry.h ParamSpec::snapshot_visible；当前唯一用例是
            // batch_norm.eps —— 保住 T2 plan_hash 基线 dc1972e3b1876bbb）。
            if (!p.snapshot_visible) continue;
            json pe;
            pe["name"] = p.name;
            pe["required"] = p.required;
            pe["type"] = param_type_name(p.type);
            params.push_back(pe);
        }
        o["params"] = params;
        o["has_shape_fn"] = d.shape_fn ? 1 : 0;
        o["has_layout_rule"] = d.layout_rule ? 1 : 0;
        o["dtype_rule"] = static_cast<int>(d.dtype_rule);
        o["fixed_dtype"] = dtype_name(d.fixed_dtype);
        std::vector<std::string> backends = d.backends;
        std::sort(backends.begin(), backends.end());  // 集合语义，排序
        o["backends"] = backends;
        json block;
        block["name"] = d.block_rule.name;
        if (d.block_rule.required_out_space) {
            block["required_out_space"] =
                bitmap_space_name(*d.block_rule.required_out_space);
        } else {
            block["required_out_space"] = nullptr;
        }
        o["block_rule"] = block;
        json onnx;
        onnx["op_type"] = d.onnx_expand.onnx_op_type;
        onnx["emits"] = d.onnx_expand.emits;
        onnx["description"] = d.onnx_expand.description;
        o["onnx_expand"] = onnx;
        o["has_setup"] = d.setup ? 1 : 0;
        o["parity"] = d.parity;
        ops.push_back(o);
    }
    root["operators"] = ops;

    json fusions = json::array();
    for (const auto& [key, r] : fusions_) {
        json o;
        o["name"] = key;
        o["pattern"] = r.pattern;
        o["replacement"] = r.replacement;
        o["has_weight_transform"] = r.weight_transform ? 1 : 0;
        o["has_validate"] = r.validate ? 1 : 0;
        // T9 前置 D：三源权重合成入口只记存在性（C12 无指针）。未登记权重合成
        // 时该字段恒为 0，故 T1-T8 既有规则集快照内容不变（只在新增能力时变化）。
        o["has_weight_fold"] = r.weight_fold ? 1 : 0;
        o["description"] = r.description;
        fusions.push_back(o);
    }
    root["fusion_rules"] = fusions;

    json subgraphs = json::array();
    for (const auto& [key, t] : subgraphs_) {
        json o;
        o["name"] = key;
        o["pattern"] = t.pattern;
        o["expansion"] = t.expansion;
        o["description"] = t.description;
        subgraphs.push_back(o);
    }
    root["subgraph_templates"] = subgraphs;

    // T3 ONNX 图级展开规则：只在非空时输出，保证未登记规则时快照与 T1/T2 逐字节一致
    // （既有 plan_hash 基线不受新增能力影响）。
    if (!onnx_rules_.empty()) {
        json onnx_rules = json::array();
        for (const auto& [key, r] : onnx_rules_) {
            // T3：算子级 snapshot_visible=false 同样覆盖它的图级展开规则——
            // onnx_expand 规则只服务「该算子能否被前端发射」的存在性闸门
            // （frontend_onnx.cpp 的 check_expand_rules），不参与既有 IR 的编译；
            // 规则若进快照会改变 rule_set_version，从而破坏既有 5 个 plan_hash 台账
            // （pose_head 的规则与算子契约同源登记，见 lower.cpp 的
            //  ensure_builtin_registered）。
            auto op_it = operators_.find(key);
            if (op_it != operators_.end() && !op_it->second.snapshot_visible) continue;
            json o;
            o["name"] = r.name;
            o["internal_op"] = key;
            o["pattern"] = r.pattern;
            o["description"] = r.description;
            o["matcher"] = r.matcher;
            o["expander"] = r.expander;
            onnx_rules.push_back(o);
        }
        // 全部规则都被 operator 级开关隐藏时**不输出该段**（与「未登记任何规则」
        // 的既有快照逐字节一致——否则空的 onnx_expand_rules 数组仍会改变
        // rule_set_version，破坏 dc1972e3b1876bbb / 9e329b572655bcbb 等无 ONNX 规则
        // 注册表的台账）。
        if (!onnx_rules.empty()) root["onnx_expand_rules"] = onnx_rules;
    }

    json kinds = json::array();
    for (const auto& [key, t] : task_kinds_) {
        json o;
        o["kind"] = key;
        o["description"] = t.description;
        kinds.push_back(o);
    }
    root["task_kinds"] = kinds;

    json bridges = json::array();
    for (const auto& [key, b] : bridges_) {
        json o;
        o["key"] = key;
        o["description"] = b.description;
        o["from_space"] = b.from_space ? json(bitmap_space_name(*b.from_space))
                                       : json(nullptr);
        o["to_space"] = b.to_space ? json(bitmap_space_name(*b.to_space))
                                   : json(nullptr);
        o["from_layout"] = b.from_layout ? json(layout_name(*b.from_layout))
                                         : json(nullptr);
        o["to_layout"] = b.to_layout ? json(layout_name(*b.to_layout))
                                     : json(nullptr);
        bridges.push_back(o);
    }
    root["bridges"] = bridges;

    json procs = json::array();
    for (const auto& [key, p] : processors_) {
        json o;
        o["key"] = key;
        o["stateful"] = p.stateful;
        o["description"] = p.description;
        // T6：处理器契约的声明式字段（stage / 签名 / 参数 schema / 入口存在性）。
        // entry 只记 0/1（C12 无指针）；空处理器集合时该数组为空 ⇒ 快照与 T1-T5 逐字节一致。
        o["stage"] = p.stage;
        o["consumes"] = p.consumes;
        o["produces"] = p.produces;
        json params = json::array();
        for (const auto& ps : p.params_schema) {
            if (!ps.snapshot_visible) continue;  // 同 operator 段：仅校验放宽不进快照
            json pe;
            pe["name"] = ps.name;
            pe["required"] = ps.required;
            pe["type"] = param_type_name(ps.type);
            params.push_back(pe);
        }
        o["params"] = params;
        o["has_entry"] = p.entry ? 1 : 0;
        procs.push_back(o);
    }
    root["processors"] = procs;

    // nlohmann::json 对象按键有序 ⇒ dump 确定性
    return root.dump();
}

std::string Registry::rule_set_version() const {
    return fnv1a64_hex(snapshot());
}

}  // namespace AI::neural_network::v3::registry
