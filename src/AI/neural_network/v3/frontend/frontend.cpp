// frontend.cpp - V3 前端公共实现：权重包索引 + IR 命名/顺序规范化（canonicalize）
//
// canonicalize 的确定性口径（两前端同 hash 的根，见 frontend.h）：
// 1) 生产者索引：value ← 节点输出；重复生产者 ⇒ 确定性拒绝。
// 2) 结构化 DFS：从 ir.outputs 声明序出发，对每个生产节点先按**端口名有序**
//    递归其输入生产者，再后序登记该节点。端口名 input_00/input_01… 决定遍历序
//    （与源节点名无关）。
// 3) 命名：节点 = n<width 位序号>；节点输出 value = v_<节点名>（多输出端口追加
//    _<port>）；图输入按「首个消费者 canonical 序, 源名」排序后命名 input /
//    input_1…。IR.name 规范化为 "network"。
// 4) 顺序：nodes 按 DFS 后序重排；values = 图输入在前、节点输出按节点序在后。
// 5) rebuild_connectivity 重建 producer/consumers（消费者排序去重）。

#include "AI/neural_network/v3/frontend/frontend.h"

#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <utility>

namespace AI::neural_network::v3::frontend {

// ── WeightBundle ────────────────────────────────────────────────────────────
const NodeWeights* WeightBundle::find(const std::string& canonical_name) const noexcept {
    for (const auto& n : nodes) {
        if (n.node == canonical_name) return &n;
    }
    return nullptr;
}

std::size_t WeightBundle::tensor_count() const noexcept {
    std::size_t c = 0;
    for (const auto& n : nodes) {
        c += n.params.size() + n.running_mean.size() + n.running_var.size();
    }
    return c;
}

std::size_t WeightBundle::element_count() const noexcept {
    std::size_t c = 0;
    for (const auto& n : nodes) {
        for (const auto& t : n.params) c += t.values.size();
        for (const auto& t : n.running_mean) c += t.values.size();
        for (const auto& t : n.running_var) c += t.values.size();
    }
    return c;
}

namespace {

std::string zero_pad(std::size_t index, int width) {
    std::ostringstream oss;
    oss << index;
    std::string s = oss.str();
    if (static_cast<int>(s.size()) < width) {
        s = std::string(static_cast<std::size_t>(width) - s.size(), '0') + s;
    }
    return s;
}

}  // namespace

mylib::result<CanonicalMap> canonicalize_ir(Ir& ir) {
    if (ir.nodes.empty()) {
        return mylib::result<CanonicalMap>::failure(
            mylib::error_code::invalid_argument, "V3C1022 canonicalize: IR 无节点");
    }
    if (!ir.bridges.empty()) {
        return mylib::result<CanonicalMap>::failure(
            mylib::error_code::invalid_argument,
            "V3C1022 canonicalize: 前端不产出 bridge（IR.bridges 必须为空）");
    }

    // 1) 生产者索引（value → 节点名）。重复生产者 ⇒ 拒绝。
    std::map<std::string, std::string> producer_of;
    for (const auto& n : ir.nodes) {
        for (const auto& [port, v] : n.outputs) {
            (void)port;
            auto it = producer_of.find(v);
            if (it != producer_of.end()) {
                return mylib::result<CanonicalMap>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1022 canonicalize: value \"" + v + "\" 有多个生产者: " +
                        it->second + " / " + n.name);
            }
            producer_of.emplace(v, n.name);
        }
    }

    std::map<std::string, const Node*> by_name;
    for (const auto& n : ir.nodes) by_name[n.name] = &n;

    // 2) 结构化 DFS（outputs 声明序 + 端口名有序）
    std::map<std::string, int> state;  // 0 未访问 / 1 访问中 / 2 完成
    std::vector<std::string> order;
    std::string fail_reason;
    std::function<bool(const std::string&)> visit = [&](const std::string& name) -> bool {
        auto st = state.find(name);
        if (st != state.end()) {
            if (st->second == 1) {
                fail_reason = "V3C1022 canonicalize: 图含环（DFS 回到访问中节点 " + name + "）";
                return false;
            }
            return true;  // 已完成
        }
        auto nit = by_name.find(name);
        if (nit == by_name.end()) {
            fail_reason = "V3C1022 canonicalize: 引用了不存在的节点 " + name;
            return false;
        }
        state[name] = 1;
        const Node& n = *nit->second;
        for (const auto& [port, v] : n.inputs) {
            (void)port;
            auto pit = producer_of.find(v);
            if (pit == producer_of.end()) continue;  // 图输入 / 常量由 value.kind 判定
            if (!visit(pit->second)) return false;
        }
        state[name] = 2;
        order.push_back(name);
        return true;
    };

    for (const auto& out : ir.outputs) {
        auto pit = producer_of.find(out);
        if (pit == producer_of.end()) {
            return mylib::result<CanonicalMap>::failure(
                mylib::error_code::invalid_argument,
                "V3C1022 canonicalize: 图输出 \"" + out + "\" 没有生产节点");
        }
        if (!visit(pit->second)) {
            return mylib::result<CanonicalMap>::failure(
                mylib::error_code::invalid_argument, fail_reason);
        }
    }
    if (order.size() != ir.nodes.size()) {
        std::string leftover;
        for (const auto& n : ir.nodes) {
            if (state[n.name] != 2) leftover += (leftover.empty() ? "" : ", ") + n.name;
        }
        return mylib::result<CanonicalMap>::failure(
            mylib::error_code::invalid_argument,
            "V3C1022 canonicalize: 有 " + std::to_string(ir.nodes.size() - order.size()) +
                " 个节点从图输出不可达: " + leftover);
    }

    // 3) canonical 名
    const int width = std::max<int>(2, static_cast<int>(std::to_string(order.size() - 1).size()));
    std::map<std::string, std::string> node_new;
    for (std::size_t i = 0; i < order.size(); ++i) {
        node_new[order[i]] = "n" + zero_pad(i, width);
    }

    // 4) value 映射
    std::map<std::string, std::string> value_new;
    // 图输入：按（首个消费者 canonical 序, 源名）排序
    struct InputRec {
        std::string old_name;
        std::size_t first_use = 0;
    };
    std::vector<InputRec> inputs;
    std::set<std::string> produced_values;
    for (const auto& [v, _] : producer_of) produced_values.insert(v);
    for (const auto& v : ir.values) {
        if (v.kind != ValueKind::input) continue;
        if (produced_values.count(v.name)) {
            return mylib::result<CanonicalMap>::failure(
                mylib::error_code::invalid_argument,
                "V3C1022 canonicalize: 图输入 value \"" + v.name + "\" 同时是节点输出");
        }
        InputRec rec;
        rec.old_name = v.name;
        rec.first_use = order.size();
        for (std::size_t i = 0; i < order.size(); ++i) {
            const Node* n = by_name[order[i]];
            bool used = false;
            for (const auto& [port, iv] : n->inputs) {
                (void)port;
                if (iv == v.name) { used = true; break; }
            }
            if (used) { rec.first_use = i; break; }
        }
        inputs.push_back(std::move(rec));
    }
    std::sort(inputs.begin(), inputs.end(),
              [](const InputRec& a, const InputRec& b) {
                  if (a.first_use != b.first_use) return a.first_use < b.first_use;
                  return a.old_name < b.old_name;
              });
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        value_new[inputs[i].old_name] = (i == 0) ? std::string("input")
                                                 : ("input_" + std::to_string(i));
    }
    // 节点输出（同时记录 old → new 的 value 有序表，供重建 values 使用）
    std::vector<std::pair<std::string, std::string>> node_output_values;
    for (const auto& old_node : order) {
        const Node* n = by_name[old_node];
        const std::string& nn = node_new[old_node];
        if (n->outputs.size() == 1) {
            const std::string& old_v = n->outputs.begin()->second;
            value_new[old_v] = "v_" + nn;
            node_output_values.emplace_back(old_v, "v_" + nn);
        } else {
            for (const auto& [port, v] : n->outputs) {
                const std::string nv = "v_" + nn + "_" + port;
                value_new[v] = nv;
                node_output_values.emplace_back(v, nv);
            }
        }
    }
    // 其余 value（常量等）不支持：前端只产出图输入 + 节点输出
    for (const auto& v : ir.values) {
        if (value_new.count(v.name)) continue;
        return mylib::result<CanonicalMap>::failure(
            mylib::error_code::invalid_argument,
            "V3C1022 canonicalize: value \"" + v.name +
                "\" 既不是图输入也不由节点产出（前端不支持游离 value）");
    }

    // 5) 重命名节点端口（同时按 DFS 序重建 nodes 向量）
    CanonicalMap cm;
    cm.source_ir_name = ir.name;
    std::vector<Node> renamed_nodes;
    renamed_nodes.reserve(order.size());
    for (const auto& old_node : order) {
        const Node* n = by_name[old_node];
        Node renamed = *n;
        renamed.name = node_new[old_node];
        for (auto& [port, v] : renamed.inputs) {
            auto it = value_new.find(v);
            if (it == value_new.end()) {
                return mylib::result<CanonicalMap>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1022 canonicalize: 节点 " + old_node + " 端口 " + port +
                        " 引用未知 value " + v);
            }
            v = it->second;
        }
        for (auto& [port, v] : renamed.outputs) {
            auto it = value_new.find(v);
            if (it == value_new.end()) {
                return mylib::result<CanonicalMap>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1022 canonicalize: 节点 " + old_node + " 输出端口 " + port +
                        " 引用未知 value " + v);
            }
            v = it->second;
        }
        cm.node[renamed.name] = old_node;
        cm.source_node[old_node] = renamed.name;
        renamed_nodes.push_back(std::move(renamed));
    }
    ir.nodes = std::move(renamed_nodes);

    std::map<std::string, const Value*> old_values;
    for (const auto& v : ir.values) old_values[v.name] = &v;
    std::vector<Value> values_new;
    values_new.reserve(ir.values.size());
    for (const auto& rec : inputs) {
        Value nv = *old_values[rec.old_name];
        nv.name = value_new[rec.old_name];
        nv.producer.clear();
        nv.consumers.clear();
        // 注意：先取 canonical 名再 move —— move 之后的 nv.name 为空串，会让
        // cm.value（canonical → 源名）的键退化成 ""（T5 修复轮 P1 修正）。
        const std::string canonical_name = nv.name;
        values_new.push_back(std::move(nv));
        cm.value[canonical_name] = rec.old_name;
    }
    for (const auto& [old_v, new_v] : node_output_values) {
        auto it = old_values.find(old_v);
        if (it == old_values.end()) {
            return mylib::result<CanonicalMap>::failure(
                mylib::error_code::invalid_argument,
                "V3C1022 canonicalize: 节点输出 value \"" + old_v + "\" 不在 IR.values");
        }
        Value nv = *it->second;
        nv.name = new_v;
        nv.producer.clear();
        nv.consumers.clear();
        values_new.push_back(std::move(nv));
        cm.value[new_v] = old_v;
    }
    ir.values = std::move(values_new);

    // 7) outputs 与 IR 名
    std::vector<std::string> outputs_new;
    outputs_new.reserve(ir.outputs.size());
    for (const auto& o : ir.outputs) {
        auto it = value_new.find(o);
        if (it == value_new.end()) {
            return mylib::result<CanonicalMap>::failure(
                mylib::error_code::invalid_argument,
                "V3C1022 canonicalize: 图输出 \"" + o + "\" 无 canonical 映射");
        }
        outputs_new.push_back(it->second);
    }
    ir.outputs = std::move(outputs_new);
    ir.name = "network";

    ir.rebuild_connectivity();
    return mylib::result<CanonicalMap>::success(std::move(cm));
}

}  // namespace AI::neural_network::v3::frontend
