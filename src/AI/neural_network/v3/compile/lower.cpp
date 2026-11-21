// lower.cpp - 最小 NetworkConfig → IR lowering + 内置算子契约登记
//
// 语义复刻 v1（保证与 InferenceEngine::forward_dag 位级一致，检查点决策 14-16）：
// - 端口序：input_index 升序、-1 按连接出现序稳定排后（同 inference_engine.cpp
//   的 stable_sort 比较器）；端口名零填充 ⇒ map 字典序 = 执行取入序
// - outputs[]：镜像 forward_dag —— 有 detect_head 节点只收其输出，否则取叶节点；
//   节点序用规范化 Kahn（就绪集取字典序最小）
// - operator_fusion 布尔不进 IR（C11）
//
// 内置契约登记：端口 input_00(必需)/input_01..11(可选)/output_00(必需)；
// 参数 schema = v1 setup 实际读取的键（类型与 ConfigParser 产出的 std::any 对齐：
// int→int64、double→f64、bool、string、vector<int>→int64_list）。
//
// 错误码（确定性，测试按前缀断言）：
//   V3L1001 算子重名 / V3L1002 参数类型不可迁移 / V3L1003 无算子
//   V3L1004 无源节点 / V3L1005 连接引用非算子 / V3L1006 无法确定输出
//   V3L1007 多输入超过端口上限 / V3L1008 重复连接端口

#include "AI/neural_network/v3/compile/lower.h"

#include <algorithm>
#include <map>
#include <set>
#include <sstream>

namespace AI::neural_network::v3::compile {

namespace {

using registry::ParamType;
using registry::PortDir;
using registry::PortSpec;

constexpr int kMaxInputPorts = 12;  // input_00 .. input_11

std::string port_name(int idx) {
    std::ostringstream oss;
    oss << "input_" << (idx < 10 ? "0" : "") << idx;
    return oss.str();
}

std::vector<PortSpec> standard_ports() {
    std::vector<PortSpec> ports;
    ports.push_back({"input_00", PortDir::input, true});
    for (int i = 1; i < kMaxInputPorts; ++i) {
        ports.push_back({port_name(i), PortDir::input, false});
    }
    ports.push_back({"output_00", PortDir::output, true});
    return ports;
}

// T10.3：注册表键的 GPU 后端能力（对应 v1 的 12 个 GPU 入口键；dfl_anchor 无入口）。
// 只声明「有 GPU 入口」这一事实：编译期后端 = 本集合 + 成本模型（compile.cpp）。
// 注意：这里写的是 OperatorDesc::gpu_backends（**不入快照**），不是 backends——
// backends 进 RuleSetVersion，扩值会改 plan_hash 台账（见 registry.h 注释）。
bool gpu_capable_key(const std::string& key) {
    static const char* kGpuKeys[] = {"activation", "batch_norm", "c2f",      "concat",
                                     "conv2d",     "conv_bn_silu", "dense", "detect_head",
                                     "max_pool2d", "silu",         "sppf",  "upsample"};
    for (const char* k : kGpuKeys) {
        if (key == k) return true;
    }
    return false;
}

registry::OperatorDesc make_desc(const std::string& key,
                                 std::vector<registry::ParamSpec> schema) {
    registry::OperatorDesc d;
    d.op_key = key;
    d.version = 1;
    d.ports = standard_ports();
    d.params_schema = std::move(schema);
    d.backends = {"cpu"};
    if (gpu_capable_key(key)) d.gpu_backends = {"dx12"};  // 不入快照（见 registry.h）
    return d;
}

// std::any（ConfigParser 产出）→ 类型化 ParamValue
mylib::result<ParamValue> any_to_param(const std::any& a, const std::string& key,
                                       const std::string& unit) {
    using P = ParamValue;
    if (const auto* p = std::any_cast<int>(&a)) {
        return mylib::result<P>::success(static_cast<std::int64_t>(*p));
    }
    if (const auto* p = std::any_cast<double>(&a)) {
        return mylib::result<P>::success(*p);
    }
    if (const auto* p = std::any_cast<float>(&a)) {
        return mylib::result<P>::success(static_cast<double>(*p));
    }
    if (const auto* p = std::any_cast<bool>(&a)) {
        return mylib::result<P>::success(*p);
    }
    if (const auto* p = std::any_cast<std::string>(&a)) {
        return mylib::result<P>::success(*p);
    }
    if (const auto* p = std::any_cast<std::vector<int>>(&a)) {
        std::vector<std::int64_t> v;
        v.reserve(p->size());
        for (int x : *p) v.push_back(x);
        return mylib::result<P>::success(std::move(v));
    }
    if (const auto* p = std::any_cast<std::vector<double>>(&a)) {
        return mylib::result<P>::success(*p);
    }
    return mylib::result<P>::failure(
        mylib::error_code::invalid_argument,
        "V3L1002 参数 \"" + key + "\" (算子 " + unit +
            ") 的类型无法迁移到 IR（支持 int/double/float/bool/string/"
            "vector<int>/vector<double>）");
}

// V1 多输入依赖序比较器（inference_engine 与 v1 图构建实现同款）：
// input_index 升序；-1 稳定排最后
void sort_v1_deps(std::vector<std::pair<int, std::string>>& deps) {
    std::stable_sort(deps.begin(), deps.end(),
                     [](const auto& a, const auto& b) {
                         if (a.first == -1 && b.first == -1) return false;
                         if (a.first == -1) return false;
                         if (b.first == -1) return true;
                         return a.first < b.first;
                     });
}

// 规范化 Kahn：就绪集取字典序最小（决定性节点序；plan 序同款）
std::vector<std::string> normalized_kahn(const Ir& ir) {
    std::map<std::string, std::set<std::string>> deps;   // node → 生产者集合
    std::map<std::string, std::set<std::string>> succ;   // node → 后继集合
    std::set<std::string> all;
    for (const auto& n : ir.nodes) all.insert(n.name);
    std::map<std::string, std::string> producer_of;
    for (const auto& v : ir.values) producer_of[v.name] = v.producer;
    for (const auto& n : ir.nodes) {
        for (const auto& [p, v] : n.inputs) {
            (void)p;
            auto it = producer_of.find(v);
            if (it != producer_of.end() && !it->second.empty() &&
                all.count(it->second)) {
                deps[n.name].insert(it->second);
                succ[it->second].insert(n.name);
            }
        }
    }
    std::set<std::string> ready;
    for (const auto& name : all) {
        if (deps[name].empty()) ready.insert(name);
    }
    std::vector<std::string> order;
    order.reserve(all.size());
    while (!ready.empty()) {
        std::string cur = *ready.begin();
        ready.erase(ready.begin());
        order.push_back(cur);
        for (const auto& s : succ[cur]) {
            deps[s].erase(cur);
            if (deps[s].empty()) ready.insert(s);
        }
    }
    return order;  // 环 ⇒ 数量不足，由调用方判定
}

}  // namespace

// ── 内置算子契约（幂等） ─────────────────────────────────────────────────────
void ensure_builtin_registered(registry::Registry& reg) {
    auto add = [&reg](registry::OperatorDesc d) {
        if (!reg.find_operator(d.op_key)) {
            (void)reg.register_operator(std::move(d));
        }
    };

    using PS = registry::ParamSpec;
    {
        // 哲学修复轮（R1/gate 7）：块内核能力由注册表声明，编译期进 plan，执行器按
        // plan 字段选择（不再硬编码 op_key=="conv2d"）。其余算子的 kind 为空。
        auto conv = make_desc("conv2d",
                              {{"in_channels", ParamType::int64, true},
                               {"out_channels", ParamType::int64, true},
                               {"kernel_size", ParamType::int64, true},
                               {"stride", ParamType::int64, true},
                               {"padding", ParamType::int64, true}});
        conv.block_kernel_kind = "conv2d";
        add(std::move(conv));
    }
    // T9：`eps` 是 ONNX `BatchNormalization.epsilon` 的 IR 落点（可选；缺省 =
    // v1 BatchNormOperator 的 1e-5）。它只承载源 BN 的数值稳定项，不改变缺省形态：
    // 前端仅在属性 ≠ 1e-5 时写该键（matcher.cpp），既有 JSON/ONNX 计划的 ir_hash
    // 与 plan_hash 口径不变。
    // `snapshot_visible=false`：该声明只把 eps 的类型收紧为 float64（不再容忍
    // int64），不改变任何既有 IR 的编译结果 ⇒ 不进 RuleSetVersion 快照，保住 T2
    // 基线 plan_hash=dc1972e3b1876bbb（带 eps 的计划由 ir_hash 区分）。
    add(make_desc("batch_norm", {{"num_features", ParamType::int64, true},
                                 {"eps", ParamType::float64, false, false}}));
    add(make_desc("silu", {}));
    add(make_desc("max_pool2d",
                  {{"kernel_size", ParamType::int64, false},
                   {"stride", ParamType::int64, false},
                   {"padding", ParamType::int64, false}}));
    add(make_desc("upsample",
                  {{"mode", ParamType::string, true},
                   {"scale_factor", ParamType::int64, true}}));
    add(make_desc("concat", {{"dim", ParamType::int64, true}}));
    add(make_desc("c2f",
                  {{"in_channels", ParamType::int64, true},
                   {"out_channels", ParamType::int64, true},
                   {"n", ParamType::int64, true},
                   {"shortcut", ParamType::boolean, true}}));
    add(make_desc("sppf",
                  {{"in_channels", ParamType::int64, true},
                   {"out_channels", ParamType::int64, true},
                   {"kernel_size", ParamType::int64, true},
                   {"mid_channels", ParamType::int64, true}}));
    add(make_desc("detect_head",
                  {{"in_channels_list", ParamType::int64_list, true},
                   {"num_classes", ParamType::int64, true},
                   {"reg_max", ParamType::int64, true},
                   {"branch_depth", ParamType::int64, true},
                   {"cls_branch_channels", ParamType::int64_list, false},
                   {"reg_branch_channels", ParamType::int64_list, false},
                   {"strides", ParamType::int64_list, false},
                   {"block_order", ParamType::string, false}}));
    add(make_desc("conv_bn_silu",
                  {{"in_channels", ParamType::int64, true},
                   {"out_channels", ParamType::int64, true},
                   {"kernel_size", ParamType::int64, true},
                   {"stride", ParamType::int64, true},
                   {"padding", ParamType::int64, true}}));
    add(make_desc("dense",
                  {{"in_features", ParamType::int64, false},
                   {"out_features", ParamType::int64, false}}));
    add(make_desc("activation",
                  {{"negative_slope", ParamType::float64, false},
                   // 哲学修复轮（M1：gate 7 注册表契约）：type 是激活种类的唯一真源
                   // （relu/sigmoid/tanh/leaky_relu；缺省 relu）。它声明为
                   // snapshot_visible=false 只是「进 IR 参数、不进 RuleSetVersion 快照」：
                   // 值本身随 IR params 进 ir_hash，任何种类变化都可区分；
                   // 保住 T2 plan_hash 基线 dc1972e3b1876bbb（规则集段进 plan_hash）。
                   {"type", ParamType::string, false, false}}));

    // 常量节点（T2 折叠专用）：无输入端口、payload 走 params.values。
    // 折叠成功后该节点不会进入计划；若折叠不适用（多消费者等），
    // 实例化阶段以 V3C1003 确定性拒绝（T2 不支持未折叠常量节点）。
    if (!reg.find_operator("dfl_anchor")) {
        registry::OperatorDesc d;
        d.op_key = "dfl_anchor";
        d.version = 1;
        d.ports = {{"output_00", PortDir::output, true}};
        d.params_schema = {{"values", ParamType::float64_list, true}};
        d.backends = {"cpu"};
        (void)reg.register_operator(std::move(d));
    }

    // T5：多任务种类（tasks[].kind 必须在此登记；head spec 语义见 ir/multitask.h）。
    // 任务种类是声明式契约，新增种类只改注册表（C6）。
    auto add_kind = [&reg](const char* kind, const char* desc) {
        if (!reg.find_task_kind(kind)) {
            registry::TaskKindDesc k;
            k.kind = kind;
            k.description = desc;
            (void)reg.register_task_kind(std::move(k));
        }
    };
    add_kind("det", "检测任务：cls/reg 分支（DFL/box 语义，输出 4+nc 或分张量）");
    add_kind("kpt", "关键点任务：按草种独立通道 + 类别 embedding（作物类无 kpt 通道）");
    add_kind("det+kpt", "检测 + 关键点组合任务（同一 backbone，两个 head 分支）");
}

// ── lowering ────────────────────────────────────────────────────────────────
mylib::result<Ir> lower_network_config(const NetworkConfig& cfg) {
    Ir ir;
    ir.schema_version = kIrSchemaVersion;
    ir.name = cfg.name.empty() ? std::string("network") : cfg.name;

    // 1) 节点
    std::set<std::string> op_names;
    for (const auto& oc : cfg.operators) {
        if (oc.name.empty()) continue;
        if (!op_names.count(oc.name)) {
            op_names.insert(oc.name);
        } else {
            return mylib::result<Ir>::failure(
                mylib::error_code::invalid_argument,
                "V3L1001 算子重名: " + oc.name);
        }
        Node n;
        n.name = oc.name;
        n.op_key = oc.type;
        n.version = 1;
        for (const auto& [k, a] : oc.params) {
            auto pv = any_to_param(a, k, oc.name);
            if (!pv.ok()) {
                return mylib::result<Ir>::failure(pv.error(), pv.message());
            }
            n.params.emplace(k, std::move(pv).value());
        }
        ir.nodes.push_back(std::move(n));
    }
    if (ir.nodes.empty()) {
        return mylib::result<Ir>::failure(
            mylib::error_code::invalid_argument, "V3L1003 配置无算子");
    }

    // 2) 依赖（V1 比较器）与源节点
    std::map<std::string, std::vector<std::pair<int, std::string>>> deps;
    for (const auto& c : cfg.connections) {
        if (!op_names.count(c.to)) continue;
        deps[c.to].emplace_back(c.input_index, c.from);
    }
    std::vector<std::string> sources;
    for (auto& n : ir.nodes) {
        auto it = deps.find(n.name);
        if (it == deps.end() || it->second.empty()) {
            sources.push_back(n.name);
            continue;
        }
        auto& d = it->second;
        sort_v1_deps(d);
        if (static_cast<int>(d.size()) > kMaxInputPorts) {
            return mylib::result<Ir>::failure(
                mylib::error_code::invalid_argument,
                "V3L1007 算子 " + n.name + " 输入数 " +
                    std::to_string(d.size()) + " 超过端口上限 " +
                    std::to_string(kMaxInputPorts));
        }
        std::set<std::string> seen_port;
        for (size_t i = 0; i < d.size(); ++i) {
            const std::string& from = d[i].second;
            if (!op_names.count(from)) {
                return mylib::result<Ir>::failure(
                    mylib::error_code::invalid_argument,
                    "V3L1005 算子 " + n.name + " 的输入引用了非算子单元: " + from);
            }
            const std::string port = port_name(static_cast<int>(i));
            if (!seen_port.insert(port).second) {
                return mylib::result<Ir>::failure(
                    mylib::error_code::invalid_argument,
                    "V3L1008 算子 " + n.name + " 端口重复: " + port);
            }
            n.inputs[port] = "v_" + from;
        }
    }
    if (sources.empty()) {
        return mylib::result<Ir>::failure(
            mylib::error_code::invalid_argument, "V3L1004 图无源节点（成环？）");
    }
    std::sort(sources.begin(), sources.end());  // V1 Kahn 先出全部源且按字典序

    // 3) 图输入 value（源节点 input_00 绑定）
    for (size_t i = 0; i < sources.size(); ++i) {
        Value iv;
        iv.name = (sources.size() == 1)
                      ? std::string("input")
                      : ("input__" + sources[i]);
        iv.kind = ValueKind::input;
        iv.dtype = DType::f32;
        iv.layout = Layout::nchw;
        iv.bitmap_space = BitmapSpace::none;
        ir.values.push_back(iv);
        Node* src = nullptr;
        for (auto& n : ir.nodes) {
            if (n.name == sources[i]) { src = &n; break; }
        }
        src->inputs["input_00"] = iv.name;
    }

    // 4) 节点输出 value（命名 "v_<节点名>"，避免与 unit 同名冲突）
    for (auto& n : ir.nodes) {
        Value ov;
        ov.name = "v_" + n.name;
        ov.kind = ValueKind::activation;
        ov.dtype = DType::f32;
        ov.layout = Layout::nchw;
        ov.bitmap_space = BitmapSpace::none;
        ov.producer = n.name;
        ir.values.push_back(ov);
        n.outputs["output_00"] = ov.name;
    }

    // 5) outputs[]：镜像 forward_dag（决策 16）
    const std::vector<std::string> order = normalized_kahn(ir);
    if (order.size() != ir.nodes.size()) {
        return mylib::result<Ir>::failure(
            mylib::error_code::invalid_argument,
            "V3L1006 图含环：规范化 Kahn 只排出 " + std::to_string(order.size()) +
                "/" + std::to_string(ir.nodes.size()) + " 个节点");
    }
    std::set<std::string> producers;
    for (const auto& c : cfg.connections) producers.insert(c.from);
    auto out_value_of = [&ir](const std::string& node) -> std::string {
        const Node* n = ir.find_node(node);
        return n && !n->outputs.empty() ? n->outputs.begin()->second : std::string();
    };
    std::vector<std::string> detect_nodes;
    for (const auto& name : order) {
        const Node* n = ir.find_node(name);
        if (n && n->op_key == "detect_head") detect_nodes.push_back(name);
    }
    if (!detect_nodes.empty()) {
        for (const auto& name : detect_nodes) {
            ir.outputs.push_back(out_value_of(name));
        }
    } else {
        for (const auto& name : order) {
            if (!producers.count(name)) ir.outputs.push_back(out_value_of(name));
        }
    }
    if (ir.outputs.empty()) {
        return mylib::result<Ir>::failure(
            mylib::error_code::invalid_argument, "V3L1006 无法确定图输出");
    }

    ir.rebuild_connectivity();
    return mylib::result<Ir>::success(std::move(ir));
}

}  // namespace AI::neural_network::v3::compile
