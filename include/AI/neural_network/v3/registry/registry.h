// registry.h - V3 统一注册表契约（算子 / 融合 / 子图模板 / 任务种类 / 桥 / 处理器）
//
// 方案 §6 T1 / §4：注册表把算子描述（params schema、端口、shape_fn、
// layout rule、backend capability、block/bitmap rule、ONNX expand rule、
// setup 入口）、fusion rule（pattern → replacement + 权重变换 + 校验）、
// subgraph template、task kind、bridge、processor 统一登记；
// RuleSetVersion = 注册表快照哈希（只覆盖声明式字段，C12）。
//
// 新增算子 / 融合规则只调用本文件 API，不改任何执行器代码（C6）。

#pragma once

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "AI/neural_network/v3/ir/ir.h"
#include "mylib/result.hpp"

// T6：处理器运行期上下文（run/processors/processor.h 定义）。此处只需引用。
namespace AI::neural_network::v3::run::processors {
struct ProcessorContext;
}

namespace AI::neural_network::v3::registry {

// ── 参数 schema ─────────────────────────────────────────────────────────────
enum class ParamType { boolean, int64, float64, string, int64_list, float64_list };
const char* param_type_name(ParamType t) noexcept;

struct ParamSpec {
    std::string name;
    ParamType type = ParamType::float64;
    bool required = false;
    // T9：`snapshot_visible=false` 表示该声明**只放宽/收紧参数类型校验**，不改变任何
    // 既有 IR 的编译结果 ⇒ 不进 RuleSetVersion 快照（保住 plan_hash 基线口径）。
    // 例：`batch_norm.eps`（可选 float64）——带 eps 的计划本来就由 IR 参数区分
    // （ir_hash 变化），不带 eps 的计划编译结果与旧注册表逐字节相同。
    // 缺省 true：其余所有声明式字段照常进快照（C12）。
    bool snapshot_visible = true;
};

// ── 端口 ────────────────────────────────────────────────────────────────────
enum class PortDir { input, output };
const char* port_dir_name(PortDir d) noexcept;

struct PortSpec {
    std::string name;
    PortDir dir = PortDir::input;
    bool required = true;
};

// ── 形状 / 布局 / dtype 规则 ────────────────────────────────────────────────
// shape_fn：按端口名给输入形状 + 类型化参数 ⇒ 各输出端口形状
using ShapeResult = std::vector<std::pair<std::string, std::vector<std::int64_t>>>;
using ShapeFn = std::function<mylib::result<ShapeResult>(
    const std::map<std::string, std::vector<std::int64_t>>& input_shapes,
    const Params& params)>;

// layout rule：由输入布局推输出布局；缺省（未设置）= 与字典序首输入端口一致
using LayoutRuleFn = std::function<Layout(const std::vector<Layout>& input_layouts)>;

// dtype 规则
enum class DtypeRule { any, same_as_first_input, fixed };

// block/bitmap rule：节点块划分与位图空间声明（C10 位图派生的算子侧契约）
struct BlockBitmapRule {
    std::string name;  // 规则名（快照与取证用；空 = 无位图块规则）
    // 有值时：该算子全部输出 value 的 bitmap_space 必须等于它（校验 pass 消费）
    std::optional<BitmapSpace> required_out_space;
};

// ONNX expand rule：ONNX 算子 → 内部 op_key 序列的展开契约（T3 消费）
struct OnnxExpandRule {
    std::string onnx_op_type;  // "" = 无展开规则
    std::vector<std::string> emits;  // 展开产出的内部 op_key 序列
    std::string description;
};

// setup 入口：进算子契约，取代 v1/v2 的 dynamic_cast 分派表（C6）
using SetupFn = std::function<mylib::result<void>()>;

// ── 算子描述 ────────────────────────────────────────────────────────────────
struct OperatorDesc {
    std::string op_key;
    int version = 1;
    // T3：operator 级 `snapshot_visible=false` 的语义与 ParamSpec 同名开关**同构**：
    // 只影响 RuleSetVersion 快照/编译缓存版本，不改变任何既有 IR 的编译结果。
    // 用例：pose_head 是新增复合算子（只出现在 pose 图），登记它不得改变既有
    // det-only 计划的 rule_set_version ⇒ 整个算子条目（及其图级 onnx_expand 规则，
    // 见 registry.cpp 的 snapshot）不进快照。缺省 true：既有算子逐字节不变。
    bool snapshot_visible = true;
    std::vector<ParamSpec> params_schema;
    std::vector<PortSpec> ports;
    ShapeFn shape_fn;          // 可空：空则跳过形状校验
    LayoutRuleFn layout_rule;  // 可空：空则默认与首输入一致
    DtypeRule dtype_rule = DtypeRule::same_as_first_input;
    DType fixed_dtype = DType::f32;  // dtype_rule==fixed 时生效
    std::vector<std::string> backends;  // backend capability（如 "cpu"）
    BlockBitmapRule block_rule;
    OnnxExpandRule onnx_expand;
    SetupFn setup;            // 可空
    std::string parity;       // T9 对拍声明（用例键；可空）
    // T10.3：GPU 后端能力声明（如 {"dx12"}；空 = 无 GPU 入口）。
    // 编译期据此写 `PlanNode::backend`（T10 §4）。
    // **为什么不直接扩 `backends`**：`backends` 进 RuleSetVersion 快照
    // （registry.cpp 的 snapshot 段），扩值会改变 rule_set_version ⇒ 改变
    // canonical_json 里的 rule_set_version ⇒ 破坏 G7 的 plan_hash 台账
    // （dc1972e3b1876bbb / 041c8bda42cf7007 / bb0067336ec62d80 / 9e329b572655bcbb）。
    // 故与 block_kernel_kind / shared_state 同口径：新字段**不入快照**，保留
    // `backends` 的既有集合语义（CPU 计划能力）逐字节不变。
    std::vector<std::string> gpu_backends;
    std::string block_kernel_kind;      // 哲学修复轮 R1：块内核种类（空=无；当前 conv2d；不入快照）
    bool shared_state = false;          // 哲学修复轮 R2：需跨实例共享缓存（须配契约，不入快照）
    std::string shared_state_contract;  // 并发契约文本（shared_state=true 时必填，缺⇒V3C1024）
};

// ── 融合规则 ────────────────────────────────────────────────────────────────
// 权重变换 / 校验只依赖 IR 的类型化 Params，不引入执行器语义（T1 契约；
// T2 编译 pass 消费）。
using WeightTransformFn =
    std::function<mylib::result<Params>(const std::vector<Params>& pattern_params)>;
using FusionValidateFn =
    std::function<mylib::result<void>(const std::vector<Params>& pattern_params)>;

// ── 三源权重合成契约（T9 前置 D） ───────────────────────────────────────────
// 编译期只有 IR 结构参数；真实权重张量在前端权重包（WeightBundle）里、按
// canonical 节点名配对。本契约把「链上各源节点的权重张量」交给注册表声明的
// 融合规则做数学合成（例如 CBS：conv(w,b) + bn(γ,β,μ,σ²,eps) ⇒ 融合 conv 的
// w'/b' 与残差恒等 BN 参数），产出**融合后节点**的参数槽与 BN running 统计。
// 红线：合成公式只出现在注册表规则里（builtin_rules.cpp），执行器 / 前端 / 编译器
// 均不含任何算子特定的权重算术；本层不依赖 frontend（不引入层次倒挂）。
struct FoldTensor {
    std::vector<std::size_t> shape;
    std::vector<float> values;
};

struct FoldSourceNode {
    std::string op_key;                      // 源 IR 节点的 op_key（链序）
    Params params;                           // 源 IR 节点结构参数（eps / out_channels …）
    std::vector<FoldTensor> param_tensors;   // 权重包 params 槽（与 parameters() 同序）
    std::vector<FoldTensor> running_mean;    // 权重包 BN running 均值（按递归 BN 出现序）
    std::vector<FoldTensor> running_var;     // 权重包 BN running 方差
};

struct FoldResult {
    std::vector<FoldTensor> param_tensors;  // 融合后节点参数槽（与 parameters() 同序）
    std::vector<FoldTensor> running_mean;   // 融合后节点内 BN running 均值
    std::vector<FoldTensor> running_var;    // 融合后节点内 BN running 方差
};

using WeightFoldFn =
    std::function<mylib::result<FoldResult>(const std::vector<FoldSourceNode>& pattern)>;

struct FusionRule {
    std::string name;
    std::vector<std::string> pattern;  // op_key 有序链（匹配单元）
    std::string replacement;           // 替换后的 op_key
    WeightTransformFn weight_transform;  // 可空
    FusionValidateFn validate;           // 可空：融合前校验
    // T9 前置 D：三源权重合成入口（可空 ⇒ 只做结构折叠，权重包必须与融合后节点
    // 逐槽对齐；非空 ⇒ 载权时按本入口把多源权重折叠成融合节点的一组分）。
    WeightFoldFn weight_fold;
    std::string description;
};

// ── 子图模板 ────────────────────────────────────────────────────────────────
struct SubgraphTemplate {
    std::string name;
    std::vector<std::string> pattern;    // op_key 序列
    std::vector<std::string> expansion;  // 展开为的 op_key 序列
    std::string description;
};

// ── ONNX 展开规则（T3：标准子图 → 内部算子） ────────────────────────────────
// 与 OperatorDesc::onnx_expand（单算子级声明）互补：这里是**图级**展开规则，
// 供前端对「识别结果 → IR 发射」做契约化校验（规则缺失 ⇒ 确定性拒绝）。
// 快照只在非空时输出 onnx_expand_rules 段 ⇒ 不改变未登记规则时的 RuleSetVersion。
struct OnnxRuleDesc {
    std::string name;                 // 规则名（快照 / 取证）
    std::string internal_op;          // 规则产出的内部 op_key
    std::vector<std::string> pattern; // 标准 ONNX 算子名有序序列（拓扑序）
    std::string description;
    // T5：匹配/展开实现键（v3 frontend/onnx/matcher.cpp 的 matcher/expander 表）。
    // 空 = 仅存在性契约（T3 口径）；非空 ⇒ 匹配器以 pattern 推导期望序列并逐项比对，
    // 键未知 ⇒ 前端确定性拒绝 V3C1022。实现键进快照 ⇒ RuleSetVersion 可区分。
    std::string matcher;   // 例 "v3.match.c2f"
    std::string expander;  // 例 "v3.expand.c2f"
};

// ── 任务种类 / 桥 / 后处理器 ───────────────────────────────────────────────
struct TaskKindDesc {
    std::string kind;
    std::string description;
};

struct BridgeDesc {
    std::string key;
    std::string description;
    std::optional<BitmapSpace> from_space;   // 有值 ⇒ 校验输入 value 位图空间
    std::optional<BitmapSpace> to_space;     // 有值 ⇒ 校验输出 value 位图空间
    std::optional<Layout> from_layout;       // 有值 ⇒ 校验输入 value 布局
    std::optional<Layout> to_layout;         // 有值 ⇒ 校验输出 value 布局
};

// ── 后处理器（T6：七步管线注册化 + 时序状态处理器） ─────────────────────────
// 处理器是**契约**而不是执行器里的分派分支（C6）：
// - stage 决定它在七步管线里的位置（1..7，顺序固定不可调换）；
// - consumes / produces 是输入/输出签名（消费/产出哪些上下文与记录字段）；
// - params_schema 是它的参数 schema；
// - stateful = 有状态处理器（按 stream 隔离、同 stream 不可并发进入、显式 reset/advance）；
// - entry 是函数入口；快照只记存在性 0/1，绝不写指针（C12）。
using ProcessorFn = std::function<mylib::result<void>(
    run::processors::ProcessorContext&)>;

struct ProcessorDesc {
    std::string key;
    bool stateful = false;  // T6：有状态处理器按 stream 隔离
    std::string description;
    // ── T6 扩展（全部是声明式字段 ⇒ 进快照、影响 RuleSetVersion） ──
    int stage = 0;  // 管线步号 1..7；0 = 未声明（不参与管线，链解析拒绝）
    std::vector<ParamSpec> params_schema;  // 参数 schema
    std::vector<std::string> consumes;     // 输入签名（消费的字段名）
    std::vector<std::string> produces;     // 输出签名（产出的字段名）
    ProcessorFn entry;                     // 函数入口（可空 ⇒ 链解析拒绝，V3P1002）
};

// ── 注册表 ──────────────────────────────────────────────────────────────────
// 实例化容器（非全局单例）：测试可用隔离实例；全局缺省实例给生产链路。
// 存储用 std::map ⇒ 快照天然按键有序、跨进程确定。
class Registry {
public:
    Registry() = default;

    // 全局缺省注册表（进程内共享；T2+ 的 builtin 登记挂这里）
    static Registry& global();

    mylib::result<void> register_operator(OperatorDesc desc);
    mylib::result<void> register_fusion(FusionRule rule);
    mylib::result<void> register_subgraph(SubgraphTemplate tmpl);
    mylib::result<void> register_onnx_rule(OnnxRuleDesc desc);
    mylib::result<void> register_task_kind(TaskKindDesc desc);
    mylib::result<void> register_bridge(BridgeDesc desc);
    mylib::result<void> register_processor(ProcessorDesc desc);

    // 查找：未命中返回 nullptr；指针在下次同类型注册前稳定（std::map 节点）
    const OperatorDesc* find_operator(const std::string& op_key) const noexcept;
    const FusionRule* find_fusion(const std::string& name) const noexcept;
    const SubgraphTemplate* find_subgraph(const std::string& name) const noexcept;
    // 按内部 op_key 查 ONNX 展开规则（T3 前端消费；未命中返回 nullptr）
    const OnnxRuleDesc* find_onnx_rule(const std::string& internal_op) const noexcept;
    std::vector<std::string> onnx_rule_names() const;  // 按名升序
    const TaskKindDesc* find_task_kind(const std::string& kind) const noexcept;
    const BridgeDesc* find_bridge(const std::string& key) const noexcept;
    const ProcessorDesc* find_processor(const std::string& key) const noexcept;

    std::vector<std::string> operator_keys() const;  // 按名升序
    std::vector<std::string> processor_keys() const;  // 按名升序（T6 用例/诊断用）

    // 规范化快照：只含声明式字段（函数对象只记存在性 0/1，C12 无指针）
    std::string snapshot() const;
    // RuleSetVersion = fnv1a64_hex(snapshot())
    std::string rule_set_version() const;

private:
    std::map<std::string, OperatorDesc> operators_;
    std::map<std::string, FusionRule> fusions_;
    std::map<std::string, SubgraphTemplate> subgraphs_;
    std::map<std::string, OnnxRuleDesc> onnx_rules_;  // key = internal_op（一算子一规则）
    std::map<std::string, TaskKindDesc> task_kinds_;
    std::map<std::string, BridgeDesc> bridges_;
    std::map<std::string, ProcessorDesc> processors_;
};

}  // namespace AI::neural_network::v3::registry
