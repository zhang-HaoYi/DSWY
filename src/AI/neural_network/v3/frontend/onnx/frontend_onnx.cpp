// frontend_onnx.cpp - ONNX 前端实现：标准 ONNX → v3 规则匹配器 → IR
//
// 流程（全程内存，不落盘中间 ONNX）：
//   1) parser::onnx::parse_from_file（自研 parser，只读）
//   2) **v3 结构匹配器**（frontend/onnx/matcher.cpp）：由注册表 onnx_expand 规则
//      （OnnxRuleDesc::matcher / ::expander）驱动，按 pattern 推导标准算子序列并逐项
//      比对；**不再调用 v1 ultralytics_recognizer**（T5 A 项闭环）
//   3) 注册表 onnx_expand 规则逐算子契约再核（缺规则 ⇒ V3C1022）
//   4) compile::lower_network_config（与 JSON 前端同一条 IR 搬运路径）
//   5) canonicalize_ir（节点名 n00…/value v_nXX，与 JSON 前端同 hash）
//   6) 匹配权重按 canonical 节点名装进 WeightBundle（按名字配对，不按下标）
//
// 多输出导入（T5 C 项）：graph.output.size() > 1 时匹配器逐输出发射数据流叶子，
// 前端保持 ONNX 声明序作为 IR.outputs 的依据；detect_head 多输出仍属确定性拒绝范围。
//
// 多输入导入（T5 修复轮 P1）：matcher 记录每个 graph.input 的真实名字/声明序与它的
// 源节点；这里把同一图输入的多个源节点绑定到同一个 IR 输入 value（去重）并按真实名字
// 命名（canonicalize 后再统一为 input / input_1…，两前端同 hash 口径）。
//
// 禁止事项（C1/C3）：不修改 v1 识别器；不调用 save_recognized_onnx / to_file；
// 不写任何文件；不翻 operator_fusion 布尔（IR 中不存在该字段，C11）。

#include "AI/neural_network/v3/frontend/onnx/frontend_onnx.h"

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/frontend/onnx/matcher.h"
#include "parser/onnx/onnx_parser.h"

namespace AI::neural_network::v3::frontend {

namespace {

SourceIOInfo io_info_of(const parser::onnx::value_info& vi) {
    SourceIOInfo info;
    info.name = vi.name;
    if (vi.type && vi.type->tensor) {
        for (const auto& d : vi.type->tensor->shape.dim) {
            info.dims.push_back(d.dim_value_set ? d.dim_value : -1);
        }
    }
    return info;
}

WeightTensor to_weight_tensor(const matched_tensor& t) {
    WeightTensor w;
    w.shape = t.shape;
    w.values = t.values;
    return w;
}

void fill_diagnostics(const matcher_report& rep, const parser::onnx::model& model,
                      FrontendDiagnostics* diag) {
    if (!diag) return;
    diag->detail = rep.detail;
    diag->source_nodes = rep.node_count;
    diag->consumed_nodes = rep.consumed_nodes;
    diag->unrecognized.clear();
    for (const auto& u : rep.unrecognized) {
        diag->unrecognized.push_back({u.name, u.op_type, u.reason});
    }
    diag->source_outputs.clear();
    if (model.graph) {
        for (const auto& o : model.graph->output) {
            diag->source_outputs.push_back(io_info_of(o));
        }
    }
    diag->source_inputs.clear();
    if (model.graph) {
        for (const auto& i : model.graph->input) {
            diag->source_inputs.push_back(io_info_of(i));
        }
    }
}

// 图输入绑定与去重（T5 修复轮 P1）——ONNX 语义不静默变化的关键一步：
// 1) lowering 为每个"无连接的源节点"建一个 IR 图输入 value（名字是 input / input__<源节点>）；
// 2) 本函数按 matcher 记录的源图边，把**同一图输入的多个源节点**绑定到同一个 value
//    （去重：一张图输入 ⇒ 恰好一个 IR 输入）；
// 3) 代表 value 改名为源图输入张量的**真实名字**，并按 graph.input 声明序排在 IR.values 前部。
// canonicalize 之后图输入名统一规范化为 input / input_1…（两前端同 IR hash 的口径，见
// frontend.h），真实名字与声明序保留在 FrontendDiagnostics::source_inputs 与
// CanonicalMap::value（canonical → 源名）里。
mylib::result<void> bind_graph_inputs(Ir& ir, const matched_network& net) {
    if (net.inputs.empty()) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error,
            "V3C1021 匹配结果缺少图输入清单（前端内部一致性失败）");
    }
    std::map<std::string, Node*> node_at;
    for (auto& n : ir.nodes) node_at[n.name] = &n;

    std::set<std::string> non_input_value_names;
    for (const auto& v : ir.values) {
        if (v.kind != ValueKind::input) non_input_value_names.insert(v.name);
    }

    std::set<std::string> seen;
    std::vector<std::string> order;   // 代表 value 名（graph.input 声明序）
    std::set<std::string> keep;
    for (const auto& gi : net.inputs) {
        if (gi.name.empty()) {
            return mylib::result<void>::failure(mylib::error_code::invalid_argument,
                                                "V3C1021 源图图输入缺少名字");
        }
        if (!seen.insert(gi.name).second) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "V3C1021 源图图输入重名: \"" + gi.name + "\"（无法映射到唯一 IR 输入）");
        }
        if (non_input_value_names.count(gi.name)) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "V3C1021 图输入名 \"" + gi.name + "\" 与 IR 内既有 value 重名");
        }
        std::string rep;
        for (const auto& consumer : gi.consumers) {
            auto nit = node_at.find(consumer);
            if (nit == node_at.end()) {
                return mylib::result<void>::failure(
                    mylib::error_code::internal_error,
                    "V3C1021 图输入 \"" + gi.name + "\" 的消费者算子 " + consumer +
                        " 不在 lowering 产物中");
            }
            Node& n = *nit->second;
            auto pit = n.inputs.find("input_00");
            if (pit == n.inputs.end() || pit->second.empty()) {
                return mylib::result<void>::failure(
                    mylib::error_code::internal_error,
                    "V3C1021 源节点 " + consumer + " 没有 input_00 绑定（图输入 \"" +
                        gi.name + "\"）");
            }
            if (rep.empty()) {
                rep = pit->second;
            }
            // 同一图输入的其余源节点共享同一个 IR 输入 value（去重）
            pit->second = rep;
        }
        if (rep.empty()) {
            return mylib::result<void>::failure(
                mylib::error_code::internal_error,
                "V3C1021 图输入 \"" + gi.name + "\" 没有消费者（匹配结果不一致）");
        }
        // 代表 value 改名为源图真实名字（声明序保留）；该 value 的引用（源节点 input_00）
        // 同步改名
        if (rep != gi.name) {
            Value* rv = nullptr;
            for (auto& v : ir.values) {
                if (v.name == rep) { rv = &v; break; }
            }
            if (!rv) {
                return mylib::result<void>::failure(
                    mylib::error_code::internal_error,
                    "V3C1021 图输入代表 value " + rep + " 不在 IR.values 中");
            }
            rv->name = gi.name;
            for (auto& n : ir.nodes) {
                for (auto& [port, val] : n.inputs) {
                    (void)port;
                    if (val == rep) val = gi.name;
                }
            }
        }
        keep.insert(gi.name);
        order.push_back(gi.name);
    }

    // 一致性：被节点引用的输入值必须都是代表值；未被引用的输入值 = 去重后多余的（丢弃）
    std::set<std::string> referenced;
    for (const auto& n : ir.nodes) {
        for (const auto& [port, v] : n.inputs) {
            (void)port;
            referenced.insert(v);
        }
    }
    for (const auto& v : ir.values) {
        if (v.kind != ValueKind::input) continue;
        if (referenced.count(v.name) && !keep.count(v.name)) {
            return mylib::result<void>::failure(
                mylib::error_code::internal_error,
                "V3C1021 图输入值 \"" + v.name + "\" 被节点引用但不是任何图输入的代表值");
        }
    }

    std::vector<Value> values_new;
    values_new.reserve(ir.values.size());
    for (const auto& name : order) {
        bool found = false;
        for (const auto& v : ir.values) {
            if (v.kind == ValueKind::input && v.name == name) {
                values_new.push_back(v);
                found = true;
                break;
            }
        }
        if (!found) {
            return mylib::result<void>::failure(
                mylib::error_code::internal_error,
                "V3C1021 图输入 \"" + name + "\" 没有对应的 IR value");
        }
    }
    std::set<std::string> value_names;
    for (const auto& v : values_new) value_names.insert(v.name);
    for (const auto& v : ir.values) {
        if (v.kind == ValueKind::input) continue;
        values_new.push_back(v);
        if (!value_names.insert(v.name).second) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "V3C1021 IR value 重名: \"" + v.name + "\"（图输入名与节点输出冲突）");
        }
    }
    ir.values = std::move(values_new);
    return mylib::result<void>::success();
}

// 注册表规则闸门：匹配器产出的每个内部算子都必须有 onnx_expand 规则。
mylib::result<void> check_expand_rules(const AI::neural_network::NetworkConfig& cfg,
                                       const registry::Registry& rules) {
    for (const auto& oc : cfg.operators) {
        if (oc.name.empty()) continue;
        if (!rules.find_onnx_rule(oc.type)) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "V3C1022 注册表缺 onnx_expand 规则：匹配器产出的内部算子 \"" + oc.type +
                    "\"（节点 " + oc.name +
                    "）未登记；请先调用 registry::ensure_builtin_onnx_rules");
        }
    }
    return mylib::result<void>::success();
}

}  // namespace

mylib::result<FrontendResult> lower_onnx_model(const parser::onnx::model& model,
                                               const registry::Registry* rules,
                                               FrontendDiagnostics* diag) {
    if (!rules) {
        return mylib::result<FrontendResult>::failure(
            mylib::error_code::invalid_argument,
            "V3C1022 ONNX→IR 需要已登记 onnx_expand 规则的注册表（rules 不得为空）");
    }

    // 1) v3 结构匹配（规则驱动；不调用 v1 识别器）
    matcher_report rep;
    auto rec = match_onnx_model(model, *rules, &rep);
    fill_diagnostics(rep, model, diag);
    if (!rec.ok()) {
        return mylib::result<FrontendResult>::failure(
            rec.error(), "V3C1021 ONNX→IR 识别失败 [" +
                             std::string(matcher_status_name(rep.status)) + "]: " +
                             rep.detail + "（未识别节点 " +
                             std::to_string(rep.unrecognized.size()) + " 个）");
    }
    const matched_network& net = rec.value();

    // 2) 规则契约闸门（双层：匹配器内部按 pattern 校验 + 此处逐算子存在性）
    auto rule_chk = check_expand_rules(net.config, *rules);
    if (!rule_chk.ok()) {
        return mylib::result<FrontendResult>::failure(rule_chk.error(),
                                                      rule_chk.message());
    }

    // 3) NetworkConfig → IR（与 JSON 前端同一搬运路径）
    auto ir_r = compile::lower_network_config(net.config);
    if (!ir_r.ok()) {
        if (diag) diag->detail = ir_r.message();
        return mylib::result<FrontendResult>::failure(
            ir_r.error(), "V3C1021 ONNX 识别结果搬运到 IR 失败: " + ir_r.message());
    }
    FrontendResult out;
    out.ir = std::move(ir_r).value();

    // 3.1) 图输入绑定与去重（P1）：真实名字 + 声明顺序 + 同一图输入只留一个 IR 输入
    auto bind_r = bind_graph_inputs(out.ir, net);
    if (!bind_r.ok()) {
        if (diag) diag->detail = bind_r.message();
        return mylib::result<FrontendResult>::failure(bind_r.error(), bind_r.message());
    }

    // 3.5) 多输出形态：保持 ONNX graph.output 的声明序（T5 C 项）。
    //       lowering 按规范化 Kahn 收叶节点，多输出时顺序可能与源图不同；这里用匹配器
    //       记录的「源输出张量 → 内部算子名」还原源序，供 canonicalize 的 DFS 序稳定。
    if (net.source_outputs.size() > 1) {
        std::vector<std::string> ordered;
        for (const auto& [src_name, op_name] : net.source_outputs) {
            (void)src_name;
            const Node* n = out.ir.find_node(op_name);
            if (!n || n->outputs.empty()) {
                return mylib::result<FrontendResult>::failure(
                    mylib::error_code::internal_error,
                    "V3C1022 多输出映射失败：内部算子 " + op_name + " 不在 IR 中");
            }
            ordered.push_back(n->outputs.begin()->second);
        }
        if (ordered.size() != out.ir.outputs.size()) {
            return mylib::result<FrontendResult>::failure(
                mylib::error_code::invalid_argument,
                "V3C1022 多输出声明数不一致：源图 " +
                    std::to_string(ordered.size()) + " vs IR " +
                    std::to_string(out.ir.outputs.size()));
        }
        out.ir.outputs = std::move(ordered);
    }

    // 4) 命名/顺序规范化
    auto cm = canonicalize_ir(out.ir);
    if (!cm.ok()) {
        if (diag) diag->detail = cm.message();
        return mylib::result<FrontendResult>::failure(cm.error(), cm.message());
    }
    out.naming = std::move(cm).value();

    // 5) 权重按 canonical 节点名装载（按名字配对，不依赖发射序）
    std::map<std::string, const matched_operator*> by_source;
    for (const auto& ro : net.operators) by_source[ro.name] = &ro;
    for (const auto& n : out.ir.nodes) {
        auto src_it = out.naming.node.find(n.name);
        if (src_it == out.naming.node.end()) {
            return mylib::result<FrontendResult>::failure(
                mylib::error_code::internal_error,
                "V3C1022 前端内部错误：canonical 节点 " + n.name + " 无源名映射");
        }
        auto op_it = by_source.find(src_it->second);
        if (op_it == by_source.end()) {
            return mylib::result<FrontendResult>::failure(
                mylib::error_code::invalid_argument,
                "V3C1022 识别权重缺同名内部算子: " + src_it->second + "（canonical " +
                    n.name + "）");
        }
        const matched_operator& ro = *op_it->second;
        NodeWeights nw;
        nw.node = n.name;
        for (const auto& t : ro.params) nw.params.push_back(to_weight_tensor(t));
        for (const auto& t : ro.running_mean) nw.running_mean.push_back(to_weight_tensor(t));
        for (const auto& t : ro.running_var) nw.running_var.push_back(to_weight_tensor(t));
        out.weights.nodes.push_back(std::move(nw));
    }
    std::sort(out.weights.nodes.begin(), out.weights.nodes.end(),
              [](const NodeWeights& a, const NodeWeights& b) { return a.node < b.node; });
    if (out.weights.nodes.size() != out.ir.nodes.size()) {
        return mylib::result<FrontendResult>::failure(
            mylib::error_code::internal_error,
            "V3C1022 权重节点数 " + std::to_string(out.weights.nodes.size()) +
                " 与 IR 节点数 " + std::to_string(out.ir.nodes.size()) + " 不等");
    }

    if (diag) diag->detail.clear();
    return mylib::result<FrontendResult>::success(std::move(out));
}

mylib::result<FrontendResult> lower_onnx_file(const std::filesystem::path& path,
                                              const registry::Registry* rules,
                                              FrontendDiagnostics* diag) {
    // 自研 ONNX parser 的 parse_from_file 接受 **UTF-8** 窄路径（内部再转宽字符），
    // 与 v1 CheckpointIO 的 ANSI 口径不同 ⇒ 这里必须传 u8string，否则中文路径下
    // 会被 parser 判成「不是合法 UTF-8」。文件名同时用于错误消息（可读）。
    const std::u8string u8 = path.u8string();
    const std::string utf8_path(reinterpret_cast<const char*>(u8.data()), u8.size());
    auto parsed = parser::onnx::parse_from_file(utf8_path);
    if (!parsed.ok()) {
        if (diag) diag->detail = parsed.error_string();
        return mylib::result<FrontendResult>::failure(
            mylib::error_code::parse_error,
            "V3C1020 ONNX 文件解析失败: " + utf8_path + "（" + parsed.error_string() +
                "）");
    }
    return lower_onnx_model(parsed.value(), rules, diag);
}

}  // namespace AI::neural_network::v3::frontend
