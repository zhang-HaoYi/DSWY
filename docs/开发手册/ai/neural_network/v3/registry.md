# v3/registry

> 模块文件：include/AI/neural_network/v3/registry/registry.h（契约声明）+ src/AI/neural_network/v3/registry/registry.cpp（实现）
> 职责：V3 统一注册表——算子描述、融合规则、子图模板、任务种类、桥、后处理器六类条目统一登记；RuleSetVersion = 注册表快照哈希。新增算子/融合规则只经本表 API，执行器零改动（C6）。
> 交叉链接：[ir.md](./ir.md)、[../README.md](../README.md)、[../registry/operator_registry.md](../registry/operator_registry.md)（v1 旧表，仅作反例对照）
> 命名空间：`AI::neural_network::v3::registry`
> 构建目标：`mylib_ai_neural_network_v3`（与 ir 同库）

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 类型定义](#2-类型定义)
- [3. API 参考](#3-api-参考)
- [4. RuleSetVersion 快照规则](#4-rulesetversion-快照规则)
- [5. 测试与「执行器零改动」对照](#5-测试与执行器零改动对照)

## 1. 模块定位

方案 §6 T1：注册表把「算子 / 融合规则 / 子图模板 / 任务种类 / bridge / 后处理器」统一契约化，setup 进算子契约，取代 v1/v2 的 4 份 dynamic_cast 分派表（src/AI/neural_network/runtime/dag_builder.cpp:53、src/AI/neural_network/inference/inference_engine.cpp:43、src/AI/neural_network/inference/parallel_inference_engine.cpp:76、src/AI/neural_network/training/trainer.cpp:31 只作反例存在）。

| 能力 | 归属 | 说明 |
|---|---|---|
| 算子契约（schema/端口/shape/layout/后端/位图/ONNX 展开/setup） | 本模块 `OperatorDesc` | 校验 pass 按它查端口/形状/位图（[ir.md](./ir.md) §5） |
| 融合规则（pattern → replacement + 权重变换 + 校验） | 本模块 `FusionRule` | T2 编译 pass 消费；T1 只登记与快照 |
| subgraph template / task kind / bridge / processor | 本模块 | 与 IR 的 tasks[]/bridges[] 字段对接（C7/C8） |
| RuleSetVersion | 本模块 `rule_set_version()` | = 注册表快照哈希，C12 缓存键组成之一 |
| 执行器分派 | **不在本表** | 执行器（T2/T4）消费契约，不得自建分派表（C6） |

设计要点：

1. **实例化容器，非全局单例**：`Registry` 可局部构造（测试隔离），另有 `Registry::global()` 供生产链路（include/AI/neural_network/v3/registry/registry.h:238）。
2. **存储全部 `std::map`**：按键升序 ⇒ 快照天然确定性，与登记顺序无关。
3. **函数对象只记存在性**：shape_fn / layout_rule / setup / weight_transform / validate 在快照里写 `0/1`，绝不写指针（C12）。

## 2. 类型定义

| 类型 | 定义位置 | 关键字段 |
|---|---|---|
| `ParamType` / `ParamSpec` | include/AI/neural_network/v3/registry/registry.h:30 / :33 | 参数 schema：name / type（bool,i64,f64,str,i64s,f64s）/ required |
| `PortSpec`（`PortDir` 同文件） | include/AI/neural_network/v3/registry/registry.h:49 | 端口：name / dir（input,output）/ required |
| `ShapeFn` | include/AI/neural_network/v3/registry/registry.h:58 | `(输入端口→形状, params) → [(输出端口, 形状)]`，可空 |
| `LayoutRuleFn` | include/AI/neural_network/v3/registry/registry.h:63 | 输入布局 → 输出布局；未设置则默认与首输入一致 |
| `BlockBitmapRule` | include/AI/neural_network/v3/registry/registry.h:69 | `name` + `required_out_space`（位图空间契约，校验 6001 消费） |
| `OnnxExpandRule` | include/AI/neural_network/v3/registry/registry.h:76 | onnx_op_type → emits[]（T3 规则化展开契约） |
| `OnnxRuleDesc` | include/AI/neural_network/v3/registry/registry.h:181 | name / internal_op / pattern[] / description（T3 图级展开规则，前端接受契约） |
| `SetupFn` | include/AI/neural_network/v3/registry/registry.h:83 | 算子 setup 入口（C6 落点） |
| `OperatorDesc` | include/AI/neural_network/v3/registry/registry.h:86 | op_key / version / params_schema / ports / shape_fn / layout_rule / dtype_rule / backends / block_rule / onnx_expand / setup / parity / **block_kernel_kind** / **shared_state** / **shared_state_contract** |
| `FusionRule` | include/AI/neural_network/v3/registry/registry.h:157 | name / pattern[] / replacement / weight_transform / validate / **weight_fold** / description。`weight_fold`（:165，可空）是 T9 前置 D 的三源权重合成入口：空 ⇒ 只做结构折叠（权重包必须与融合后节点逐槽对齐）；非空 ⇒ 载权时按本入口把多源权重折叠成融合节点的一组（如 CBS 的 conv W/b + BN γ/β + running 统计 → 4 参数槽 + 1 组统计） |
| `SubgraphTemplate` | include/AI/neural_network/v3/registry/registry.h:170 | name / pattern[] / expansion[] / description |
| `TaskKindDesc` | include/AI/neural_network/v3/registry/registry.h:194 | kind / description（对接 IR `Task::kind`） |
| `BridgeDesc` | include/AI/neural_network/v3/registry/registry.h:199 | key / description / from_space / to_space / from_layout / to_layout（对接 IR `Bridge`，校验 6001/3003 消费） |
| `ProcessorDesc` | include/AI/neural_network/v3/registry/registry.h:218 | key / stateful / description（T6 有状态处理器契约） |
| `Registry` | include/AI/neural_network/v3/registry/registry.h:233 | 六类登记 + 查找 + snapshot/rule_set_version |

`SetupFn`（include/AI/neural_network/v3/registry/registry.h:83）是算子 setup 入口，进契约即 C6 的落点：执行器按 `OperatorDesc::setup` 调用，不再 dynamic_cast 分派。

哲学修复轮新增两条**能力声明**（2026-11-17，gate 7 / 方案 §9.3）：

| 字段 | 语义 | 落点 |
|---|---|---|
| `block_kernel_kind` | 块内核种类键（空 = 无块内核；当前只登记 `conv2d`）。编译期写进 `ExecPlan::PlanNode::block_kernel_kind`，执行器**只按 plan 字段**选择实现；找不到实现 ⇒ 回落整节点前向并计 `block_kernel_fallback_nodes` | src/AI/neural_network/v3/compile/lower.cpp（conv2d 声明）/ src/AI/neural_network/v3/run/executor.cpp |
| `shared_state` + `shared_state_contract` | `shared_state=true` 表示算子需要跨实例共享可变缓存，**必须**同时给并发契约文本；注册期与编译期双重校验，缺失 ⇒ V3C1024 | src/AI/neural_network/v3/registry/registry.cpp（注册期）/ src/AI/neural_network/v3/compile/compile.cpp（编译期） |

两条声明都**不进 RuleSetVersion 快照**（见 §4），故不影响既有 plan_hash 基线；它们改变的是编译/执行的能力路由，不是 IR 语义。

## 3. API 参考

> 定义位置：include/AI/neural_network/v3/registry/registry.h:218 起

```cpp
// 登记（重复键 ⇒ already_exists；空键 ⇒ invalid_argument）
mylib::result<void> register_operator(OperatorDesc);   // src/AI/neural_network/v3/registry/registry.cpp:51
mylib::result<void> register_fusion(FusionRule);       // src/AI/neural_network/v3/registry/registry.cpp:67
mylib::result<void> register_subgraph(SubgraphTemplate);
mylib::result<void> register_onnx_rule(OnnxRuleDesc);  // src/AI/neural_network/v3/registry/registry.cpp:93（T3）
mylib::result<void> register_task_kind(TaskKindDesc);
mylib::result<void> register_bridge(BridgeDesc);
mylib::result<void> register_processor(ProcessorDesc);

// 查找（未命中 nullptr；指针在同类型下次注册前稳定）
const OperatorDesc*  find_operator(const std::string& op_key) const noexcept;
const FusionRule*    find_fusion(const std::string& name) const noexcept;
const SubgraphTemplate* find_subgraph(const std::string& name) const noexcept;
const OnnxRuleDesc* find_onnx_rule(const std::string& internal_op) const noexcept;  // src/AI/neural_network/v3/registry/registry.cpp:164
const TaskKindDesc*  find_task_kind(const std::string& kind) const noexcept;
const BridgeDesc*    find_bridge(const std::string& key) const noexcept;
const ProcessorDesc* find_processor(const std::string& key) const noexcept;

std::vector<std::string> operator_keys() const;  // 按名升序

std::string snapshot() const;          // src/AI/neural_network/v3/registry/registry.cpp:209 — 规范化快照 JSON
std::string rule_set_version() const;  // src/AI/neural_network/v3/registry/registry.cpp:383 — fnv1a64_hex(snapshot())

static Registry& global();             // 生产链路共享实例
```

## 4. RuleSetVersion 快照规则

`snapshot()`（src/AI/neural_network/v3/registry/registry.cpp:209）输出规范化 JSON，字段口径（C12）：

1. **分节**：`operators / fusion_rules / subgraph_templates / task_kinds / bridges / processors`（T3 起另有条件节 `onnx_expand_rules`），各节按键升序（`std::map` 遍历）。
2. **算子节**：op_key、version、ports、params_schema、`has_shape_fn/has_layout_rule/has_setup`（0/1 存在性，**不含函数指针**）、dtype_rule、fixed_dtype、backends（排序）、block_rule（含 required_out_space 或 null）、onnx_expand、parity。
3. **融合节**：name、pattern、replacement、`has_weight_transform/has_validate`（0/1）、**`has_weight_fold`（0/1，T9 前置 D 新增，src/AI/neural_network/v3/registry/registry.cpp:280）**、description。未登记 `weight_fold` 的规则该字段恒 0 ⇒ T1–T8 既有规则集快照内容不变，**只在新增三源合成能力时 RuleSetVersion 才变**。
4. **无时间戳 / 无地址 / 无遍历顺序敏感项**：nlohmann::json 对象按键有序，`dump()` 确定性。
5. `rule_set_version()` = `fnv1a64_hex(snapshot())`，与 IR hash 共用 [ir.md](./ir.md) §3.4 的 FNV-1a64 单源。
6. **T3 新增 `onnx_expand_rules` 节（条件输出）**：仅当注册表登记了 ONNX 图级规则时才写该节（src/AI/neural_network/v3/registry/registry.cpp:323）。未登记规则时快照与 T1/T2 逐字节一致 ⇒ Web 既有 plan_hash 基线（如 T2 office `79adde056a44aa0a`）不受新增能力影响。
7. **哲学修复轮新增字段不进快照**：`OperatorDesc::block_kernel_kind / shared_state / shared_state_contract` 只做能力路由（编译期写进 plan / 注册期契约校验），不改变任何 IR 的编译结果；若进快照会经 `rule_set_version` 改动 T2 plan_hash 基线 `dc1972e3b1876bbb`，故与 `PlanFusion` 同口径排除（快照逐字节不变，`test_ir_registry::shared_state_contract_required` 有对照断言）。

用途：编译缓存键 = IR hash + RuleSetVersion + bitmap 版本（C12）；规则集变更 ⇒ RuleSetVersion 变 ⇒ 缓存失效重编译。⇒ **plan_hash 也随之变**（`plan_hash = fnv1a64(canonical_json)`，canonical_json 含 `rule_set_version`，`src/AI/neural_network/v3/compile/exec_plan.cpp:189-193`、`:320-327`）——所以「同一张图换注册表」必然换 plan_hash，比对台账前必须先确认 rule_set 同源。

**T9 实测对照（融合规则注册与否，同一张 office ONNX 图）**：不注册融合规则（operators + onnx rules + processors）⇒ `rule_set_version=680b0be2f26cef6b`、`plan_hash=bb0067336ec62d80`、`nodes=37`；再注册 `ensure_builtin_fusion_rules` ⇒ `rule_set_version=a2065fe544f6ef8f`（快照 fusion_rules 节多一条规则，且该规则 `has_weight_fold=1`）、office 37→23。两条生产装配点（demo budget=32 / 验收 `--threads 4`）实测 `994217e5d4df800d` / `f8efbc7059e7284a`。**未注册融合规则的纯 IR 口径逐字不变**：`dc1972e3b1876bbb`（`test_plan_repro`）、`9e329b572655bcbb`（`test_frontend_json` nofuse）。

## 5. 测试与「执行器零改动」对照

测试 target `test_ir_registry`（tests/ai/neural_network/v3/test_ir_registry.cpp）：

| 用例 | 位置 | 断言 |
|---|---|---|
| `register_new_op_and_fusion` | tests/ai/neural_network/v3/test_ir_registry.cpp:73 | **质量门 2 对照单测**：登记前查不到；`register_operator` 后可查、RuleSetVersion 变化；`register_fusion` 后再变化；快照含新条目 |
| `duplicate_registration_rejected` | tests/ai/neural_network/v3/test_ir_registry.cpp:121 | 重复键 `already_exists`、空键 `invalid_argument` |
| `ruleset_version_deterministic` | tests/ai/neural_network/v3/test_ir_registry.cpp:142 | 登记顺序不同 ⇒ snapshot/RuleSetVersion 相同；改一个字段 ⇒ 版本变化；快照无 `0x`（C12） |
| `all_entry_kinds_registered` | tests/ai/neural_network/v3/test_ir_registry.cpp:173 | 六类登记全部可查、未命中 nullptr、快照覆盖六类、局部实例不污染 `global()` |
| `shared_state_contract_required` | tests/ai/neural_network/v3/test_ir_registry.cpp（哲学修复轮） | `shared_state` 缺省 false；声明 true 无契约 ⇒ V3C1024 且不落库；带契约 ⇒ 注册成功且字段可查；新字段不进快照（RuleSetVersion 与未声明时逐字节相同） |

**「执行器零改动」的准确表述（哲学修复轮更正，T12 再精确化）**：T1 阶段执行器尚不存在；T2/T4 引入后，**新增普通算子**仍只需注册表登记（op_key 走 v1 工厂 + `setup_table` 的 v3 侧 setup 映射），但**新增块内核算子**在修复前还必须改执行器的 `op_key=="conv2d"` 硬编码分支——这是 gate 7 的实质缺口。修复后块内核**选择**改为「注册表声明 `block_kernel_kind` → 编译期进 plan → 执行器按 plan 字段选择」，已无字符串分派；但**实现表仍编译期固定**：`pick_block_kernel`（src/AI/neural_network/v3/run/executor.cpp:1405）内只有 `kind == "conv2d"` 一条实现分支（对应 `conv_col_chunk` 派发路径），`BlockBitmapRule`（include/AI/neural_network/v3/registry/registry.h:69）也没有 kernel 入口。故准确说法是「**登记声明决定是否被选中；新增块内核仍需实现分支 + 位级用例**」，不写成「只需登记 + 用例即可新增块内核」。`setup_table`（src/AI/neural_network/v3/compile/compile.cpp）仍是 v3 侧的 setup 映射表，属编译期工厂而非执行器。activation 的 type/negative_slope 参数解析也在该工厂内（v1 的 ActivationOperator::setup 只读一个不参与数值的参数，C1 不可改，v3 不再走它）。

### 5.1 T12 精确口径与残余（如实登记）

1. **`shared_state=true` 无契约 ⇒ V3C1024，两道闸**：注册期闸（src/AI/neural_network/v3/registry/registry.cpp:54-56）拒绝落库；编译期闸（src/AI/neural_network/v3/compile/compile.cpp:1005-1016）防旁路。**编译期闸在算子实例化之后**执行 ⇒ 极端旁路（绕过注册期、直接构造 `OperatorDesc`）下可能先报 `V3C1003`（实例化失败）或 `V3C1025`，与 V3C1024 同为**确定性拒绝**、不存在接受路径；注册期校验是首要闸。
2. **M2 复合算子 ε 报文用 CBS 的 Conv 节点名**：`sppf` / `detect_head` 内部的非缺省 `BatchNormalization.epsilon` 由 `require_composite_bn_eps` 确定性拒绝（V3C1021），报文含「复合算子名 + 节点名 + 实测 eps」，但该**节点名是 CBS 的 Conv 节点名、不指向 BN 本体**（可定位到子图位置，不是 BN 节点自身的名字）。精确化需要 `cbs_unit` 增 `bn_node` 并再动一遍手册锚点，当前登记为残余。
3. **`type` 不进 RuleSetVersion、但进 ir_hash（缓存语义已核）**：`activation.type` 声明为 `snapshot_visible=false` ⇒ 不进注册表快照/`rule_set_version`；其**值**随 IR params 进 canonical IR ⇒ 进 `ir_hash` ⇒ 经 `cache_key = ir_hash|rule_set_version|bitmap_version` 与 `plan_hash` 区分。当前只有 schema 层面的合法值集合、**无落盘缓存**，故「schema 合法值集合变化不会使旧缓存失效」这一点低危且已核（T9 修复审查轮登记）。

## 6. ONNX 规则 matcher/expander 契约（T5）

`OnnxRuleDesc` 在 T3 的 name/internal_op/pattern/description 之外，新增两个**实现键**（include/AI/neural_network/v3/registry/registry.h:181）：

| 字段 | 含义 | 位置 |
|---|---|---|
| `matcher` | 匹配实现键：`v3.match.<internal_op>`；空 = 仅存在性契约（T3 口径） | include/AI/neural_network/v3/registry/registry.h:189 |
| `expander` | 展开实现键：`v3.expand.<internal_op>` | include/AI/neural_network/v3/registry/registry.h:190 |

契约要点：

1. **pattern 是匹配依据**：v3 matcher 用规则 pattern 推导期望标准算子序列（CBS = conv2d/batch_norm/silu 三条 pattern 拼接；c2f/sppf 由 CBS 原子 + 复合 pattern；detect_head 的 DFL/出口原子必须在其 pattern 内），观察序列逐项比对，不一致 ⇒ V3C1022。删掉 c2f pattern 的 `Split` 即被拒（tests/ai/neural_network/v3/test_frontend_onnx_matcher.cpp:362）。
2. **快照可区分**：matcher/expander 键进 `snapshot()` ⇒ RuleSetVersion 随实现键变化；未登记规则时无 `onnx_expand_rules` 段（T1/T2 基线不受影响）。
3. **实现位置与分派口径**：匹配实现在 v3 前端 matcher（`class matcher`，src/AI/neural_network/v3/frontend/onnx/matcher.cpp:267）；**pattern 由规则声明、分派按内部算子 op_key**（`verify_rule_sequence` 的形态 if 链，src/AI/neural_network/v3/frontend/onnx/matcher.cpp:2739；未覆盖的 op_key ⇒ V3C1022，报文「注册表缺 onnx_expand 规则: <op_type>」，src/AI/neural_network/v3/frontend/onnx/matcher.cpp:2698）。`matcher`/`expander` 字段是**快照声明键**（进 RuleSetVersion），不作为运行期分派依据；新增规则只改注册表登记（C6）。
4. **内置登记**：`add_onnx_rule` 统一写 `v3.match.*` / `v3.expand.*`（src/AI/neural_network/v3/registry/builtin_rules.cpp:286）。