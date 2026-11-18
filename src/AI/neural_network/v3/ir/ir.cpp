// ir.cpp - V3 IR 核心类型实现（枚举名映射 / 连通性重建 / 查找）

#include "AI/neural_network/v3/ir/ir.h"

#include <algorithm>

namespace AI::neural_network::v3 {

// ── 枚举 ⇄ 名称 ─────────────────────────────────────────────────────────────

const char* dtype_name(DType d) noexcept {
    switch (d) {
        case DType::f32:     return "f32";
        case DType::f16:     return "f16";
        case DType::i32:     return "i32";
        case DType::i64:     return "i64";
        case DType::u8:      return "u8";
        case DType::boolean: return "bool";
    }
    return "unknown";
}

const char* layout_name(Layout l) noexcept {
    switch (l) {
        case Layout::nchw:     return "nchw";
        case Layout::nhwc:     return "nhwc";
        case Layout::sequence: return "sequence";
        case Layout::scalar:   return "scalar";
    }
    return "unknown";
}

const char* bitmap_space_name(BitmapSpace b) noexcept {
    switch (b) {
        case BitmapSpace::none:    return "none";
        case BitmapSpace::channel: return "channel";
        case BitmapSpace::spatial: return "spatial";
        case BitmapSpace::gemm:    return "gemm";
    }
    return "unknown";
}

const char* value_kind_name(ValueKind k) noexcept {
    switch (k) {
        case ValueKind::input:      return "input";
        case ValueKind::constant:   return "constant";
        case ValueKind::activation: return "activation";
    }
    return "unknown";
}

bool dtype_from_name(const std::string& s, DType& out) noexcept {
    if (s == "f32") { out = DType::f32; return true; }
    if (s == "f16") { out = DType::f16; return true; }
    if (s == "i32") { out = DType::i32; return true; }
    if (s == "i64") { out = DType::i64; return true; }
    if (s == "u8")  { out = DType::u8;  return true; }
    if (s == "bool") { out = DType::boolean; return true; }
    return false;
}

bool layout_from_name(const std::string& s, Layout& out) noexcept {
    if (s == "nchw")     { out = Layout::nchw; return true; }
    if (s == "nhwc")     { out = Layout::nhwc; return true; }
    if (s == "sequence") { out = Layout::sequence; return true; }
    if (s == "scalar")   { out = Layout::scalar; return true; }
    return false;
}

bool bitmap_space_from_name(const std::string& s, BitmapSpace& out) noexcept {
    if (s == "none")    { out = BitmapSpace::none; return true; }
    if (s == "channel") { out = BitmapSpace::channel; return true; }
    if (s == "spatial") { out = BitmapSpace::spatial; return true; }
    if (s == "gemm")    { out = BitmapSpace::gemm; return true; }
    return false;
}

bool value_kind_from_name(const std::string& s, ValueKind& out) noexcept {
    if (s == "input")      { out = ValueKind::input; return true; }
    if (s == "constant")   { out = ValueKind::constant; return true; }
    if (s == "activation") { out = ValueKind::activation; return true; }
    return false;
}

// ── 连通性重建 ──────────────────────────────────────────────────────────────

void Ir::rebuild_connectivity() {
    // 确定性：先按名索引（重复名取首个，由校验 pass 报 duplicate_name）
    std::map<std::string, Value*> by_name;
    for (auto& v : values) {
        by_name.emplace(v.name, &v);
    }

    for (auto& v : values) {
        v.producer.clear();
        v.consumers.clear();
    }

    auto bind_output = [&](const std::string& unit, const std::string& vname) {
        auto it = by_name.find(vname);
        if (it == by_name.end()) return;
        if (it->second->producer.empty()) {
            it->second->producer = unit;
        }
    };
    auto bind_input = [&](const std::string& unit, const std::string& vname) {
        auto it = by_name.find(vname);
        if (it == by_name.end()) return;
        it->second->consumers.push_back(unit);
    };

    // 节点先于桥：同一 value 被重复生产时，确定性地取节点侧首个生产者
    for (const auto& n : nodes) {
        for (const auto& [port, vname] : n.outputs) {
            (void)port;
            bind_output(n.name, vname);
        }
        for (const auto& [port, vname] : n.inputs) {
            (void)port;
            bind_input(n.name, vname);
        }
    }
    for (const auto& b : bridges) {
        bind_output(b.name, b.output);
        bind_input(b.name, b.input);
    }

    for (auto& v : values) {
        std::sort(v.consumers.begin(), v.consumers.end());
        v.consumers.erase(
            std::unique(v.consumers.begin(), v.consumers.end()),
            v.consumers.end());
    }
}

// ── 查找 ────────────────────────────────────────────────────────────────────

const Value* Ir::find_value(const std::string& vname) const noexcept {
    for (const auto& v : values) {
        if (v.name == vname) return &v;
    }
    return nullptr;
}

const Node* Ir::find_node(const std::string& nname) const noexcept {
    for (const auto& n : nodes) {
        if (n.name == nname) return &n;
    }
    return nullptr;
}

const Bridge* Ir::find_bridge(const std::string& bname) const noexcept {
    for (const auto& b : bridges) {
        if (b.name == bname) return &b;
    }
    return nullptr;
}

}  // namespace AI::neural_network::v3
