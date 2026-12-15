// compile.cpp - IR → ExecPlan 编译管线（8 段 pass 链 + keyed factory + 校验）
//
// pass 顺序（compile.h 同款，全部确定性、整数运算优先）：
//   前置：参数有限性扫描（恒查）+ validate(ir, reg)（可关，C5）
//   P1 常量折叠   —— 参数可判定、与权重无关：恒等 BN 消除（eps 显式 0 才位级恒等）/ DFL anchor 参数内联
//   P2 权重重排   —— 按 CompileOptions::weight_axis_perm 把「声明布局」写进
//                    plan.nodes[i].weight_axis_perm（实际字节置换在 bind_weights）
//   P3 规则化融合 —— 快照枚举 FusionRule + find_fusion（决策 18），零硬编码
//   P4 显式 bridge —— 只物化 IR.bridges；本文件不存在任何「插适配器」分支（C8）
//   P5 位图派生   —— derive_bitmap（整数成本 + 预算 → blocks/version，C10）
//   P6 调度计划   —— bitmap → schedule（每节点宽度/块数，运行期零启发式）
//   P7 内存计划   —— 生命周期 → 槽/别名/峰值（全整数）
//   P8 train|infer 变体字段（C11；infer 计划在实例化后统一置推理态 eval）
//   收尾：规范化 Kahn 节点序 → keyed factory 实例化（零 dynamic_cast，决策 19）
//         → 后置结构校验 → plan_hash / 缓存键（C12）
//
// 错误码（确定性，前缀 V3C<code>）：
//   1001 IR 校验失败        1002 拓扑环 / 1003 创建算子失败 / 1004 setup 失败
//   1005 桥未注册           1006 输出端口数 != 1 / 1007 节点无输入端口
//   1008 无节点/outputs 未知/过滤后为空  1009 后置拓扑校验失败 / 1010 算子数与节点数不等
//   1011 参数非有限或 IR 序列化失败 / 1012 unit 名与 value 名冲突
//   1014 融合 validate 拒绝 / 1015 weight_transform 失败
//   1016 权重轴置换非法      1017 位图版本自校验失败  1018 BN running 统计注入失败
//   T3 前端码位（沿用 V3C 前缀；由 v3/frontend 使用，见 compile.h 同表）：
//   1019 JSON 前端解析/搬运失败  1020 ONNX 文件解析失败
//   1021 ONNX 识别失败（不支持形态/未识别节点）  1022 前端 IR 规范化失败/缺 onnx_expand 规则
//   1023 任务配置 JSON 解析/应用失败（frontend/json/task_config.cpp）
//   1024 shared_state 契约缺失（算子声明 true 但无 shared_state_contract）
//   1025 activation 参数契约非法（type 未知 / negative_slope 只配 leaky_relu）
//
// 红线：不引用 v1 图构建器 / 算子内调度器（C4/C5）；执行语义全部来自 ExecPlan。

#include "AI/neural_network/v3/compile/compile.h"

// v1 算子注册表必须先于其它 v1 头（命名空间解析顺序，同 v1 图构建实现的注释）
#include "AI/neural_network/registry/operator_registry.h"

#include "AI/neural_network/operators/activation_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/conv_bn_silu_operator.h"
#include "AI/neural_network/operators/dense_operator.h"
#include "AI/neural_network/operators/detect_head_operator.h"
#include "AI/neural_network/operators/pose_head_operator.h"
#include "AI/neural_network/operators/sppf_operator.h"

#include "AI/neural_network/v3/ir/serialize.h"
#include "AI/neural_network/v3/ir/validate.h"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <functional>
#include <set>
#include <sstream>
#include <thread>

namespace AI::neural_network::v3::compile {

namespace {

using json = nlohmann::json;

// ── 参数工具 ────────────────────────────────────────────────────────────────
bool param_finite(const ParamValue& v) {
    if (const auto* d = std::get_if<double>(&v)) return std::isfinite(*d);
    if (const auto* vd = std::get_if<std::vector<double>>(&v)) {
        for (double x : *vd) {
            if (!std::isfinite(x)) return false;
        }
    }
    return true;
}

std::any param_to_any(const ParamValue& v) {
    if (const auto* b = std::get_if<bool>(&v)) return *b;
    if (const auto* i = std::get_if<std::int64_t>(&v)) return static_cast<int>(*i);
    if (const auto* d = std::get_if<double>(&v)) return *d;
    if (const auto* s = std::get_if<std::string>(&v)) return *s;
    if (const auto* vi = std::get_if<std::vector<std::int64_t>>(&v)) {
        std::vector<int> out;
        out.reserve(vi->size());
        for (std::int64_t x : *vi) out.push_back(static_cast<int>(x));
        return out;
    }
    if (const auto* vd = std::get_if<std::vector<double>>(&v)) return *vd;
    return std::any{};  // 不可达（ParamValue 全集已覆盖）
}

// ── P1 常量折叠 ─────────────────────────────────────────────────────────────
const std::vector<double>* as_f64_list(const Params& p, const char* key) {
    auto it = p.find(key);
    if (it == p.end()) return nullptr;
    return std::get_if<std::vector<double>>(&it->second);
}

// 恒等 BN 的位级口径：gamma==1、beta==0、running_mean==0、running_var==1（同长非空），
// 且 eps 必须**显式为 0**——推理式 out = gamma*(x-mean)/sqrt(var+eps)+beta，
// eps 缺省 1e-5 时「参数恒等」仍把 x 缩放成 x/sqrt(1+1e-5) ≈ 0.999995x，与未折叠的
// V1 非位级（C2）；只有 eps=0 才满足 x/sqrt(1+0)=x 位级精确。依据见
// src/AI/neural_network/operators/batch_norm_operator.cpp:113-115 注释：
// 「转置恒等 BN 场景（γ=1,β=0,mean=0,var=1）设 eps=0 使 x/sqrt(1+0)=x 位级精确」。
// eps 负值由 BatchNormOperator::setup 自行拒绝（batch_norm_operator.cpp:116-120），此处不判。
bool bn_eps_is_zero(const Params& p) {
    auto it = p.find("eps");
    if (it == p.end()) return false;  // 缺省 = 算子 1e-5 ⇒ 非位级恒等
    if (const auto* d = std::get_if<double>(&it->second)) return *d == 0.0;
    if (const auto* i = std::get_if<std::int64_t>(&it->second)) return *i == 0;
    return false;  // 其它类型无法判定为 0 ⇒ 保守不折叠
}

bool is_identity_bn(const Node& n) {
    if (n.op_key != "batch_norm") return false;
    if (!bn_eps_is_zero(n.params)) return false;  // eps 缺省/正值 ⇒ 非恒等
    const std::vector<double>* g = as_f64_list(n.params, "gamma");
    const std::vector<double>* b = as_f64_list(n.params, "beta");
    const std::vector<double>* m = as_f64_list(n.params, "running_mean");
    const std::vector<double>* v = as_f64_list(n.params, "running_var");
    if (!g || !b || !m || !v) return false;
    const size_t s = g->size();
    if (s == 0 || b->size() != s || m->size() != s || v->size() != s) return false;
    for (size_t i = 0; i < s; ++i) {
        if ((*g)[i] != 1.0 || (*b)[i] != 0.0 || (*m)[i] != 0.0 || (*v)[i] != 1.0) {
            return false;
        }
    }
    return true;
}

void erase_value(Ir& w, const std::string& name) {
    w.values.erase(std::remove_if(w.values.begin(), w.values.end(),
                                  [&](const Value& v) { return v.name == name; }),
                   w.values.end());
}

// 端口重编号：删除端口后把剩余输入端口按相对序压回 input_00..（执行取入序不变）
void renumber_inputs(Node& n) {
    std::vector<std::string> vals;
    vals.reserve(n.inputs.size());
    for (const auto& [p, v] : n.inputs) {
        (void)p;
        vals.push_back(v);
    }
    n.inputs.clear();
    for (size_t i = 0; i < vals.size(); ++i) {
        std::ostringstream oss;
        oss << "input_" << (i < 10 ? "0" : "") << i;
        n.inputs[oss.str()] = vals[i];
    }
}

void pass_constant_fold(Ir& w) {
    size_t i = 0;
    while (i < w.nodes.size()) {
        Node& n = w.nodes[i];

        // 恒等 BN 消除：单入单出，重连后删除
        if (is_identity_bn(n) && n.inputs.size() == 1 && n.outputs.size() == 1) {
            const std::string in = n.inputs.begin()->second;
            const std::string out = n.outputs.begin()->second;
            if (in != out) {
                for (auto& m : w.nodes) {
                    for (auto& [p, v] : m.inputs) {
                        (void)p;
                        if (v == out) v = in;
                    }
                }
                for (auto& o : w.outputs) {
                    if (o == out) o = in;
                }
                erase_value(w, out);
                w.nodes.erase(w.nodes.begin() + static_cast<std::ptrdiff_t>(i));
                continue;  // 不推进，复查同位
            }
        }

        // DFL anchor 参数内联：常量节点 payload（"values"）并入唯一消费者 params
        if (n.op_key == "dfl_anchor" && n.inputs.empty() &&
            n.outputs.size() == 1 && n.params.count("values")) {
            const std::string out = n.outputs.begin()->second;
            Node* consumer = nullptr;
            std::string port;
            int use_count = 0;
            for (auto& m : w.nodes) {
                if (m.name == n.name) continue;
                for (auto& [p, v] : m.inputs) {
                    if (v == out) {
                        ++use_count;
                        consumer = &m;
                        port = p;
                    }
                }
            }
            if (use_count == 1 && consumer != nullptr) {
                consumer->params["dfl_anchor"] = n.params.at("values");
                consumer->inputs.erase(port);
                renumber_inputs(*consumer);
                erase_value(w, out);
                w.nodes.erase(w.nodes.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }
        }
        ++i;
    }
    w.rebuild_connectivity();
}

// ── P3 规则化融合（快照枚举，决策 18） ──────────────────────────────────────
mylib::result<void> pass_fusion(Ir& w, const registry::Registry& reg,
                                std::vector<PlanFusion>& out) {
    std::vector<std::string> rule_names;
    try {
        const json root = json::parse(reg.snapshot());
        if (root.contains("fusion_rules") && root["fusion_rules"].is_array()) {
            for (const auto& e : root["fusion_rules"]) {
                if (e.contains("name")) rule_names.push_back(e.at("name").get<std::string>());
            }
        }
    } catch (const std::exception&) {
        return mylib::result<void>::success();  // 快照不可解析 = 无规则可枚举
    }
    std::sort(rule_names.begin(), rule_names.end());

    for (const auto& rn : rule_names) {
        const registry::FusionRule* rule = reg.find_fusion(rn);
        if (!rule || rule->pattern.size() < 2 || rule->replacement.empty()) continue;

        bool changed = true;
        while (changed) {
            changed = false;
            for (size_t i = 0; i < w.nodes.size() && !changed; ++i) {
                // 沿 pattern 走链：前段后继唯一、后段前驱唯一（v1 判定的推广）
                std::vector<size_t> chain;
                chain.push_back(i);
                bool ok = true;
                for (size_t p = 1; p < rule->pattern.size() && ok; ++p) {
                    const Node& cur = w.nodes[chain.back()];
                    if (cur.outputs.size() != 1) { ok = false; break; }
                    const std::string cur_out = cur.outputs.begin()->second;
                    std::vector<size_t> cons;
                    for (size_t j = 0; j < w.nodes.size(); ++j) {
                        if (j == chain.back()) continue;
                        for (const auto& [pp, vv] : w.nodes[j].inputs) {
                            (void)pp;
                            if (vv == cur_out) { cons.push_back(j); break; }
                        }
                    }
                    if (cons.size() != 1) { ok = false; break; }
                    const size_t next = cons[0];
                    if (w.nodes[next].op_key != rule->pattern[p]) { ok = false; break; }
                    std::set<std::string> preds;
                    for (const auto& [pp, vv] : w.nodes[next].inputs) {
                        (void)pp;
                        const Value* v = w.find_value(vv);
                        if (v && !v->producer.empty()) preds.insert(v->producer);
                    }
                    if (preds.size() != 1 || !preds.count(cur.name)) { ok = false; break; }
                    chain.push_back(next);
                }
                if (!ok) continue;

                std::vector<Params> pps;
                for (size_t k : chain) pps.push_back(w.nodes[k].params);

                if (rule->validate) {
                    auto vr = rule->validate(pps);
                    if (!vr.ok()) {
                        return mylib::result<void>::failure(
                            vr.error(), "V3C1014 融合规则 " + rn +
                                            " 校验拒绝: " + vr.message());
                    }
                }
                Params new_params;
                if (rule->weight_transform) {
                    auto tr = rule->weight_transform(pps);
                    if (!tr.ok()) {
                        return mylib::result<void>::failure(
                            tr.error(), "V3C1015 融合规则 " + rn +
                                            " weight_transform 失败: " + tr.message());
                    }
                    new_params = std::move(tr).value();
                } else {
                    new_params = w.nodes[chain.front()].params;  // v1 口径：链首结构参数
                }

                Node fused;
                fused.name = w.nodes[chain.back()].name;  // 末端名保留（v1 语义）
                fused.op_key = rule->replacement;
                fused.version = w.nodes[chain.back()].version;
                fused.inputs = w.nodes[chain.front()].inputs;
                fused.outputs = w.nodes[chain.back()].outputs;
                fused.params = std::move(new_params);

                std::set<std::string> drop_nodes;
                for (size_t k = 0; k + 1 < chain.size(); ++k) {
                    drop_nodes.insert(w.nodes[chain[k]].name);
                }
                // 被移除链段的中间输出 value 一并删除（其唯一消费者已随链消失）
                std::set<std::string> drop_values;
                for (size_t k = 0; k + 1 < chain.size(); ++k) {
                    for (const auto& [pp, vv] : w.nodes[chain[k]].outputs) {
                        (void)pp;
                        drop_values.insert(vv);
                    }
                }

                // T9 前置 D：融合溯源（源节点名 + 各自 IR 结构参数）。载权时
                // bind_frontend_weights 据此 + 注册表 FusionRule::weight_fold 把
                // 多源权重包折叠成融合节点的一组权重（合成公式不在编译器里）。
                PlanFusion pf;
                pf.node = fused.name;
                pf.rule = rn;
                for (size_t k : chain) {
                    pf.sources.push_back(w.nodes[k].name);
                    pf.source_params.push_back(w.nodes[k].params);
                }
                out.push_back(std::move(pf));

                w.nodes[chain.back()] = fused;
                w.nodes.erase(std::remove_if(w.nodes.begin(), w.nodes.end(),
                                             [&](const Node& n) {
                                                 return drop_nodes.count(n.name) > 0;
                                             }),
                              w.nodes.end());
                for (const auto& dv : drop_values) erase_value(w, dv);

                changed = true;
            }
        }
    }
    w.rebuild_connectivity();
    return mylib::result<void>::success();
}

// ── P4 显式 bridge 物化（零合成） ───────────────────────────────────────────
mylib::result<void> materialize_bridges(const Ir& w,
                                        const registry::Registry& reg,
                                        std::vector<PlanBridge>& out) {
    for (const auto& b : w.bridges) {
        if (!reg.find_bridge(b.bridge_key)) {
            return mylib::result<void>::failure(
                mylib::error_code::not_found,
                "V3C1005 桥 " + b.name + " 使用未注册 bridge key: " + b.bridge_key);
        }
        PlanBridge pb;
        pb.name = b.name;
        pb.bridge_key = b.bridge_key;
        pb.input = b.input;
        pb.output = b.output;
        pb.params = b.params;
        out.push_back(std::move(pb));
    }
    std::sort(out.begin(), out.end(),
              [](const PlanBridge& a, const PlanBridge& b) { return a.name < b.name; });
    if (out.size() != w.bridges.size()) {  // 防御：本 pass 只物化不合成
        return mylib::result<void>::failure(
            mylib::error_code::internal_error, "V3C1005 bridge 物化数量不一致");
    }
    return mylib::result<void>::success();
}

// ── 规范化 Kahn（节点 + 桥为执行单元；就绪集取字典序最小） ──────────────────
mylib::result<std::vector<std::string>> plan_topo(const Ir& w) {
    std::map<std::string, std::string> producer_of;  // value → 生产 unit
    for (const auto& v : w.values) producer_of[v.name] = v.producer;

    std::set<std::string> units;
    for (const auto& n : w.nodes) units.insert(n.name);
    for (const auto& b : w.bridges) {
        if (units.count(b.name)) {
            return mylib::result<std::vector<std::string>>::failure(
                mylib::error_code::invalid_argument,
                "V3C1012 unit 名冲突（节点与桥同名）: " + b.name);
        }
        units.insert(b.name);
    }

    std::map<std::string, std::set<std::string>> deps, succ;
    auto add_dep = [&](const std::string& unit, const std::string& value) {
        auto it = producer_of.find(value);
        if (it == producer_of.end() || it->second.empty()) return;
        if (!units.count(it->second) || it->second == unit) return;
        deps[unit].insert(it->second);
        succ[it->second].insert(unit);
    };
    for (const auto& n : w.nodes) {
        for (const auto& [p, v] : n.inputs) {
            (void)p;
            add_dep(n.name, v);
        }
    }
    for (const auto& b : w.bridges) add_dep(b.name, b.input);

    std::set<std::string> ready;
    for (const auto& u : units) {
        if (deps[u].empty()) ready.insert(u);
    }
    std::vector<std::string> order;
    order.reserve(units.size());
    while (!ready.empty()) {
        std::string cur = *ready.begin();
        ready.erase(ready.begin());
        order.push_back(cur);
        for (const auto& s : succ[cur]) {
            deps[s].erase(cur);
            if (deps[s].empty()) ready.insert(s);
        }
    }
    if (order.size() != units.size()) {
        std::string leftover;
        for (const auto& u : units) {
            if (std::find(order.begin(), order.end(), u) == order.end()) {
                leftover += (leftover.empty() ? "" : ", ") + u;
            }
        }
        return mylib::result<std::vector<std::string>>::failure(
            mylib::error_code::invalid_argument,
            "V3C1002 图含环，未排出的单元: " + leftover);
    }
    return mylib::result<std::vector<std::string>>::success(std::move(order));
}

// ── P7 内存计划 ─────────────────────────────────────────────────────────────
std::int64_t dtype_bytes(DType d) {
    switch (d) {
        case DType::f32: return 4;
        case DType::f16: return 2;
        case DType::i32: return 4;
        case DType::i64: return 8;
        case DType::u8: return 1;
        case DType::boolean: return 1;
    }
    return 4;
}

// 已知尺寸 = 全维 >= 0；未知（符号维/空形状）= -1 ⇒ dynamic 槽
std::int64_t value_bytes(const Value& v) {
    if (v.shape.empty()) return -1;
    std::int64_t elems = 1;
    for (auto d : v.shape) {
        if (d < 0) return -1;
        elems *= d;
    }
    return elems * dtype_bytes(v.dtype);
}

MemoryPlan plan_memory(const std::vector<PlanNode>& nodes,
                       const std::vector<Value>& values) {
    MemoryPlan mp;
    const int n = static_cast<int>(nodes.size());
    std::map<std::string, int> step_of;
    for (int i = 0; i < n; ++i) step_of[nodes[i].name] = i;

    struct Rec {
        MemorySlot s;
    };
    std::vector<Rec> recs;
    std::vector<std::pair<int, std::string>> order;  // (first_step, name)

    for (const auto& v : values) {
        // 定义步：图输入 = -1；计划内生产者 = 节点步；桥生产（不进 nodes）= 首个消费者步
        int first = -1;
        bool def_in_plan = false;
        bool has_producer = !v.producer.empty();
        if (has_producer) {
            auto it = step_of.find(v.producer);
            if (it != step_of.end()) {
                first = it->second;
                def_in_plan = true;
            }
        }
        int last = first;
        int min_consumer = -1;
        for (const auto& c : v.consumers) {
            auto it = step_of.find(c);
            if (it == step_of.end()) continue;
            if (min_consumer < 0 || it->second < min_consumer) {
                min_consumer = it->second;
            }
            if (it->second > last) last = it->second;
        }
        if (!def_in_plan && has_producer) first = min_consumer;  // 桥生产
        if (first < 0) first = -1;                              // 图输入保持 -1
        if (v.consumers.empty()) last = n > 0 ? n - 1 : 0;      // 输出值存活到末步
        if (last < first) last = first;
        MemorySlot s;
        s.value = v.name;
        s.size_bytes = value_bytes(v);
        s.dynamic = s.size_bytes < 0;
        if (s.dynamic) s.size_bytes = 0;
        s.first_step = first;
        s.last_step = last;
        recs.push_back({s});
        order.emplace_back(first, v.name);
    }
    // 分配顺序：定义步升序、同步按 value 名升序（确定性）
    std::sort(order.begin(), order.end());

    struct SlotState {
        int id = -1;
        std::int64_t size = 0;
        int occupied_until = -2;  // 上一占用者 last_step
        std::vector<std::string> occupants;
    };
    std::vector<SlotState> slots;
    std::map<std::string, MemorySlot*> by_value;
    for (auto& r : recs) by_value[r.s.value] = &r.s;

    for (const auto& [first, name] : order) {
        MemorySlot& s = *by_value[name];
        if (s.dynamic) {
            SlotState st;
            st.id = static_cast<int>(slots.size());
            st.size = 0;
            st.occupied_until = s.last_step;
            st.occupants.push_back(name);
            s.slot = st.id;
            slots.push_back(st);
            continue;
        }
        int chosen = -1;
        for (const auto& st : slots) {
            if (st.size == s.size_bytes && st.occupied_until < first) {
                chosen = st.id;
                break;  // 最低槽号优先
            }
        }
        if (chosen >= 0) {
            SlotState& st = slots[static_cast<size_t>(chosen)];
            s.slot = chosen;
            st.occupied_until = s.last_step;
            st.occupants.push_back(name);
            mp.aliases.emplace_back(name, chosen);
        } else {
            SlotState st;
            st.id = static_cast<int>(slots.size());
            st.size = s.size_bytes;
            st.occupied_until = s.last_step;
            st.occupants.push_back(name);
            s.slot = st.id;
            slots.push_back(st);
        }
    }

    // 峰值：逐步累加已知尺寸存活值
    std::int64_t peak = 0;
    for (int step = -1; step < n; ++step) {
        std::int64_t live = 0;
        for (const auto& r : recs) {
            const MemorySlot& s = r.s;
            if (s.dynamic) continue;
            if (s.first_step <= step && step <= s.last_step) live += s.size_bytes;
        }
        if (live > peak) peak = live;
    }
    mp.peak_bytes = peak;
    std::int64_t arena = 0;
    for (const auto& st : slots) arena += st.size;
    mp.arena_bytes = arena;

    // slots 输出按 value 名升序（规范化）
    for (auto& r : recs) mp.slots.push_back(r.s);
    std::sort(mp.slots.begin(), mp.slots.end(),
              [](const MemorySlot& a, const MemorySlot& b) {
                  return a.value < b.value;
              });
    std::sort(mp.aliases.begin(), mp.aliases.end());
    return mp;
}

// ── keyed factory（决策 19：lambda 内静态类型直调 setup，零 dynamic_cast） ──
using SetupEntry = std::function<mylib::result<void>(OperatorBase&, const OperatorConfig&)>;
mylib::result<std::shared_ptr<OperatorBase>> create_activation_op(const OperatorConfig& cfg);  // M1：定义在文件末尾

const std::map<std::string, SetupEntry>& setup_table() {
    static const std::map<std::string, SetupEntry> table = {
        {"conv2d", [](OperatorBase& o, const OperatorConfig& c) -> mylib::result<void> {
            return static_cast<operators::Conv2dOperator&>(o).setup(c);
        }},
        {"batch_norm", [](OperatorBase& o, const OperatorConfig& c) -> mylib::result<void> {
            return static_cast<operators::BatchNormOperator&>(o).setup(c);
        }},
        {"dense", [](OperatorBase& o, const OperatorConfig& c) -> mylib::result<void> {
            return static_cast<operators::DenseOperator&>(o).setup(c);
        }},
        {"c2f", [](OperatorBase& o, const OperatorConfig& c) -> mylib::result<void> {
            return static_cast<operators::C2fOperator&>(o).setup(c);
        }},
        {"sppf", [](OperatorBase& o, const OperatorConfig& c) -> mylib::result<void> {
            return static_cast<operators::SPPFOperator&>(o).setup(c);
        }},
        {"detect_head", [](OperatorBase& o, const OperatorConfig& c) -> mylib::result<void> {
            return static_cast<operators::DetectHeadOperator&>(o).setup(c);
        }},
        // T5：pose_head 关键点复合头（CPU 前向阶段 1）。与 detect_head 同款：
        // 结构/子算子由 IR params 真建（C11-④），本表只做「按 op_key 直调 setup」。
        {"pose_head", [](OperatorBase& o, const OperatorConfig& c) -> mylib::result<void> {
            return static_cast<operators::PoseHeadOperator&>(o).setup(c);
        }},
        {"conv_bn_silu", [](OperatorBase& o, const OperatorConfig& c) -> mylib::result<void> {
            return static_cast<operators::ConvBnSiLUOperator&>(o).setup(c);
        }},
        // activation：参数解析/实例化在 v3 工厂（parse_activation_params）内完成，
        // **不**走 v1 ActivationOperator::setup —— 后者只读一个不参与数值的
        // negative_slope（C1 不可改），继续走会重新引入「schema 有参数、数值不使用」。
        // silu / upsample / concat / max_pool2d：v1 同款「无 setup」（构造缺省即配置）
    };
    return table;
}

mylib::result<std::shared_ptr<OperatorBase>> instantiate(const std::string& op_key,
                                                          const OperatorConfig& cfg) {
    // T9：注册表算子键 `activation` 在 v1 工厂表里没有同名项（v1 用 relu / sigmoid /
    // leaky_relu 三个键指向同一个 ActivationOperator 类，v3 注册表则用统一的
    // `activation` 键 + type/negative_slope 参数）。若这里直接走 OperatorRegistry::create，
    // 会出现「注册表登记了算子、计划却无法创建」的覆盖空洞（V3C1003），T9 的
    // 「每个注册算子都有对拍用例」门就无法取证。此处只在 v3 编译侧补缺省语义，
    // **不修改 v1 注册表**（v1/v2 行为零改动，v1 仍不接受 `activation` 键）。
    std::shared_ptr<OperatorBase> op;
    if (op_key == "activation") {
        auto created = create_activation_op(cfg);
        if (!created.ok()) {
            return mylib::result<std::shared_ptr<OperatorBase>>::failure(
                created.error(), created.message());
        }
        op = created.value();
    } else if (op_key == "pose_head") {
        // T5（任务书 §1.2 两选一，本轮取 (ii)：v3 侧构造分支，照 activation 先例）：
        // pose_head 是 v3 图才产出的复合算子，契约已登记在 v3 注册表
        // （lower.cpp 的 ensure_builtin_registered）；v1 键工厂保持零改动 ⇒ v1/v2
        // 路径零回归是结构性成立（而非「追加新键后证明无影响」），也避免 v1 暴露
        // 一个在 v1 侧无从配置的算子键。setup 由 setup_table 的 pose_head 项直调。
        op = std::make_shared<operators::PoseHeadOperator>();
    } else {
        auto created = ::AI::neural_network::registry::OperatorRegistry::create(op_key);
        if (!created.ok()) {
            return mylib::result<std::shared_ptr<OperatorBase>>::failure(
                created.error(),
                "V3C1003 创建算子失败 [" + op_key + "]: " + created.message());
        }
        op = created.value();
    }
    auto it = setup_table().find(op_key);
    if (it != setup_table().end()) {
        auto r = it->second(*op, cfg);
        if (!r.ok()) {
            return mylib::result<std::shared_ptr<OperatorBase>>::failure(
                r.error(), "V3C1004 setup 失败 [" + op_key + "]: " + r.message());
        }
    }
    return mylib::result<std::shared_ptr<OperatorBase>>::success(std::move(op));
}

// ── 后置结构校验（C5：编译 pass 有前置/后置校验） ───────────────────────────
mylib::result<void> post_check(const ExecPlan& plan) {
    if (plan.nodes.empty()) {
        return mylib::result<void>::failure(mylib::error_code::invalid_argument,
                                            "V3C1008 计划无节点");
    }
    std::set<std::string> value_names;
    for (const auto& v : plan.values) value_names.insert(v.name);
    std::set<std::string> bridge_names;
    for (const auto& b : plan.bridges) bridge_names.insert(b.name);
    std::map<std::string, int> step_of;
    for (int i = 0; i < static_cast<int>(plan.nodes.size()); ++i) {
        step_of[plan.nodes[static_cast<size_t>(i)].name] = i;
    }

    for (int i = 0; i < static_cast<int>(plan.nodes.size()); ++i) {
        const PlanNode& n = plan.nodes[static_cast<size_t>(i)];
        if (n.inputs.empty()) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "V3C1007 节点 " + n.name + " 无输入端口（T2 契约：每节点至少一入）");
        }
        if (n.outputs.size() != 1) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "V3C1006 节点 " + n.name + " 输出端口数 " +
                    std::to_string(n.outputs.size()) + " != 1（T2 限制）");
        }
        for (const auto& [p, v] : n.inputs) {
            if (!value_names.count(v)) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1009 节点 " + n.name + " 端口 " + p + " 引用未知 value " + v);
            }
            // 拓扑后置：生产者步必须小于本步
            const Value* pv = nullptr;
            for (const auto& vv : plan.values) {
                if (vv.name == v) { pv = &vv; break; }
            }
            if (pv && !pv->producer.empty()) {
                auto it = step_of.find(pv->producer);
                if (it == step_of.end()) {
                    // 桥产物：桥在拓扑序中先于消费者（plan_topo 保证），T2 解释器不执行桥
                    if (!bridge_names.count(pv->producer)) {
                        return mylib::result<void>::failure(
                            mylib::error_code::invalid_argument,
                            "V3C1009 value " + v + " 的生产者 " + pv->producer +
                                " 不在计划节点/桥中");
                    }
                    continue;
                }
                if (it->second >= i) {
                    return mylib::result<void>::failure(
                        mylib::error_code::invalid_argument,
                        "V3C1009 节点 " + n.name + " 先于其输入 " + v +
                            " 的生产者 " + pv->producer);
                }
            }
        }
        for (const auto& [p, v] : n.outputs) {
            (void)p;
            if (!value_names.count(v)) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1009 节点 " + n.name + " 输出 " + v + " 无对应 value");
            }
        }
    }
    for (const auto& o : plan.outputs) {
        if (!value_names.count(o)) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "V3C1008 outputs 引用未知 value " + o);
        }
    }
    if (plan.operators.size() != plan.nodes.size()) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error,
            "V3C1010 算子数 " + std::to_string(plan.operators.size()) +
                " != 节点数 " + std::to_string(plan.nodes.size()));
    }
    if (plan.schedule.size() != plan.nodes.size() ||
        plan.bitmap.entries.size() != plan.nodes.size()) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error,
            "V3C1010 调度/位图条目数与节点数不等");
    }
    if (plan.bitmap.version != bitmap_version_of(plan.bitmap)) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error, "V3C1017 位图版本自校验失败");
    }
    return mylib::result<void>::success();
}

int resolve_budget(int requested) {
    if (requested > 0) return std::min(std::max(requested, 1), 64);
    unsigned hc = std::thread::hardware_concurrency();
    if (hc == 0) hc = 1;
    return std::min(std::max(static_cast<int>(hc), 1), 64);
}

}  // namespace

// ── 编译入口 ────────────────────────────────────────────────────────────────
mylib::result<ExecPlan> compile(const Ir& ir, const registry::Registry& reg,
                                const CompileOptions& opts) {
    // 前置 0：参数有限性（恒查，与 validate 开关无关）
    for (const auto& n : ir.nodes) {
        for (const auto& [k, v] : n.params) {
            (void)k;
            if (!param_finite(v)) {
                return mylib::result<ExecPlan>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1011 节点 " + n.name + " 存在非有限参数");
            }
        }
    }
    // 前置 1：IR 校验（端口/形状/输出声明/桥/位图空间四类确定性拒绝）
    if (opts.run_ir_validation) {
        const ValidateReport rep = validate(ir, reg);
        if (!rep.ok()) {
            return mylib::result<ExecPlan>::failure(
                mylib::error_code::invalid_argument,
                "V3C1001 IR 校验失败:\n" + rep.to_string());
        }
    }

    const std::string input_ir_hash = ir_hash(ir);
    if (input_ir_hash.empty()) {
        return mylib::result<ExecPlan>::failure(
            mylib::error_code::serialization_error,
            "V3C1011 输入 IR 规范化序列化失败");
    }

    ExecPlan plan;
    plan.ir_hash = input_ir_hash;
    plan.rule_set_version = reg.rule_set_version();

    Ir w = ir;
    w.rebuild_connectivity();

    // P1 常量折叠
    pass_constant_fold(w);
    // P2 权重重排声明（字节置换在 bind_weights 执行；恒等 = 逐字节拷贝）
    // —— 节点级声明在建 plan.nodes 时落位（见下）。
    // P3 规则化融合（T9 前置 D：由 CompileOptions::enable_fusion 显式启用，
    // 缺省 false ⇒ 不改变既有未融合 plan 形态与 plan_hash 口径）
    if (opts.enable_fusion) {
        auto fus = pass_fusion(w, reg, plan.fusions);
        if (!fus.ok()) return mylib::result<ExecPlan>::failure(fus.error(), fus.message());
    }
    // P4 显式 bridge
    auto br = materialize_bridges(w, reg, plan.bridges);
    if (!br.ok()) return mylib::result<ExecPlan>::failure(br.error(), br.message());

    // 节点序（规范化 Kahn）
    auto topo = plan_topo(w);
    if (!topo.ok()) {
        return mylib::result<ExecPlan>::failure(topo.error(), topo.message());
    }
    std::map<std::string, const Node*> node_by_name;
    for (const auto& n : w.nodes) node_by_name[n.name] = &n;
    std::set<std::string> bridge_names;
    for (const auto& b : w.bridges) bridge_names.insert(b.name);

    for (const auto& unit : topo.value()) {
        if (bridge_names.count(unit)) continue;  // 桥已在 plan.bridges
        const Node* n = node_by_name[unit];
        if (!n) continue;
        PlanNode pn;
        pn.name = n->name;
        pn.op_key = n->op_key;
        pn.version = n->version;
        pn.inputs = n->inputs;
        pn.outputs = n->outputs;
        pn.params = n->params;
        // P2：声明布局（缺省恒等 = 空）
        auto perm_it = opts.weight_axis_perm.find(n->op_key);
        if (perm_it != opts.weight_axis_perm.end()) {
            const std::vector<int>& perm = perm_it->second;
            std::set<int> seen(perm.begin(), perm.end());
            int maxv = perm.empty() ? -1 : *std::max_element(perm.begin(), perm.end());
            const bool well_formed =
                seen.size() == perm.size() &&
                (perm.empty() || (maxv + 1 == static_cast<int>(perm.size()) &&
                                  *std::min_element(perm.begin(), perm.end()) >= 0));
            if (!well_formed) {
                return mylib::result<ExecPlan>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1016 算子 " + n->op_key + " 的权重轴置换不是 0..n-1 排列");
            }
            pn.weight_axis_perm = perm;
        }
        plan.nodes.push_back(std::move(pn));
    }

    // ── T13-A pose 事实（只读元信息，不入 canonical_json / plan_hash）──────────
    // matcher 在 ONNX 前端已算出 kpt 分支事实（kpt_channels=3K、kpt_shape=[K,3]），
    // 它们随 pose_head 节点的 IR params 一路搬到 plan；这里原样搬运一遍成为 plan 可读
    // 事实。**不生成 Task/HeadSpec、不派生草种表**，只暴露事实。
    // det-only 图（office）没有 pose_head 节点 ⇒ pose_facts.present=false。
    for (const auto& pn : plan.nodes) {
        if (pn.op_key != "pose_head") continue;
        plan.pose_facts.present = true;
        plan.pose_facts.head_node = pn.name;  // IR canonical 名（如 n37），不含 "kpt" 字样
        auto ch = pn.params.find("kpt_channels");
        if (ch != pn.params.end()) {
            if (auto* p = std::get_if<std::int64_t>(&ch->second)) {
                plan.pose_facts.kpt_channels = *p;
            }
        }
        auto sh = pn.params.find("kpt_shape");
        if (sh != pn.params.end()) {
            if (auto* p = std::get_if<std::vector<std::int64_t>>(&sh->second)) {
                plan.pose_facts.kpt_shape = *p;
            }
        }
        break;
    }

    // 图输入（按 value 名升序 ↔ V1 源序字典序）
    for (const auto& v : w.values) {
        if (v.kind == ValueKind::input) plan.input_values.push_back(v.name);
    }
    std::sort(plan.input_values.begin(), plan.input_values.end());

    // outputs：采用 IR 声明序（lowering 已镜像 V1），过滤已折叠消失的 value
    std::set<std::string> have_names;
    for (const auto& v : w.values) have_names.insert(v.name);
    for (const auto& o : w.outputs) {
        if (have_names.count(o)) plan.outputs.push_back(o);
    }
    if (plan.outputs.empty()) {
        return mylib::result<ExecPlan>::failure(
            mylib::error_code::invalid_argument, "V3C1008 过滤后 outputs 为空");
    }

    plan.values = w.values;  // 顺序 = 输入 IR 派生序（canonical 按名排序）

    // P5 位图 + P6 调度
    plan.bitmap = derive_bitmap(plan.nodes, plan.values, resolve_budget(opts.thread_budget));
    plan.bitmap_version = plan.bitmap.version;
    for (const auto& e : plan.bitmap.entries) {
        ScheduleEntry se;
        se.node = e.node;
        se.blocks = e.blocks;
        se.width = e.width;
        se.cost = e.cost;
        plan.schedule.push_back(se);
    }

    // P7 内存计划
    plan.memory = plan_memory(plan.nodes, plan.values);

    // P8 编译变体
    plan.variant = opts.variant;
    if (opts.variant == PlanVariant::train) {
        std::vector<std::string> rev;
        rev.reserve(plan.nodes.size());
        for (auto it = plan.nodes.rbegin(); it != plan.nodes.rend(); ++it) {
            rev.push_back(it->name);
        }
        plan.backward_order = std::move(rev);
    }

    // keyed factory 实例化（权重为空，待 bind_weights）
    plan.operators.reserve(plan.nodes.size());
    for (const auto& pn : plan.nodes) {
        OperatorConfig cfg;
        cfg.type = pn.op_key;
        cfg.name = pn.name;
        for (const auto& [k, pv] : pn.params) cfg.params[k] = param_to_any(pv);
        auto inst = instantiate(pn.op_key, cfg);
        if (!inst.ok()) {
            return mylib::result<ExecPlan>::failure(inst.error(), inst.message());
        }
        plan.operators.push_back(inst.value());
    }

    // ── 变体语义（P8/C4）：infer 计划 ⇒ 推理态（eval） ──────────────────────
    // V1 的推理态由调用方显式切换（examples/yolov8_demo/run_yolov8.cpp:1570、
    // tests/ai/neural_network/bench_inference_v1v2.cpp:830/838 的 set_training(false)）。
    // V3 把「infer plan ⇒ eval」编进计划语义：解释器与执行器都只消费 plan，不再依赖
    // 调用方切模式（执行同源，C4）。漏掉这一步，含 batch_norm 的推理图会按 batch 统计
    // 归一化（训练态语义），输出错误。train 变体保持算子缺省训练态；此处只对 infer 置
    // false，不反向置 true 覆盖调用方/外部设置。
    if (opts.variant == PlanVariant::infer) {
        for (auto& op : plan.operators) op->set_training(false);
    }

    // BN running 统计按 IR 参数槽注入：BatchNormOperator::setup 只消费 num_features/eps，
    // 不读 running_mean/running_var（算子缺省 0/1 恰为恒等参数）；bind_weights 按
    // parameters() 搬 gamma/beta，running 统计不是参数槽 —— T2 早期注释「bind_weights
    // 只搬 parameters()」已过期（修复审查轮 F1 起 running 统计也被回填）。
    //
    // 两来源优先级（T2 前置裁定，weight_layout.cpp / frontend/weight_bind.h 同款）：
    //   ① IR 参数槽注入（本段，编译期）：IR 声明了统计才注入；
    //   ② 权重回填（bind_weights / bind_frontend_weights，编译后）：按算子名配对，
    //      **覆盖** ① —— 权重是权重张量的事实来源，IR 只承载结构参数（T3 前端即
    //      此口径：running 统计在 WeightBundle，不在 IR params）。
    // 因此本段对「只声明一半」或「类型不是 vector<double>」的统计必须确定性拒绝
    // （V3C1018），不能静默退回缺省 0/1 —— 否则错误来源会被缺省值掩盖。
    for (size_t i = 0; i < plan.nodes.size(); ++i) {
        const PlanNode& pn = plan.nodes[i];
        if (pn.op_key != "batch_norm") continue;
        const bool has_mean = pn.params.count("running_mean") > 0;
        const bool has_var = pn.params.count("running_var") > 0;
        if (!has_mean && !has_var) continue;  // IR 未声明 ⇒ 保持算子缺省（0/1），由回填覆盖
        if (has_mean != has_var) {
            return mylib::result<ExecPlan>::failure(
                mylib::error_code::invalid_argument,
                "V3C1018 节点 " + pn.name +
                    " 的 running_mean/running_var 必须成对声明（当前只声明其一）");
        }
        const std::vector<double>* rm = as_f64_list(pn.params, "running_mean");
        const std::vector<double>* rv = as_f64_list(pn.params, "running_var");
        if (!rm || !rv) {
            return mylib::result<ExecPlan>::failure(
                mylib::error_code::invalid_argument,
                "V3C1018 节点 " + pn.name +
                    " 的 running_mean/running_var 参数类型必须为 vector<double>");
        }
        if (rm->empty() || rm->size() != rv->size()) {
            return mylib::result<ExecPlan>::failure(
                mylib::error_code::invalid_argument,
                "V3C1018 节点 " + pn.name +
                    " 的 running_mean/running_var 长度不一致或为空");
        }
        core::aligned_vector<float> mean;
        core::aligned_vector<float> var;
        mean.reserve(rm->size());
        var.reserve(rv->size());
        for (size_t k = 0; k < rm->size(); ++k) {
            mean.push_back(static_cast<float>((*rm)[k]));
            var.push_back(static_cast<float>((*rv)[k]));
        }
        auto seeded =
            static_cast<operators::BatchNormOperator&>(*plan.operators[i])
                .set_running(mean, var);
        if (!seeded.ok()) {
            return mylib::result<ExecPlan>::failure(
                seeded.error(), "V3C1018 节点 " + pn.name +
                                    " 的 BN running 统计注入失败: " + seeded.message());
        }
    }

    // 哲学修复轮（R1/R2）：能力声明落位与契约校验。
    // ① R1（gate 7）：块内核种类来自注册表声明，写进 plan 供执行器**按 plan 字段**
    //    选择（执行器不再硬编码 op_key=="conv2d"）；空 = 无块内核。该字段与
    //    PlanFusion 同口径不入 canonical_json/plan_hash。
    // ② R2（方案 §9.3）：shared_state=true 必须带并发契约文本，否则确定性拒绝
    //    V3C1024（注册期已校验一次，此处防旁路；按 plan 节点序报节点名）。
    for (std::size_t ni = 0; ni < plan.nodes.size(); ++ni) {
        PlanNode& pn = plan.nodes[ni];
        const registry::OperatorDesc* d = reg.find_operator(pn.op_key);
        if (!d) continue;
        if (d->shared_state && d->shared_state_contract.empty()) {
            return mylib::result<ExecPlan>::failure(
                mylib::error_code::invalid_argument,
                "V3C1024 算子 " + pn.op_key + "（节点 " + pn.name +
                    "）声明 shared_state=true 但注册表未给 shared_state_contract 并发契约文本");
        }
        pn.block_kernel_kind = d->block_kernel_kind;
        // ③ T10.3：编译期后端（注册表 GPU 能力 + 成本模型）。
        //    成本取 P5 位图的整数 cost（纯整数、跨进程确定）；cost==0 的节点无算力，
        //    留 CPU（避免为常量/退化节点付传输）。该字段不入 canonical_json/plan_hash
        //    （见 exec_plan.h PlanNode::backend 注释，G7）。
        const bool gpu_capable =
            std::find(d->gpu_backends.begin(), d->gpu_backends.end(), "dx12") !=
            d->gpu_backends.end();
        const std::int64_t node_cost =
            ni < plan.schedule.size() ? plan.schedule[ni].cost : 0;
        pn.backend = (gpu_capable && node_cost > 0) ? "dx12" : "cpu";
    }

    // 后置校验
    auto pc = post_check(plan);
    if (!pc.ok()) return mylib::result<ExecPlan>::failure(pc.error(), pc.message());

    return mylib::result<ExecPlan>::success(std::move(plan));
}

// ==============================================================================
// 哲学修复轮（M1 / gate 7）：activation 键的 v3 侧工厂实现
// ==============================================================================
namespace {

// v3 局部轻量激活算子（仅 leaky_relu 用）：v1 ActivationOperator 的 LEAKY_RELU 前向
// 把斜率写死为 0.01f（src/AI/neural_network/operators/activation_operator.cpp:44-46），
// 其 setup 读到的 negative_slope 不参与数值；v1 文件受 C1 保护不可改。故 v3 注册表
// `activation` 键的 negative_slope 由这个局部算子承载，其余三种激活仍复用 v1
// ActivationOperator（类型支持就是 v1 的 ActivationType）。数值口径与 v1 一致
// （x>0 ? x : slope*x），缺省 slope=0.01（与 v1 缺省相同）。
class V3LeakyRelu final : public OperatorBase {
public:
    explicit V3LeakyRelu(float slope) : slope_(slope) {}

    mylib::result<Tensor> forward(const Tensor& input) override {
        cached_input_ = input;
        Tensor out(input.shape());
        const float* x = input.data();
        float* y = out.data();
        for (std::size_t i = 0; i < input.size(); ++i) {
            y[i] = x[i] > 0.0f ? x[i] : slope_ * x[i];
        }
        return mylib::result<Tensor>::success(std::move(out));
    }

    mylib::result<Tensor> backward(const Tensor& grad_output) override {
        Tensor dx(grad_output.shape());
        const float* x = cached_input_.data();
        float* d = dx.data();
        for (std::size_t i = 0; i < grad_output.size(); ++i) {
            const float g = grad_output.data()[i];
            const float xi = x ? x[i] : 0.0f;
            d[i] = xi > 0.0f ? g : slope_ * g;
        }
        return mylib::result<Tensor>::success(std::move(dx));
    }

    const std::vector<Parameter*>& parameters() override { return parameters_; }
    std::string type() const override { return "activation"; }
    mylib::result<void> init_params(std::mt19937&) override {
        return mylib::result<void>::success();
    }
    mylib::result<std::string> serialize() const override {
        return mylib::result<std::string>::success(std::string());
    }
    mylib::result<void> deserialize(const std::string&) override {
        return mylib::result<void>::success();
    }

private:
    float slope_ = 0.01f;
    std::vector<Parameter*> parameters_;
    Tensor cached_input_;
};

// activation 参数契约（schema：type 可选 string，缺省 relu；negative_slope 可选
// float64，仅 leaky_relu 生效）。任何「声明了参数但数值不使用」的组合都在这里
// 确定性拒绝（V3C1025），不允许沉默空洞。
struct ActivationSpec {
    operators::ActivationType type = operators::ActivationType::RELU;
    bool leaky = false;
    float slope = 0.01f;
};

mylib::result<ActivationSpec> parse_activation_params(const OperatorConfig& cfg) {
    std::string type = "relu";
    auto tit = cfg.params.find("type");
    if (tit != cfg.params.end()) {
        const auto* s = std::any_cast<std::string>(&tit->second);
        if (!s) {
            return mylib::result<ActivationSpec>::failure(
                mylib::error_code::invalid_argument,
                "V3C1025 activation.type 必须是字符串（relu/sigmoid/tanh/leaky_relu）");
        }
        type = *s;
    }

    bool has_slope = false;
    float slope = 0.01f;
    auto sit = cfg.params.find("negative_slope");
    if (sit != cfg.params.end()) {
        if (const auto* p = std::any_cast<double>(&sit->second)) {
            slope = static_cast<float>(*p);
            has_slope = true;
        } else if (const auto* p = std::any_cast<int>(&sit->second)) {
            slope = static_cast<float>(*p);
            has_slope = true;
        } else {
            return mylib::result<ActivationSpec>::failure(
                mylib::error_code::invalid_argument,
                "V3C1025 activation.negative_slope 必须是数值");
        }
    }

    ActivationSpec spec;
    if (type == "relu") {
        spec.type = operators::ActivationType::RELU;
    } else if (type == "sigmoid") {
        spec.type = operators::ActivationType::SIGMOID;
    } else if (type == "tanh") {
        spec.type = operators::ActivationType::TANH;
    } else if (type == "leaky_relu") {
        spec.type = operators::ActivationType::LEAKY_RELU;
        spec.leaky = true;
        spec.slope = slope;
    } else {
        return mylib::result<ActivationSpec>::failure(
            mylib::error_code::invalid_argument,
            "V3C1025 activation.type 未知 \"" + type +
                "\"（支持 relu/sigmoid/tanh/leaky_relu）");
    }
    if (!spec.leaky && has_slope) {
        return mylib::result<ActivationSpec>::failure(
            mylib::error_code::invalid_argument,
            "V3C1025 activation.type=" + type +
                " 不接受 negative_slope（该参数仅 leaky_relu 生效；其余 type 由 "
                "type 决定数值语义）");
    }
    return mylib::result<ActivationSpec>::success(spec);
}

mylib::result<std::shared_ptr<OperatorBase>> create_activation_op(
    const OperatorConfig& cfg) {
    auto spec = parse_activation_params(cfg);
    if (!spec.ok()) {
        return mylib::result<std::shared_ptr<OperatorBase>>::failure(
            spec.error(), spec.message());
    }
    if (spec.value().leaky) {
        return mylib::result<std::shared_ptr<OperatorBase>>::success(
            std::make_shared<V3LeakyRelu>(spec.value().slope));
    }
    return mylib::result<std::shared_ptr<OperatorBase>>::success(
        std::make_shared<operators::ActivationOperator>(spec.value().type));
}

}  // namespace

}  // namespace AI::neural_network::v3::compile
