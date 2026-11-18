// serialize.cpp - IR 规范化序列化 / 反序列化 / 哈希实现
//
// 规范化保证（C12）：
// - values / nodes / tasks / bridges 按名排序后写出；outputs[] 保持声明序（有语义）
// - consumers 排序去重；params / ports 走 std::map 有序
// - 无时间戳 / 指针 / 遍历顺序敏感项；浮点最短往返表示，非有限值拒绝序列化
// - 显式类型标签 {"t":..,"v":..} 保证 ParamValue 往返无歧义

#include "AI/neural_network/v3/ir/serialize.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <variant>

#include <nlohmann/json.hpp>

#include "AI/neural_network/v3/ir/hash.h"

namespace AI::neural_network::v3 {

namespace {

using json = nlohmann::json;

// ── 解析错误载体 ────────────────────────────────────────────────────────────
struct ParseErr {
    std::string msg;
};

// 严格取字段：缺字段 / 类型不符 ⇒ 抛 ParseErr
class Field {
public:
    explicit Field(const json& j) : j_(j) {}

    const json& raw() const { return j_; }

    std::string str(const char* key) const {
        const json& v = need(key);
        if (!v.is_string()) fail(key, "string");
        return v.get<std::string>();
    }
    std::string str_or(const char* key, const std::string& dflt) const {
        if (!j_.is_object() || !j_.contains(key)) return dflt;
        return str(key);
    }
    std::int64_t i64(const char* key) const {
        const json& v = need(key);
        if (!v.is_number_integer()) fail(key, "integer");
        return v.get<std::int64_t>();
    }
    int i32(const char* key) const { return static_cast<int>(i64(key)); }
    json arr(const char* key) const {
        const json& v = need(key);
        if (!v.is_array()) fail(key, "array");
        return v;
    }
    Field obj(const char* key) const {
        const json& v = need(key);
        if (!v.is_object()) fail(key, "object");
        return Field(v);
    }

    std::vector<std::string> str_vec(const char* key) const {
        std::vector<std::string> out;
        for (const auto& e : arr(key)) {
            if (!e.is_string()) fail(key, "string[]");
            out.push_back(e.get<std::string>());
        }
        return out;
    }
    std::vector<std::int64_t> i64_vec(const char* key) const {
        std::vector<std::int64_t> out;
        for (const auto& e : arr(key)) {
            if (!e.is_number_integer()) fail(key, "integer[]");
            out.push_back(e.get<std::int64_t>());
        }
        return out;
    }

private:
    const json& j_;

    [[noreturn]] void fail(const char* key, const char* want) const {
        throw ParseErr{std::string("field \"") + key + "\" must be " + want};
    }
    const json& need(const char* key) const {
        if (!j_.is_object() || !j_.contains(key)) {
            throw ParseErr{std::string("missing field \"") + key + "\""};
        }
        return j_.at(key);
    }
};

// ── ParamValue ⇄ JSON ───────────────────────────────────────────────────────
bool param_to_json(const ParamValue& p, json& out) {
    out = json();
    if (const auto* b = std::get_if<bool>(&p)) {
        out["t"] = "bool"; out["v"] = *b; return true;
    }
    if (const auto* i = std::get_if<std::int64_t>(&p)) {
        out["t"] = "i64"; out["v"] = *i; return true;
    }
    if (const auto* d = std::get_if<double>(&p)) {
        if (!std::isfinite(*d)) return false;  // NaN/Inf 不可确定性序列化
        out["t"] = "f64"; out["v"] = *d; return true;
    }
    if (const auto* s = std::get_if<std::string>(&p)) {
        out["t"] = "str"; out["v"] = *s; return true;
    }
    if (const auto* vi = std::get_if<std::vector<std::int64_t>>(&p)) {
        out["t"] = "i64s";
        out["v"] = json::array();
        for (auto x : *vi) out["v"].push_back(x);
        return true;
    }
    if (const auto* vd = std::get_if<std::vector<double>>(&p)) {
        for (double x : *vd) {
            if (!std::isfinite(x)) return false;
        }
        out["t"] = "f64s";
        out["v"] = json::array();
        for (double x : *vd) out["v"].push_back(x);
        return true;
    }
    return false;
}

ParamValue param_from_json(const Field& f) {
    std::string t = f.str("t");
    const json& v = f.raw().at("v");
    if (t == "bool") {
        if (!v.is_boolean()) throw ParseErr{"param \"bool\" value must be boolean"};
        return ParamValue(v.get<bool>());
    }
    if (t == "i64") {
        if (!v.is_number_integer()) throw ParseErr{"param \"i64\" value must be integer"};
        return ParamValue(v.get<std::int64_t>());
    }
    if (t == "f64") {
        if (!v.is_number()) throw ParseErr{"param \"f64\" value must be number"};
        double d = v.get<double>();
        if (!std::isfinite(d)) throw ParseErr{"param \"f64\" value must be finite"};
        return ParamValue(d);
    }
    if (t == "str") {
        if (!v.is_string()) throw ParseErr{"param \"str\" value must be string"};
        return ParamValue(v.get<std::string>());
    }
    if (t == "i64s") {
        if (!v.is_array()) throw ParseErr{"param \"i64s\" value must be array"};
        std::vector<std::int64_t> out;
        for (const auto& e : v) {
            if (!e.is_number_integer()) throw ParseErr{"param \"i64s\" element must be integer"};
            out.push_back(e.get<std::int64_t>());
        }
        return ParamValue(std::move(out));
    }
    if (t == "f64s") {
        if (!v.is_array()) throw ParseErr{"param \"f64s\" value must be array"};
        std::vector<double> out;
        for (const auto& e : v) {
            if (!e.is_number()) throw ParseErr{"param \"f64s\" element must be number"};
            double d = e.get<double>();
            if (!std::isfinite(d)) throw ParseErr{"param \"f64s\" element must be finite"};
            out.push_back(d);
        }
        return ParamValue(std::move(out));
    }
    throw ParseErr{"unknown param type tag \"" + t + "\""};
}

json params_to_json(const Params& ps) {
    json out = json::object();
    for (const auto& [k, v] : ps) {  // std::map ⇒ 按键有序
        json cell;
        if (!param_to_json(v, cell)) {
            throw ParseErr{"param \"" + k + "\" contains non-finite float"};
        }
        out[k] = cell;
    }
    return out;
}

Params params_from_json(const Field& f) {
    Params out;
    const json& raw = f.raw();
    if (!raw.is_object()) throw ParseErr{"params must be object"};
    for (auto it = raw.begin(); it != raw.end(); ++it) {
        out.emplace(it.key(), param_from_json(Field(it.value())));
    }
    return out;
}

// ── 结构 ⇄ JSON ─────────────────────────────────────────────────────────────

json value_to_json(const Value& v) {
    json out;
    out["name"] = v.name;
    out["kind"] = value_kind_name(v.kind);
    out["dtype"] = dtype_name(v.dtype);
    out["shape"] = json::array();
    for (auto d : v.shape) out["shape"].push_back(d);
    out["layout"] = layout_name(v.layout);
    out["bitmap_space"] = bitmap_space_name(v.bitmap_space);
    out["producer"] = v.producer;
    std::vector<std::string> cons = v.consumers;
    std::sort(cons.begin(), cons.end());
    cons.erase(std::unique(cons.begin(), cons.end()), cons.end());
    out["consumers"] = cons;
    return out;
}

Value value_from_json(const Field& f) {
    Value v;
    v.name = f.str("name");
    if (!value_kind_from_name(f.str("kind"), v.kind)) {
        throw ParseErr{"unknown value kind for \"" + v.name + "\""};
    }
    if (!dtype_from_name(f.str("dtype"), v.dtype)) {
        throw ParseErr{"unknown dtype for \"" + v.name + "\""};
    }
    v.shape = f.i64_vec("shape");
    if (!layout_from_name(f.str("layout"), v.layout)) {
        throw ParseErr{"unknown layout for \"" + v.name + "\""};
    }
    if (!bitmap_space_from_name(f.str("bitmap_space"), v.bitmap_space)) {
        throw ParseErr{"unknown bitmap_space for \"" + v.name + "\""};
    }
    v.producer = f.str_or("producer", "");
    v.consumers = f.str_vec("consumers");
    return v;
}

json node_to_json(const Node& n) {
    json out;
    out["name"] = n.name;
    out["op"] = n.op_key;
    out["version"] = n.version;
    out["inputs"] = json::object();   // std::map ⇒ 按端口名有序
    for (const auto& [p, v] : n.inputs) out["inputs"][p] = v;
    out["outputs"] = json::object();
    for (const auto& [p, v] : n.outputs) out["outputs"][p] = v;
    out["params"] = params_to_json(n.params);
    return out;
}

Node node_from_json(const Field& f) {
    Node n;
    n.name = f.str("name");
    n.op_key = f.str("op");
    n.version = f.i32("version");
    {
        const json& ins = f.raw().at("inputs");
        if (!ins.is_object()) throw ParseErr{"node inputs must be object"};
        for (auto it = ins.begin(); it != ins.end(); ++it) {
            if (!it.value().is_string()) throw ParseErr{"port binding must be string"};
            n.inputs.emplace(it.key(), it.value().get<std::string>());
        }
        const json& outs = f.raw().at("outputs");
        if (!outs.is_object()) throw ParseErr{"node outputs must be object"};
        for (auto it = outs.begin(); it != outs.end(); ++it) {
            if (!it.value().is_string()) throw ParseErr{"port binding must be string"};
            n.outputs.emplace(it.key(), it.value().get<std::string>());
        }
    }
    n.params = params_from_json(f.obj("params"));
    return n;
}

json task_to_json(const Task& t) {
    json out;
    out["name"] = t.name;
    out["kind"] = t.kind;
    out["outputs"] = t.outputs;  // 保持声明序（多输出顺序有语义）
    out["head_spec"] = params_to_json(t.head_spec);
    out["post_processor"] = t.post_processor;
    out["loss"] = t.loss;
    out["metrics"] = t.metrics;
    return out;
}

Task task_from_json(const Field& f) {
    Task t;
    t.name = f.str("name");
    t.kind = f.str("kind");
    t.outputs = f.str_vec("outputs");
    t.head_spec = params_from_json(f.obj("head_spec"));
    t.post_processor = f.str_or("post_processor", "");
    t.loss = f.str_or("loss", "");
    t.metrics = f.str_vec("metrics");
    return t;
}

json bridge_to_json(const Bridge& b) {
    json out;
    out["name"] = b.name;
    out["bridge_key"] = b.bridge_key;
    out["input"] = b.input;
    out["output"] = b.output;
    out["params"] = params_to_json(b.params);
    return out;
}

Bridge bridge_from_json(const Field& f) {
    Bridge b;
    b.name = f.str("name");
    b.bridge_key = f.str("bridge_key");
    b.input = f.str("input");
    b.output = f.str("output");
    b.params = params_from_json(f.obj("params"));
    return b;
}

// 排序辅助：按名升序（规范化核心）
template <typename T>
std::vector<const T*> sorted_by_name(const std::vector<T>& items) {
    std::vector<const T*> out;
    out.reserve(items.size());
    for (const auto& x : items) out.push_back(&x);
    std::sort(out.begin(), out.end(),
              [](const T* a, const T* b) { return a->name < b->name; });
    return out;
}

json build_canonical(const Ir& ir) {
    json root;
    root["schema_version"] = ir.schema_version;
    root["name"] = ir.name;

    root["values"] = json::array();
    for (const Value* v : sorted_by_name(ir.values)) {
        root["values"].push_back(value_to_json(*v));
    }
    root["nodes"] = json::array();
    for (const Node* n : sorted_by_name(ir.nodes)) {
        root["nodes"].push_back(node_to_json(*n));
    }
    root["tasks"] = json::array();
    for (const Task* t : sorted_by_name(ir.tasks)) {
        root["tasks"].push_back(task_to_json(*t));
    }
    root["outputs"] = ir.outputs;  // 声明序保留
    root["bridges"] = json::array();
    for (const Bridge* b : sorted_by_name(ir.bridges)) {
        root["bridges"].push_back(bridge_to_json(*b));
    }
    return root;
}

}  // namespace

// ── 公开 API ────────────────────────────────────────────────────────────────

mylib::result<std::string> dump_json(const Ir& ir, bool pretty) {
    try {
        json root = build_canonical(ir);
        return mylib::result<std::string>::success(root.dump(pretty ? 2 : -1));
    } catch (const ParseErr& e) {
        return mylib::result<std::string>::failure(
            mylib::error_code::serialization_error, e.msg);
    } catch (const std::exception& e) {
        return mylib::result<std::string>::failure(
            mylib::error_code::serialization_error,
            std::string("dump failed: ") + e.what());
    }
}

mylib::result<Ir> parse_json(const std::string& text) {
    try {
        json root = json::parse(text);
        Field f(root);
        Ir ir;
        ir.schema_version = f.i32("schema_version");
        ir.name = f.str("name");
        for (const auto& e : f.arr("values")) ir.values.push_back(value_from_json(Field(e)));
        for (const auto& e : f.arr("nodes")) ir.nodes.push_back(node_from_json(Field(e)));
        for (const auto& e : f.arr("tasks")) ir.tasks.push_back(task_from_json(Field(e)));
        ir.outputs = f.str_vec("outputs");
        for (const auto& e : f.arr("bridges")) ir.bridges.push_back(bridge_from_json(Field(e)));
        return mylib::result<Ir>::success(std::move(ir));
    } catch (const ParseErr& e) {
        return mylib::result<Ir>::failure(mylib::error_code::parse_error, e.msg);
    } catch (const std::exception& e) {
        return mylib::result<Ir>::failure(
            mylib::error_code::parse_error, std::string("parse failed: ") + e.what());
    }
}

std::string ir_hash(const Ir& ir) {
    auto dumped = dump_json(ir, /*pretty=*/false);
    if (!dumped.ok()) return "";
    return fnv1a64_hex(dumped.value());
}

mylib::result<void> write_dump(const Ir& ir, const std::string& path, bool pretty) {
    auto dumped = dump_json(ir, pretty);
    if (!dumped.ok()) {
        return mylib::result<void>::failure(dumped.error(), dumped.message());
    }
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        return mylib::result<void>::failure(
            mylib::error_code::io_error, "cannot open dump path: " + path);
    }
    ofs << dumped.value();
    if (!ofs) {
        return mylib::result<void>::failure(
            mylib::error_code::io_error, "write failed: " + path);
    }
    return mylib::result<void>::success();
}

}  // namespace AI::neural_network::v3
