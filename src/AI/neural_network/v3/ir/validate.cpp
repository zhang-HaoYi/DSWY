// validate.cpp - IR 校验 pass 实现
//
// 确定性保证：
// - 非 fail-fast，收集全部诊断；
// - 每条诊断的 nodes 清单排序去重；
// - 最终按 (code, format()) 升序排序 ⇒ 同输入同输出文本。

#include "AI/neural_network/v3/ir/validate.h"

#include "AI/neural_network/v3/ir/multitask.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <sstream>
#include <variant>

namespace AI::neural_network::v3 {

const char* validate_code_name(ValidateCode code) noexcept {
    switch (code) {
        case ValidateCode::ok:                            return "ok";
        case ValidateCode::duplicate_name:                return "duplicate_name";
        case ValidateCode::unknown_value_ref:             return "unknown_value_ref";
        case ValidateCode::unknown_op:                    return "unknown_op";
        case ValidateCode::connectivity_mismatch:         return "connectivity_mismatch";
        case ValidateCode::duplicate_producer:            return "duplicate_producer";
        case ValidateCode::missing_port:                  return "missing_port";
        case ValidateCode::unknown_port:                  return "unknown_port";
        case ValidateCode::param_missing:                 return "param_missing";
        case ValidateCode::param_type_mismatch:           return "param_type_mismatch";
        case ValidateCode::shape_mismatch:                return "shape_mismatch";
        case ValidateCode::dtype_mismatch:                return "dtype_mismatch";
        case ValidateCode::layout_mismatch:               return "layout_mismatch";
        case ValidateCode::undeclared_output:             return "undeclared_output";
        case ValidateCode::unknown_output_decl:           return "unknown_output_decl";
        case ValidateCode::unknown_task_kind:             return "unknown_task_kind";
        case ValidateCode::task_output_undeclared:        return "task_output_undeclared";
        case ValidateCode::unknown_processor:             return "unknown_processor";
        case ValidateCode::bad_head_spec:                  return "bad_head_spec";
        case ValidateCode::bitmap_space_mismatch:         return "bitmap_space_mismatch";
        case ValidateCode::unknown_bridge:                return "unknown_bridge";
        case ValidateCode::bridge_value_missing:          return "bridge_value_missing";
        case ValidateCode::schema_version_unsupported:    return "schema_version_unsupported";
        case ValidateCode::invalid_param:                 return "invalid_param";
    }
    return "unknown_code";
}

std::string Diagnostic::format() const {
    std::ostringstream oss;
    oss << "V3IR" << static_cast<int>(code) << " " << validate_code_name(code)
        << ": " << message << " (nodes:";
    if (nodes.empty()) {
        oss << " <none>";
    } else {
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            oss << (i == 0 ? " " : ", ") << nodes[i];
        }
    }
    oss << ")";
    return oss.str();
}

std::string ValidateReport::to_string() const {
    std::string out;
    for (const auto& d : diagnostics) {
        out += d.format();
        out += '\n';
    }
    return out;
}

const Diagnostic* ValidateReport::first(ValidateCode code) const noexcept {
    for (const auto& d : diagnostics) {
        if (d.code == code) return &d;
    }
    return nullptr;
}

namespace {

// 收集器：add() 时对清单排序去重
class Collector {
public:
    void add(ValidateCode code, std::string message,
             std::vector<std::string> nodes) {
        Diagnostic d;
        d.code = code;
        d.message = std::move(message);
        std::sort(nodes.begin(), nodes.end());
        nodes.erase(std::unique(nodes.begin(), nodes.end()), nodes.end());
        d.nodes = std::move(nodes);
        rep_.diagnostics.push_back(std::move(d));
    }

    ValidateReport finish() && {
        std::sort(rep_.diagnostics.begin(), rep_.diagnostics.end(),
                  [](const Diagnostic& a, const Diagnostic& b) {
                      if (a.code != b.code) {
                          return static_cast<int>(a.code) < static_cast<int>(b.code);
                      }
                      return a.format() < b.format();
                  });
        return std::move(rep_);
    }

private:
    ValidateReport rep_;
};

std::string shape_str(const std::vector<std::int64_t>& s) {
    std::string out = "[";
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (i) out += ",";
        out += std::to_string(s[i]);
    }
    out += "]";
    return out;
}

// 形状比较：-1 为通配（任一侧为 -1 视为兼容），其余逐维相等
bool shapes_compatible(const std::vector<std::int64_t>& expected,
                       const std::vector<std::int64_t>& declared) {
    if (expected.size() != declared.size()) return false;
    for (std::size_t i = 0; i < expected.size(); ++i) {
        if (expected[i] == -1 || declared[i] == -1) continue;
        if (expected[i] != declared[i]) return false;
    }
    return true;
}

bool param_matches_type(const ParamValue& v, registry::ParamType t) {
    switch (t) {
        case registry::ParamType::boolean:     return std::holds_alternative<bool>(v);
        case registry::ParamType::int64:       return std::holds_alternative<std::int64_t>(v);
        case registry::ParamType::float64:     return std::holds_alternative<double>(v);
        case registry::ParamType::string:      return std::holds_alternative<std::string>(v);
        case registry::ParamType::int64_list:
            return std::holds_alternative<std::vector<std::int64_t>>(v);
        case registry::ParamType::float64_list:
            return std::holds_alternative<std::vector<double>>(v);
    }
    return false;
}

// 遍历参数值，收集非有限浮点（invalid_param）
void check_param_finite(const Params& ps, const std::string& unit,
                        Collector& out) {
    for (const auto& [k, v] : ps) {
        if (const auto* d = std::get_if<double>(&v)) {
            if (!std::isfinite(*d)) {
                out.add(ValidateCode::invalid_param,
                        "param \"" + k + "\" of \"" + unit +
                            "\" is non-finite",
                        {unit});
            }
        }
        if (const auto* vd = std::get_if<std::vector<double>>(&v)) {
            for (double x : *vd) {
                if (!std::isfinite(x)) {
                    out.add(ValidateCode::invalid_param,
                            "param \"" + k + "\" of \"" + unit +
                                "\" contains non-finite element",
                            {unit});
                }
            }
        }
    }
}

}  // namespace

ValidateReport validate(const Ir& ir, const registry::Registry& reg) {
    Collector out;

    // ── 8xxx schema ─────────────────────────────────────────────────────────
    if (ir.schema_version != kIrSchemaVersion) {
        out.add(ValidateCode::schema_version_unsupported,
                "schema_version " + std::to_string(ir.schema_version) +
                    " unsupported (expected " +
                    std::to_string(kIrSchemaVersion) + ")",
                {});
    }

    // ── 1001 重名（value / node / task / bridge 各自命名空间内） ─────────────
    auto check_dup = [&out](const auto& items, const char* what) {
        std::map<std::string, int> seen;
        for (const auto& x : items) seen[x.name]++;
        for (const auto& [n, c] : seen) {
            if (c > 1) {
                out.add(ValidateCode::duplicate_name,
                        std::string(what) + " \"" + n + "\" declared " +
                            std::to_string(c) + " times",
                        {n});
            }
        }
    };
    check_dup(ir.values, "value");
    check_dup(ir.nodes, "node");
    check_dup(ir.tasks, "task");
    check_dup(ir.bridges, "bridge");

    // value 名不得与 node/bridge 名冲突（producer 引用是同一命名空间）
    {
        std::set<std::string> value_names;
        for (const auto& v : ir.values) value_names.insert(v.name);
        std::vector<std::string> units;
        for (const auto& n : ir.nodes) units.push_back(n.name);
        for (const auto& b : ir.bridges) units.push_back(b.name);
        for (const auto& u : units) {
            if (value_names.count(u)) {
                out.add(ValidateCode::duplicate_name,
                        "unit name \"" + u + "\" collides with a value name",
                        {u});
            }
        }
    }

    // 索引（重名取首个，重名已单独报错）
    std::map<std::string, const Value*> value_by_name;
    for (const auto& v : ir.values) value_by_name.emplace(v.name, &v);

    auto value_exists = [&](const std::string& n) {
        return value_by_name.count(n) > 0;
    };

    // ── 1002 端口 / 桥引用了不存在的 value ──────────────────────────────────
    for (const auto& n : ir.nodes) {
        for (const auto& [port, v] : n.inputs) {
            if (!value_exists(v)) {
                out.add(ValidateCode::unknown_value_ref,
                        "node \"" + n.name + "\" input port \"" + port +
                            "\" references unknown value \"" + v + "\"",
                        {n.name});
            }
        }
        for (const auto& [port, v] : n.outputs) {
            if (!value_exists(v)) {
                out.add(ValidateCode::unknown_value_ref,
                        "node \"" + n.name + "\" output port \"" + port +
                            "\" references unknown value \"" + v + "\"",
                        {n.name});
            }
        }
    }
    for (const auto& b : ir.bridges) {
        if (!value_exists(b.input)) {
            out.add(ValidateCode::bridge_value_missing,
                    "bridge \"" + b.name + "\" input value \"" + b.input +
                        "\" does not exist",
                    {b.name});
        }
        if (!value_exists(b.output)) {
            out.add(ValidateCode::bridge_value_missing,
                    "bridge \"" + b.name + "\" output value \"" + b.output +
                        "\" does not exist",
                    {b.name});
        }
    }

    // ── 1004/1005 连通性一致性（与 rebuild_connectivity 推导对照） ─────────
    {
        // 推导期望 producer / consumers（确定性：节点先于桥、按声明序）
        std::map<std::string, std::set<std::string>> expect_consumers;
        std::map<std::string, std::vector<std::string>> producers_of;

        auto bind_out = [&](const std::string& unit, const std::string& v) {
            if (!value_exists(v)) return;
            producers_of[v].push_back(unit);
        };
        auto bind_in = [&](const std::string& unit, const std::string& v) {
            if (!value_exists(v)) return;
            expect_consumers[v].insert(unit);
        };
        for (const auto& n : ir.nodes) {
            for (const auto& [p, v] : n.outputs) { (void)p; bind_out(n.name, v); }
            for (const auto& [p, v] : n.inputs)  { (void)p; bind_in(n.name, v); }
        }
        for (const auto& b : ir.bridges) {
            bind_out(b.name, b.output);
            bind_in(b.name, b.input);
        }

        for (const auto& v : ir.values) {
            // 重复生产者
            auto pit = producers_of.find(v.name);
            if (pit != producers_of.end() && pit->second.size() > 1) {
                std::vector<std::string> plist = pit->second;
                out.add(ValidateCode::duplicate_producer,
                        "value \"" + v.name + "\" produced by " +
                            std::to_string(pit->second.size()) + " units",
                        plist);
            }
            // producer 声明一致性
            std::string want_producer;
            if (pit != producers_of.end()) want_producer = pit->second.front();
            if (v.producer != want_producer) {
                out.add(ValidateCode::connectivity_mismatch,
                        "value \"" + v.name + "\" producer declared \"" +
                            v.producer + "\" but derived \"" + want_producer +
                            "\"",
                        {v.name});
            }
            // consumers 声明一致性
            std::vector<std::string> want(
                expect_consumers[v.name].begin(),
                expect_consumers[v.name].end());
            std::vector<std::string> got = v.consumers;
            std::sort(got.begin(), got.end());
            got.erase(std::unique(got.begin(), got.end()), got.end());
            if (got != want) {
                std::vector<std::string> nodes = want;
                nodes.insert(nodes.end(), got.begin(), got.end());
                out.add(ValidateCode::connectivity_mismatch,
                        "value \"" + v.name +
                            "\" consumers do not match graph derivation",
                        nodes);
            }
        }
    }

    // ── 4002 outputs[] 引用存在性 ───────────────────────────────────────────
    for (const auto& o : ir.outputs) {
        if (!value_exists(o)) {
            out.add(ValidateCode::unknown_output_decl,
                    "outputs[] declares unknown value \"" + o + "\"", {o});
        }
    }

    // ── 节点级：2xxx 端口/参数、3xxx 形状/dtype/layout、6xxx 位图 ──────────
    for (const auto& n : ir.nodes) {
        const registry::OperatorDesc* op = reg.find_operator(n.op_key);
        if (!op) {
            out.add(ValidateCode::unknown_op,
                    "node \"" + n.name + "\" uses unregistered op \"" +
                        n.op_key + "\"",
                    {n.name});
            // 无契约可依，后续规则校验跳过
            check_param_finite(n.params, n.name, out);
            continue;
        }

        // 端口：必需端口缺失 / 未声明端口
        std::set<std::string> in_ports, out_ports;
        for (const auto& spec : op->ports) {
            (spec.dir == registry::PortDir::input ? in_ports : out_ports)
                .insert(spec.name);
        }
        for (const auto& spec : op->ports) {
            if (!spec.required) continue;
            if (spec.dir == registry::PortDir::input) {
                if (!n.inputs.count(spec.name)) {
                    out.add(ValidateCode::missing_port,
                            "node \"" + n.name + "\" (op " + n.op_key +
                                ") missing required input port \"" +
                                spec.name + "\"",
                            {n.name});
                }
            } else {
                if (!n.outputs.count(spec.name)) {
                    out.add(ValidateCode::missing_port,
                            "node \"" + n.name + "\" (op " + n.op_key +
                                ") missing required output port \"" +
                                spec.name + "\"",
                            {n.name});
                }
            }
        }
        for (const auto& [p, v] : n.inputs) {
            (void)v;
            if (!in_ports.count(p)) {
                out.add(ValidateCode::unknown_port,
                        "node \"" + n.name + "\" (op " + n.op_key +
                            ") binds undeclared input port \"" + p + "\"",
                        {n.name});
            }
        }
        for (const auto& [p, v] : n.outputs) {
            (void)v;
            if (!out_ports.count(p)) {
                out.add(ValidateCode::unknown_port,
                        "node \"" + n.name + "\" (op " + n.op_key +
                            ") binds undeclared output port \"" + p + "\"",
                        {n.name});
            }
        }

        // 参数 schema
        for (const auto& spec : op->params_schema) {
            auto it = n.params.find(spec.name);
            if (it == n.params.end()) {
                if (spec.required) {
                    out.add(ValidateCode::param_missing,
                            "node \"" + n.name + "\" (op " + n.op_key +
                                ") missing required param \"" + spec.name +
                                "\"",
                            {n.name});
                }
                continue;
            }
            if (!param_matches_type(it->second, spec.type)) {
                out.add(ValidateCode::param_type_mismatch,
                        "node \"" + n.name + "\" (op " + n.op_key +
                            ") param \"" + spec.name +
                            "\" has wrong type",
                        {n.name});
            }
        }
        check_param_finite(n.params, n.name, out);

        // 端口字典序首输入（确定性口径）
        const Value* first_in = nullptr;
        if (!n.inputs.empty()) {
            auto it = value_by_name.find(n.inputs.begin()->second);
            if (it != value_by_name.end()) first_in = it->second;
        }

        // 形状：shape_fn 推导 vs 声明（规则函数异常折叠为 shape_mismatch）
        if (op->shape_fn) {
            std::map<std::string, std::vector<std::int64_t>> in_shapes;
            for (const auto& [p, v] : n.inputs) {
                auto it = value_by_name.find(v);
                if (it != value_by_name.end()) in_shapes[p] = it->second->shape;
            }
            mylib::result<registry::ShapeResult> derived =
                mylib::result<registry::ShapeResult>::failure(
                    mylib::error_code::internal_error, "shape_fn not run");
            try {
                derived = op->shape_fn(in_shapes, n.params);
            } catch (const std::exception& e) {
                derived = mylib::result<registry::ShapeResult>::failure(
                    mylib::error_code::internal_error,
                    std::string("threw: ") + e.what());
            }
            if (!derived.ok()) {
                out.add(ValidateCode::shape_mismatch,
                        "node \"" + n.name + "\" (op " + n.op_key +
                            ") shape_fn failed: " + derived.message(),
                        {n.name});
            } else {
                for (const auto& [port, want] : derived.value()) {
                    auto bit = n.outputs.find(port);
                    if (bit == n.outputs.end()) continue;  // missing_port 已报
                    auto vit = value_by_name.find(bit->second);
                    if (vit == value_by_name.end()) continue;  // 1002 已报
                    if (!shapes_compatible(want, vit->second->shape)) {
                        out.add(ValidateCode::shape_mismatch,
                                "node \"" + n.name + "\" output port \"" +
                                    port + "\": derived " +
                                    shape_str(want) + " but declared " +
                                    shape_str(vit->second->shape),
                                {n.name});
                    }
                }
            }
        }

        // dtype
        for (const auto& [p, v] : n.outputs) {
            (void)p;
            auto it = value_by_name.find(v);
            if (it == value_by_name.end()) continue;
            const Value* outv = it->second;
            switch (op->dtype_rule) {
                case registry::DtypeRule::any:
                    break;
                case registry::DtypeRule::fixed:
                    if (outv->dtype != op->fixed_dtype) {
                        out.add(ValidateCode::dtype_mismatch,
                                "node \"" + n.name + "\" output \"" + v +
                                    "\" dtype " + dtype_name(outv->dtype) +
                                    " != fixed " +
                                    dtype_name(op->fixed_dtype),
                                {n.name});
                    }
                    break;
                case registry::DtypeRule::same_as_first_input:
                    if (first_in && outv->dtype != first_in->dtype) {
                        out.add(ValidateCode::dtype_mismatch,
                                "node \"" + n.name + "\" output \"" + v +
                                    "\" dtype " + dtype_name(outv->dtype) +
                                    " != first input dtype " +
                                    dtype_name(first_in->dtype),
                                {n.name});
                    }
                    break;
            }
        }

        // layout：layout_rule 推导 vs 声明；未设置则默认与首输入一致
        if (!n.outputs.empty()) {
            std::optional<Layout> want;
            if (op->layout_rule) {
                std::vector<Layout> in_layouts;
                for (const auto& [p, v] : n.inputs) {
                    (void)p;
                    auto it = value_by_name.find(v);
                    if (it != value_by_name.end()) {
                        in_layouts.push_back(it->second->layout);
                    }
                }
                try {
                    want = op->layout_rule(in_layouts);
                } catch (const std::exception& e) {
                    out.add(ValidateCode::layout_mismatch,
                            "node \"" + n.name + "\" (op " + n.op_key +
                                ") layout_rule threw: " + e.what(),
                            {n.name});
                }
            } else if (first_in) {
                want = first_in->layout;
            }
            if (want) {
                for (const auto& [p, v] : n.outputs) {
                    (void)p;
                    auto it = value_by_name.find(v);
                    if (it == value_by_name.end()) continue;
                    if (it->second->layout != *want) {
                        out.add(ValidateCode::layout_mismatch,
                                "node \"" + n.name + "\" output \"" + v +
                                    "\" layout " +
                                    layout_name(it->second->layout) +
                                    " != expected " + layout_name(*want),
                                {n.name});
                    }
                }
            }
        }

        // 位图空间：block_rule.required_out_space vs 输出声明
        if (op->block_rule.required_out_space) {
            for (const auto& [p, v] : n.outputs) {
                (void)p;
                auto it = value_by_name.find(v);
                if (it == value_by_name.end()) continue;
                if (it->second->bitmap_space !=
                    *op->block_rule.required_out_space) {
                    out.add(ValidateCode::bitmap_space_mismatch,
                            "node \"" + n.name + "\" output \"" + v +
                                "\" bitmap_space " +
                                bitmap_space_name(it->second->bitmap_space) +
                                " != required " +
                                bitmap_space_name(
                                    *op->block_rule.required_out_space),
                            {n.name});
                }
            }
        }
    }

    // ── 7xxx 桥注册与空间/布局契约 ─────────────────────────────────────────
    for (const auto& b : ir.bridges) {
        const registry::BridgeDesc* desc = reg.find_bridge(b.bridge_key);
        if (!desc) {
            out.add(ValidateCode::unknown_bridge,
                    "bridge \"" + b.name + "\" uses unregistered bridge \"" +
                        b.bridge_key + "\"",
                    {b.name});
            continue;
        }
        auto in_it = value_by_name.find(b.input);
        auto out_it = value_by_name.find(b.output);
        if (in_it != value_by_name.end() && desc->from_space &&
            in_it->second->bitmap_space != *desc->from_space) {
            out.add(ValidateCode::bitmap_space_mismatch,
                    "bridge \"" + b.name + "\" input bitmap_space " +
                        bitmap_space_name(in_it->second->bitmap_space) +
                        " != declared " +
                        bitmap_space_name(*desc->from_space),
                    {b.name});
        }
        if (in_it != value_by_name.end() && desc->from_layout &&
            in_it->second->layout != *desc->from_layout) {
            out.add(ValidateCode::layout_mismatch,
                    "bridge \"" + b.name + "\" input layout " +
                        layout_name(in_it->second->layout) +
                        " != declared " + layout_name(*desc->from_layout),
                    {b.name});
        }
        if (out_it != value_by_name.end() && desc->to_space &&
            out_it->second->bitmap_space != *desc->to_space) {
            out.add(ValidateCode::bitmap_space_mismatch,
                    "bridge \"" + b.name + "\" output bitmap_space " +
                        bitmap_space_name(out_it->second->bitmap_space) +
                        " != declared " + bitmap_space_name(*desc->to_space),
                    {b.name});
        }
        if (out_it != value_by_name.end() && desc->to_layout &&
            out_it->second->layout != *desc->to_layout) {
            out.add(ValidateCode::layout_mismatch,
                    "bridge \"" + b.name + "\" output layout " +
                        layout_name(out_it->second->layout) +
                        " != declared " + layout_name(*desc->to_layout),
                    {b.name});
        }
    }

    // ── 4001 多输出未声明：有产无消且不在 outputs[] ─────────────────────────
    {
        std::set<std::string> declared(ir.outputs.begin(), ir.outputs.end());
        for (const auto& v : ir.values) {
            if (v.consumers.empty() && !declared.count(v.name)) {
                std::vector<std::string> nodes;
                if (!v.producer.empty()) nodes.push_back(v.producer);
                out.add(ValidateCode::undeclared_output,
                        "value \"" + v.name +
                            "\" has no consumers and is not declared in "
                            "outputs[]",
                        nodes);
            }
        }
    }

    // ── 5xxx 任务 ───────────────────────────────────────────────────────────
    std::set<std::string> declared_outputs(ir.outputs.begin(),
                                           ir.outputs.end());
    for (const auto& t : ir.tasks) {
        if (!reg.find_task_kind(t.kind)) {
            out.add(ValidateCode::unknown_task_kind,
                    "task \"" + t.name + "\" uses unregistered kind \"" +
                        t.kind + "\"",
                    {t.name});
        }
        for (const auto& o : t.outputs) {
            if (!declared_outputs.count(o)) {
                out.add(ValidateCode::task_output_undeclared,
                        "task \"" + t.name + "\" output \"" + o +
                            "\" is not declared in outputs[]",
                        {t.name});
            }
        }
        if (!t.post_processor.empty() &&
            !reg.find_processor(t.post_processor)) {
            out.add(ValidateCode::unknown_processor,
                    "task \"" + t.name + "\" uses unregistered processor \"" +
                        t.post_processor + "\"",
                    {t.name});
        }
    }

    // ── 5xxx head spec（T5 多任务：仅对声明了 head_spec 的任务校验） ──────────
    {
        std::vector<std::string> head_diags;
        if (!validate_task_head_specs(ir, &head_diags)) {
            for (const auto& d : head_diags) {
                out.add(ValidateCode::bad_head_spec, d, {});
            }
        }
    }

    return std::move(out).finish();
}

}  // namespace AI::neural_network::v3
