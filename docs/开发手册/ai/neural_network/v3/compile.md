# v3/compile

> 模块文件：include/AI/neural_network/v3/compile/compile.h（编译入口与选项）+ include/AI/neural_network/v3/compile/lower.h（最小 NetworkConfig→IR lowering）+ include/AI/neural_network/v3/compile/weight_layout.h（权重重排回填）；实现 src/AI/neural_network/v3/compile/{compile,lower,exec_plan,weight_layout}.cpp
> 职责：IR→ExecPlan 编译管线——8 段 pass 链（常量折叠→权重重排→规则化融合→显式 bridge→位图派生→调度计划→内存计划→train|infer 变体）+ keyed factory 算子实例化 + 前置/后置校验 + plan_hash/缓存键。
> 交叉链接：[exec_plan.md](./exec_plan.md)、[bitmap.md](./bitmap.md)、[memory_plan.md](./memory_plan.md)、[ir.md](./ir.md)、[registry.md](./registry.md)、[../README.md](../README.md)
> 命名空间：`AI::neural_network::v3::compile`
> 构建目标：`mylib_ai_neural_network_v3`（源文件追加进 src/AI/neural_network/CMakeLists.txt 的 `AI_NN_V3_SOURCES` 段）

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 类型定义](#2-类型定义)
- [3. API 参考](#3-api-参考)
- [4. pass 链](#4-pass-链)
- [5. 错误码](#5-错误码)
- [6. 完整示例](#6-完整示例)
- [7. 测试与取证](#7-测试与取证)
- [8. 范围与边界](#8-范围与边界)

## 1. 模块定位

编译器把规范化 IR 变成只读 ExecPlan，把所有「重活」留在编译期（C5），执行侧只消费计划（C4）。本模块是 T2 落地段，边界如下：

| 能力 | 归属 | 说明 |
|---|---|---|
| IR 结构与校验 | [ir.md](./ir.md) | 编译前置调用 `validate()`，本模块不改 IR 契约 |
| 算子/融合/桥契约 | [registry.md](./registry.md) | 融合规则经快照枚举消费，零硬编码（决策 18） |
| 8 段 pass 链 + 实例化 | 本模块 | 见 §4，全部确定性、整数优先 |
| ExecPlan 结构与 plan_hash | [exec_plan.md](./exec_plan.md) | 本模块只填充字段，序列化在 exec_plan.cpp |
| 位图派生 | [bitmap.md](./bitmap.md) | 本模块在 P5 调用 `derive_bitmap` |
| 内存计划 | [memory_plan.md](./memory_plan.md) | 本模块在 P7 调用 `plan_memory` |
| 参考解释器 | [run/interpreter.h](./exec_plan.md) | 只消费 ExecPlan，见 exec_plan.md §7 |
| JSON/ONNX 前端 | T3 接管 | `lower_network_config` 是 T2 过渡件，仅够 yolov8n 手动 JSON |

红线（C4/C5/C8）：本模块不引用 v1 图构建器与算子内调度器；无隐式插适配器分支；执行期零图变换。T2 的明确边界（融合数值等价、解释器不执行 bridge、多 detect 输出序、DFL anchor 消费）见 §8。

## 2. 类型定义

### 2.1 编译选项（compile.h）

| 类型/字段 | 定义位置 | 含义 |
|---|---|---|
| `CompileOptions` | include/AI/neural_network/v3/compile/compile.h:50 | 编译选项聚合 |
| `variant` | include/AI/neural_network/v3/compile/compile.h:51 | 第 8 段：`PlanVariant::infer` / `train` |
| `thread_budget` | include/AI/neural_network/v3/compile/compile.h:54 | 位图/调度的线程预算；0 = hardware_concurrency，clamp 到 [1,64] |
| `run_ir_validation` | include/AI/neural_network/v3/compile/compile.h:56 | 前置 `validate(ir, reg)` 开关（缺省开） |
| `weight_axis_perm` | include/AI/neural_network/v3/compile/compile.h:59 | P2 权重重排声明：op_key → 轴置换；缺省恒等 |
| `enable_fusion` | include/AI/neural_network/v3/compile/compile.h:66 | 规则化融合开关，**缺省 `true`**（T9 翻转，原缺省 `false`）。true ⇒ 按注册表 `FusionRule` 折叠（如 office CBS 37→23）并在 `plan.fusions` 记录溯源，供 `bind_frontend_weights` 做三源权重合成；false ⇒ 不跑 P3 融合 pass，未融合 plan 形态与 plan_hash 口径逐字节不变（**显式 false 是退回未融合形态的唯一入口**）。融合规则本身仍只由注册表声明（C6），本开关只决定是否执行该 pass：**注册表未声明融合规则时，开关开与不开的产物逐字节相同** |

### 2.2 lowering 契约（lower.h）

| 函数 | 定义位置 | 说明 |
|---|---|---|
| `ensure_builtin_registered` | include/AI/neural_network/v3/compile/lower.h:33 | 幂等登记内置算子契约（端口 input_00..input_11 / output_00 + 参数 schema） |
| `lower_network_config` | include/AI/neural_network/v3/compile/lower.h:36 | NetworkConfig → IR；端口序与 outputs[] 复刻 V1 语义（决策 15/16） |

### 2.3 权重重排（weight_layout.h）

| 类型/函数 | 定义位置 | 说明 |
|---|---|---|
| `WeightBindReport` | include/AI/neural_network/v3/compile/weight_layout.h:28 | 回填报告：节点数/张量数/元素数/被置换张量数；T9 增融合统计 `folded_nodes` / `fold_source_nodes` |
| `transpose_axes` | include/AI/neural_network/v3/compile/weight_layout.h:40 | N 维轴置换（perm 为空 = 恒等拷贝） |
| `bind_weights` | include/AI/neural_network/v3/compile/weight_layout.h:54 | 按算子名把参照算子参数回填进 plan（决策 14，顺序解耦）；BN 另回填 running_mean/running_var（推理统计不在 `parameters()` 槽）。**T9**：`plan.fusions` 非空时按融合溯源取三源算子权重，经注册表 `FusionRule::weight_fold` 合成后回填（不再要求源算子数 == 节点数；失败 V3W1001/1002/1003/1005，见 §5） |

**T9 参数 schema 与 RuleSetVersion**：`ParamSpec` 新增 `snapshot_visible`（include/AI/neural_network/v3/registry/registry.h:42）。`batch_norm.eps`（可选 float64）用 `snapshot_visible=false` 声明（src/AI/neural_network/v3/compile/lower.cpp:325）：它只把 eps 的类型收紧为 float64，**不改变任何既有 IR 的编译结果**，因此不进 `Registry::snapshot()` / RuleSetVersion（src/AI/neural_network/v3/registry/registry.cpp:235）——保住 T2 基线 `plan_hash=dc1972e3b1876bbb`；带 eps 的计划由 `ir_hash` 区分。其余声明式字段照常进快照（C12）。

**T9 融合缺省开的第二道门（注册）**：`enable_fusion` 只决定「是否执行融合 pass」，**能不能折**由注册表决定。`ensure_builtin_fusion_rules`（src/AI/neural_network/v3/registry/builtin_rules.cpp:302）**不并入** `ensure_builtin_registered`（src/AI/neural_network/v3/compile/lower.cpp:297 一带）——后者属 `ai_neural_network_v3` 库，前者属 `ai_neural_network_v3_frontend`（src/AI/neural_network/CMakeLists.txt:181），而 frontend `DEPENDS ai_neural_network_v3`（:195）⇒ 并入会形成反向/循环依赖。因此只有**生产装配点**显式注册：`examples/yolov8_demo/run_yolov8.cpp`（demo）与 `tests/ai/neural_network/v3/test_v3_acceptance.cpp`（验收）。实测三条口径（T9 批）：生产装配点 office 37→23 ⇒ demo（budget=32）`994217e5d4df800d` / `rule_set_version=a2065fe544f6ef8f`、验收（`--threads 4`）`f8efbc7059e7284a`；未注册融合规则的纯 IR 口径逐字不变 ⇒ `dc1972e3b1876bbb`（`test_plan_repro`）、`9e329b572655bcbb`（`test_frontend_json` nofuse）、`bb0067336ec62d80`（office onnx-parity 臂）。

## 3. API 参考

```cpp
// 编译入口（include/AI/neural_network/v3/compile/compile.h:72）
mylib::result<ExecPlan> compile(const Ir& ir,
                                const registry::Registry& reg,
                                const CompileOptions& opts = {});
```

流程：前置参数有限性扫描 →（可选）`validate()` → P1..P8 → 规范化 Kahn 节点序 → keyed factory 实例化 → 后置结构校验（src/AI/neural_network/v3/compile/compile.cpp:759 起的 `compile()`）。

lowering 与内置契约登记的实现分别在 src/AI/neural_network/v3/compile/lower.cpp:448（`lower_network_config`）与 src/AI/neural_network/v3/compile/lower.cpp:297（`ensure_builtin_registered`）；多输入端口序比较器 `sort_v1_deps` 与 V1 同款（src/AI/neural_network/v3/compile/lower.cpp:116），规范化 Kahn（就绪集取字典序最小）在 src/AI/neural_network/v3/compile/lower.cpp:127。

权重回填（编译后调用，权重不进 IR、不进 plan_hash）：

```cpp
auto rep = compile::bind_weights(plan, src_names, src_ops);  // 失败前缀 V3W
```

## 4. pass 链

顺序固定、每步确定性；P2 的字节置换发生在回填阶段（IR 无数据载荷，检查点决策 17）。

| 符号 | 实现位置 | 说明 |
|---|---|---|
| `pass_constant_fold` | src/AI/neural_network/v3/compile/compile.cpp:153 | P1 恒等 BN 消除（gamma=1/beta=0/mean=0/var=1 **且 eps 显式 0** 才位级恒等）+ DFL anchor payload 内联唯一消费者并重编号端口；与权重无关（C12 缓存键安全） |
| `weight_axis_perm` | src/AI/neural_network/v3/compile/compile.cpp:846 | P2 声明布局写进 plan 节点；实际字节置换由 `bind_weights` 执行，恒等路径逐字节拷贝（C5 逐位对拍） |
| `pass_fusion` | src/AI/neural_network/v3/compile/compile.cpp:210 | P3 快照枚举 FusionRule + `find_fusion`（决策 18）；链首后继唯一/链中前驱唯一判定；weight_transform 缺省取链首参数（v1 口径）。**该 pass 仅在 `CompileOptions::enable_fusion=true` 时执行**（**T9 起缺省 true**；显式 false 关闭）；融合节快照自 T9 前置 D 起含 `has_weight_fold`（`src/AI/neural_network/v3/registry/registry.cpp:280`）⇒ RuleSetVersion 随「规则是否带三源权重合成」变化，故**融合计划的 plan_hash 与未融合计划不可互换比较** |
| `materialize_bridges` | src/AI/neural_network/v3/compile/compile.cpp:337 | P4 只物化 IR.bridges 且数量必须相等——本文件不存在任何合成分支（C8） |
| `plan_topo` | src/AI/neural_network/v3/compile/compile.cpp:364 | 节点+桥的规范化 Kahn（字典序最小就绪集）；环 ⇒ V3C1002 |
| `derive_bitmap` | src/AI/neural_network/v3/compile/exec_plan.cpp:147 | P5 位图派生（详见 [bitmap.md](./bitmap.md)） |
| schedule | include/AI/neural_network/v3/compile/exec_plan.h:187 | P6 每节点宽度/块数，直接抄自 bitmap 条目，运行期零启发式 |
| `plan_memory` | src/AI/neural_network/v3/compile/compile.cpp:448 | P7 生命周期→槽/别名/峰值（详见 [memory_plan.md](./memory_plan.md)） |
| `PlanVariant` | include/AI/neural_network/v3/compile/exec_plan.h:32 | P8 train 变体写 `backward_order`（反向节点序），infer 为空；IR 无 mode 字段（C11） |
| `setup_table` | src/AI/neural_network/v3/compile/compile.cpp:576 | keyed factory：每 op_key 一个 lambda，lambda 内静态类型直调 setup——零 dynamic_cast（决策 19）；silu/upsample/concat 等与 v1 同款「无 setup」；**activation 的参数解析/实例化在 v3 侧工厂 `create_activation_op`（按 IR `type` 实例化 v1 ActivationOperator；leaky_relu 用 v3 局部轻量算子承载 `negative_slope`；非 leaky 带 slope / 未知 type ⇒ V3C1025）**，不调用 v1 ActivationOperator::setup（src/AI/neural_network/v3/compile/compile.cpp:612） |
| `post_check` | src/AI/neural_network/v3/compile/compile.cpp:656 | 后置校验：端口/拓扑/单输出/算子数/位图版本自检（C5） |

内置契约覆盖 op_key：conv2d / batch_norm / silu / max_pool2d / upsample / concat / c2f / sppf / detect_head / conv_bn_silu / dense / activation / dfl_anchor（常量节点，折叠后不进计划）。`activation` 的参数契约（哲学修复轮 M1）：`type`（string，relu/sigmoid/tanh/leaky_relu，缺省 relu）唯一决定数值语义；`negative_slope`（float64，可选）**仅 leaky_relu 生效**（由 v3 局部轻量算子承载；v1 的 leaky 斜率写死 0.01 且 C1 不可改）；非 leaky 携带 slope 或未知 type ⇒ V3C1025。`type` 声明 `snapshot_visible=false`（值随 IR params 进 ir_hash；不进 RuleSetVersion，保 plan_hash 基线）。P8 的变体语义（C11/C4）：**infer 变体的计划在编译末尾把算子置推理态（`set_training(false)`，src/AI/neural_network/v3/compile/compile.cpp:942）**，train 变体保持算子缺省训练态；解释器与执行器都只消费 plan、依赖该语义（BN 用 running 统计归一化，不用 batch 统计）。2026-12-12 修复轮注：	rain::compile_train 的前向计划是「先按 infer 变体编译、再派生 train 计划」，故它派生完计划后显式把前向算子 set_training(true) 反置回训练态（归属见 train.md §13.1）；本段只描述 compile() 自身的行为。同一段还把 IR 声明的 `running_mean`/`running_var` 注入 BN 算子（src/AI/neural_network/v3/compile/compile.cpp:991）；而后回填阶段 `bind_weights` 再从参照算子补搬 BN running 统计（这些统计不在 `parameters()` 槽内，只有 gamma/beta 是参数），保证 eval 计划的 BN 用真实统计而非缺省 0/1。**两来源优先级**：IR 参数槽注入（编译期）先发生，`bind_weights` / `bind_frontend_weights`（编译后）后发生并覆盖统计 —— 权重是 running 统计的事实来源，IR 只承载结构参数。IR 若声明统计，必须 `running_mean`/`running_var` **成对**且类型为 `vector<double>`，否则 V3C1018 确定性拒绝（不再静默保持缺省 0/1）。

## 5. 错误码

确定性前缀，测试按前缀断言：

| 前缀 | 码位 | 触发 |
|---|---|---|
| `V3C1001` | 1001 | 前置 IR 校验失败（携带完整 `ValidateReport`） |
| `V3C1002` | 1002 | 图含环（规范化 Kahn 未排出全部单元） |
| `V3C1003` / `V3C1004` | 1003/1004 | keyed factory 创建算子失败 / setup 失败 |
| `V3C1005` | 1005 | 桥的 bridge key 未注册 / 物化数量不一致 |
| `V3C1006` / `V3C1007` | 1006/1007 | 节点输出端口数 ≠ 1（T2 限制）/ 节点无输入端口 |
| `V3C1008` / `V3C1009` | 1008/1009 | 1008 三种触发（同一码位，不重编号）：① 计划无节点 ② `plan.outputs` 引用未知 value ③ 过滤已折叠 value 后 `plan.outputs` 为空；1009 后置拓扑校验失败 |
| `V3C1010` / `V3C1011` | 1010/1011 | 算子数与节点数不等 / 参数非有限或 IR 序列化失败 |
| `V3C1012` | 1012 | 节点与桥同名冲突 |
| `V3C1014` / `V3C1015` / `V3C1016` / `V3C1017` | 1014-1017 | 融合 validate 拒绝 / weight_transform 失败 / 轴置换非法 / 位图版本自检失败 |
| `V3C1018` | 1018 | BN running 统计注入失败：IR 的 `running_mean`/`running_var` 只声明其一、类型非 `vector<double>`、为空/长度不一致，或与 `num_features` 不符 |
| `V3C1019` / `V3C1020` | 1019/1020 | T3 JSON 前端解析/搬运失败 / ONNX 文件解析失败（见 [frontend_json.md](./frontend_json.md) / src/AI/neural_network/v3/frontend/onnx/frontend_onnx.cpp:365） |
| `V3C1021` / `V3C1022` | 1021/1022 | ONNX 识别失败（不支持形态/图输入形态/未识别节点清单，src/AI/neural_network/v3/frontend/onnx/frontend_onnx.cpp:251）/ 前端 IR 规范化失败或缺 onnx_expand 规则（src/AI/neural_network/v3/frontend/onnx/matcher.cpp:2149、src/AI/neural_network/v3/frontend/frontend.cpp:65） |
| `V3C1023` | 1023 | 任务配置 JSON 解析/应用失败：非对象、缺 `tasks[]`、缺字段、类型不符、文件打不开、head spec 应用失败（src/AI/neural_network/v3/frontend/json/task_config.cpp:86） |
| `V3C1024` | 1024 | `shared_state` 契约缺失：算子声明 `shared_state=true` 但未给 `shared_state_contract` 并发契约文本（注册期 src/AI/neural_network/v3/registry/registry.cpp 与编译期双重校验；哲学修复轮 R2，方案 §9.3） |
| `V3C1025` | 1025 | activation 参数契约非法：`type` 未知（支持 relu/sigmoid/tanh/leaky_relu）或非 leaky_relu 携带 `negative_slope`（哲学修复轮 M1；数值由 type 决定，不允许「声明了参数但不使用」） |
| `V3C1030` | 1030 | 导出：支持面外节点（如 nms；**复合算子 c2f/sppf/detect_head 自 T4-A/T4-B1/T4-B2 起全部展开为标准算子子图，不再走本码，导出件里没有 `com.mylib.v3` 节点**）/ IR 含 bridge / 图输入数 ≠ 1 / IR 无法 canonicalize / IR 无输出（src/AI/neural_network/v3/frontend/onnx/export_ir.cpp:342） |
| `V3C1031` | 1031 | 导出形状推导失败：输入维不足、输出维非正、节点输出无形状、复合算子缺结构参数（src/AI/neural_network/v3/frontend/onnx/export_ir.cpp:418） |
| `V3C1032` | 1032 | 导出缺权重包 / 权重槽数或元素数与结构不符 / 复合算子权重 initializer 形状与元素数不符（src/AI/neural_network/v3/frontend/onnx/export_ir.cpp:651） |
| `V3C1033` | 1033 | 导出写盘失败（自研 writer 报错；src/AI/neural_network/v3/frontend/onnx/export_ir.cpp:802） |
| `V3T1001` / `V3T1002` / `V3T1003` / `V3T1004` / `V3T1005` / `V3T1006` | 多任务 head spec | 参数缺失/类型错（src/AI/neural_network/v3/ir/multitask.cpp:56）、类别→物种映射非法（:197）、作物声明关键点（:166）、kpt 任务无关键点通道（:415）、分支节点缺失/种类不符（:388）、num_classes/reg_max/embed_dim 非法（:143） |
| `V3L1001`-`V3L1008` | lowering | 重名 / 参数类型不可迁移 / 无算子 / 无源 / 非算子引用 / 无法确定输出 / 端口超限 / 端口重复 |
| `V3W1001` / `V3W1002` / `V3W1003` / `V3W1004` | 回填 | 源缺同名算子（src/AI/neural_network/v3/frontend/weight_bind.cpp:112）/ 参数个数不等（:199）/ 张量形状或元素数不符（:216）/ 轴置换非法（:227）；**T9 起 `compile::bind_weights`（v1 算子表路线）同样使用该四码**（src/AI/neural_network/v3/compile/weight_layout.cpp:132） |
| `V3W1005` | 回填（T9 融合） | 融合 plan 未提供注册表 / 规则无 `weight_fold` / 三源权重合成被拒绝（src/AI/neural_network/v3/compile/weight_layout.cpp:167；前端路线同码见 [parity.md](./parity.md) §7.2） |

## 6. 完整示例

```cpp
#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/compile/weight_layout.h"
#include "AI/neural_network/v3/run/interpreter.h"

namespace v3c = AI::neural_network::v3::compile;

// 1) 注册表：内置算子契约（幂等）；融合规则按需另登记（决定是否折叠）
v3::registry::Registry reg;
v3c::ensure_builtin_registered(reg);

// 2) 前端（T2 过渡件；T3 接管 JSON/ONNX）
auto ir = v3c::lower_network_config(cfg);

// 3) 编译：显式预算保证跨进程 plan_hash 稳定
v3c::CompileOptions opts;
opts.thread_budget = 4;
auto plan = v3c::compile(ir.value(), reg, opts);

// 4) 权重回填（按算子名，与计划拓扑序解耦）
v3c::bind_weights(plan.value(), src_names, src_ops);

// 5) 执行：解释器只读消费 plan
v3::run::Interpreter interp(plan.value());
auto out = interp.forward({input});
```

## 7. 测试与取证

| 用例 | 位置 | 覆盖 |
|---|---|---|
| `constant_fold_identity_bn` | tests/ai/neural_network/v3/test_compile_passes.cpp:326 | P1：eps 缺省 / 1e-5 / 1e-6 均不折叠，eps=0（double）折叠，非恒等不折叠；**T9**：int64 形态 eps 被 `batch_norm.eps` 的 float64 schema 确定性拒绝（V3C1001/param_type_mismatch），不再按 0 折叠 |
| `identity_bn_eps_fold_bitwise` | tests/ai/neural_network/v3/test_compile_passes.cpp:440 | P1 位级取证（eval 口径）：BN `training()==false`、running 统计=IR 声明值；eps=1e-5 保留 vs eps=0 折叠，解释器双跑 memcmp ≠ 0 且相对差 < 1e-4（≈5e-6），折叠臂=输入位级 |
| `constant_fold_dfl_anchor_inlined` | tests/ai/neural_network/v3/test_compile_passes.cpp:640 | DFL anchor 内联 + 端口重编号 |
| `fusion_only_from_registry` | tests/ai/neural_network/v3/test_compile_passes.cpp:675 | 质量门 5：同 IR 两个注册表 + `enable_fusion=true` ⇒ 两种图（T9 前置 D 的显式开关契约） |
| `bridge_explicit_no_implicit` | tests/ai/neural_network/v3/test_compile_passes.cpp:728 | C8 显式桥物化、零合成 |
| `bitmap_budget_and_rebuild` | tests/ai/neural_network/v3/test_compile_passes.cpp:773 | P5/P6 预算区分 + 删除重建 |
| `memory_plan_lifecycle_and_alias` | tests/ai/neural_network/v3/test_compile_passes.cpp:823 | P7 生命周期/别名/峰值/动态槽 |
| `variant_infer_train_distinct` | tests/ai/neural_network/v3/test_compile_passes.cpp:909 | P8 变体可区分：断言 infer/train 的 plan_hash 不同、train 的 backward_order 非空、cache_key 三元组固定；**「infer 置 eval」由 P8 代码与 `identity_bn_eps_fold_bitwise` 的 BN training()==false 断言覆盖**，本用例未重复断言算子态 |
| `weight_reorder_bitwise` | tests/ai/neural_network/v3/test_compile_passes.cpp:950 | P2 逐位：恒等 memcmp==0 + 非恒等金标转置 |
| `prevalidate_rejects_unknown_op` | tests/ai/neural_network/v3/test_compile_passes.cpp:1089 | 前置闸门 V3C1001 |
| `bn_running_nondefault_bind_backfill` | tests/ai/neural_network/v3/test_compile_passes.cpp:1106 | T2 前置 (a)：非缺省 BN running（0.2/1.1）由 `bind_weights` 回填并覆盖计划缺省 0/1（逐字节 memcmp） |
| `rebuild_same_hash` | tests/ai/neural_network/v3/test_plan_repro.cpp:160 | 删缓存重建 + 文本回解析同 hash（C3/C12） |
| `cross_process_plan_hash` | tests/ai/neural_network/v3/test_plan_repro.cpp:314 | 跨进程三方同 hash（`--emit-plan-hash` 子进程自写结果文件） |
| `office_v1_vs_v3_interpreter_memcmp` | tests/ai/neural_network/v3/test_interpreter_vs_v1.cpp:124 | 质量门 1：office @96/@160/@640 位级对拍 |

> P8 的「infer ⇒ eval」代码实现在 src/AI/neural_network/v3/compile/compile.cpp:942（`set_training(false)` 循环），`variant_infer_train_distinct` 只断言变体间 hash/backward_order/cache_key 可区分。

实测（2026-11-14，t2_v3_logs/）：`test_compile_passes` 11/11（T3 新增非缺省 BN running 回填用例）、`test_plan_repro` 4/4、`test_interpreter_vs_v1` 1/1（TOTAL memcmp_fail=0 elems=1312416）；ctest 三测通过（`test_compile_passes` / `test_plan_repro` / `test_interpreter_vs_v1`），另有 t9 定向回归 `test_parallel_inference` 直跑 15/15 PASSED（memcmp_fail=0 elems=204800）。

## 8. 范围与边界

T2 只交付「编译管线 + ExecPlan + 参考解释器」的结构与确定性；下列四条是明确的范围边界，后续任务接管（不属 T2 质量门失败项）：

| 边界 | T2 当前行为 | 归属 |
|---|---|---|
| 融合后的数值/位级等价 | 融合 pass 只验结构（节点数、链首输入接管、中间 value 清除、plan_hash 可区分）；`conv_bn_silu` vs conv+bn+silu 三连的数值等价**不属 T2 验收** | **T9 已交付**（[parity.md](./parity.md) §6：C2 显式例外 = 良态 `max_abs≤2e-5` 且 `max ULP≤8` + 抵消绝对差门 + 恒等 BN 逐字节；整网口径 §7.3）。`bind_weights` 融合载权同轮打通（本文 §2.3/§5）。**整网口径**：融合 vs 未融合 CPU 对拍**当前批 = `1.90735e-05`**（T9 批实测，恰好 ≤2e-5）；**历史批曾 ≈ `3.81e-5`**（差异元素 60558 口径，T6 BN 循环重写之前的批次值）——两批**跨批不可相减**。两种读数都按「挂账 + 单次豁免」登记（依据与适用范围见 [parity.md](./parity.md) §9.4、[acceptance.md](./acceptance.md) §7）；豁免**只适用整网档**，**逐算子档仍要求位级**（执行器对解释器仍 `memcmp==0`）。**不构成**整网门，也不放宽 C2 单组门 |
| 解释器执行 `plan.bridges` | T2 参考解释器只执行 `plan.nodes`，**不执行 `plan.bridges`**：桥只物化进计划并登记生命周期，不产生产物值 | T4 执行器接管桥的执行语义；此时执行含桥的图会得到**未定义结果**，或在后置校验处暴露 |
| 多 detect / 多叶输出的收集序 | 计划节点序与 outputs 收集序用 v3 规范化 Kahn（就绪集取字典序最小，src/AI/neural_network/v3/compile/lower.cpp:568 调用；detect/叶收集见 src/AI/neural_network/v3/compile/lower.cpp:589）；V1 `forward_dag` 按 `operator_names` 序收集，而该序来自 DAGBuilder 的 FIFO Kahn（`std::queue`，src/AI/neural_network/runtime/dag_builder.cpp:397）。**单 detect/单叶无差；多 detect / 多叶时两序可能不同**：V1/V3 按位置 memcmp 会大声失败（不是静默错误），但下游若按位置取 head 会错配 | **T5 前必须解决**：outputs 按名字配对，或复刻 FIFO Kahn |
| DFL anchor 的数值消费 | P1 内联只把常量写进唯一消费者的 `params["dfl_anchor"]`（src/AI/neural_network/v3/compile/compile.cpp:196）；DetectHeadOperator 目前不读该键（算子目录 grep 零命中）⇒ **T2 仅结构落位**，该参数是死数据 | T5/T6 同步算子消费方，或改走 IR 常量；T3 起依赖该键前必须先落地消费方 |

补充：T2 解释器不执行桥、融合位级等价属 T9 的同一口径也记在 [exec_plan.md](./exec_plan.md) §9。
