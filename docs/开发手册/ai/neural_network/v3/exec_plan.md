# v3/exec_plan

> 模块文件：include/AI/neural_network/v3/compile/exec_plan.h（结构与 API 声明）；实现 src/AI/neural_network/v3/compile/exec_plan.cpp（规范化序列化 / plan_hash / 缓存键 / 位图派生）
> 职责：ExecPlan——编译产物的唯一形态。节点执行序、位图、调度、内存计划、train|infer 变体与权重承载都在这里；plan_hash 只覆盖确定性结构字段。
> 交叉链接：[compile.md](./compile.md)、[bitmap.md](./bitmap.md)、[memory_plan.md](./memory_plan.md)、[ir.md](./ir.md)、[../README.md](../README.md)
> 命名空间：`AI::neural_network::v3`
> 构建目标：`mylib_ai_neural_network_v3`

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 类型定义](#2-类型定义)
- [3. API 参考](#3-api-参考)
- [4. 规范化与 hash 规则](#4-规范化与-hash-规则)
- [5. 缓存键与变体口径](#5-缓存键与变体口径)
- [6. 完整示例](#6-完整示例)
- [7. 参考解释器](#7-参考解释器)
- [8. 测试与取证](#8-测试与取证)
- [9. 范围与边界](#9-范围与边界)

## 1. 模块定位

ExecPlan 是编译器与执行器之间的唯一契约（方案 §0/§6 T2）：

| 能力 | 归属 | 说明 |
|---|---|---|
| 结构（节点/值/桥/输出/输入序） | 本模块 | 执行序 = `nodes` 向量序（规范化 Kahn） |
| 位图 | [bitmap.md](./bitmap.md) | `Bitmap` 字段 + `derive_bitmap` 派生 API 也在本头声明 |
| 调度 | 本模块 | `schedule[]` 与 bitmap 条目逐条一致，运行期零启发式 |
| 内存计划 | [memory_plan.md](./memory_plan.md) | `MemoryPlan` 字段在本结构内 |
| plan_hash / 缓存键 | 本模块 | C12：只覆盖确定性字段，权重字节不入 hash |
| 权重承载 | 本模块 | `operators[]` 与 nodes 等长；bind_weights 回填，**不参与序列化** |

## 2. 类型定义

### 2.1 计划节点与桥

| 类型 | 定义位置 | 关键字段 |
|---|---|---|
| `PlanNode` | include/AI/neural_network/v3/compile/exec_plan.h:37 | name / op_key / version / inputs / outputs / params / `weight_axis_perm`（P2 声明布局） |
| `PlanBridge` | include/AI/neural_network/v3/compile/exec_plan.h:64 | name / bridge_key / input / output / params —— 只从 IR 物化（C8） |
| `PlanVariant` | include/AI/neural_network/v3/compile/exec_plan.h:32 | infer / train（C11 编译变体；IR 无 mode 字段） |

### 2.2 位图与调度

| 类型 | 定义位置 | 关键字段 |
|---|---|---|
| `Bitmap` | include/AI/neural_network/v3/compile/exec_plan.h:137 | thread_budget / entries[] / version（含预算的 FNV-1a64） |
| `ScheduleEntry` | include/AI/neural_network/v3/compile/exec_plan.h:144 | node / blocks / width / cost（整数） |

### 2.3 内存计划

| 类型 | 定义位置 | 关键字段 |
|---|---|---|
| `MemorySlot` | include/AI/neural_network/v3/compile/exec_plan.h:152 | slot / value / size_bytes / dynamic / first_step / last_step（每 value 一条） |
| `MemoryPlan` | include/AI/neural_network/v3/compile/exec_plan.h:161 | slots[] / aliases[] / peak_bytes / arena_bytes（详见 [memory_plan.md](./memory_plan.md)） |

### 2.4 ExecPlan 顶层

| 字段 | 定义位置 | 含义 |
|---|---|---|
| `ExecPlan` | include/AI/neural_network/v3/compile/exec_plan.h:169 | 计划顶层结构 |
| `nodes` | include/AI/neural_network/v3/compile/exec_plan.h:176 | 执行序（向量序 = 执行序） |
| `values` | include/AI/neural_network/v3/compile/exec_plan.h:177 | 图值（canonical 按名排序） |
| `input_values` | include/AI/neural_network/v3/compile/exec_plan.h:184 | 图输入 value 名（输入张量 i ↔ 此序；lowering 保证 = V1 源序） |
| `outputs` | include/AI/neural_network/v3/compile/exec_plan.h:183 | 输出 value 收集序（镜像 V1 forward_dag） |
| `backward_order` | include/AI/neural_network/v3/compile/exec_plan.h:189 | train 变体反向序；infer = 空 |
| `operators` | include/AI/neural_network/v3/compile/exec_plan.h:193 | 算子实例（与 nodes 等长；**不入 plan_hash**） |

## 3. API 参考

| 函数 | 定义位置 | 说明 |
|---|---|---|
| `ExecPlan::canonical_json` | src/AI/neural_network/v3/compile/exec_plan.cpp:189 | 确定性结构文本：无权重、无指针、无时间戳 |
| `ExecPlan::plan_hash` | src/AI/neural_network/v3/compile/exec_plan.cpp:320 | `fnv1a64_hex(canonical_json())`，16 位小写 hex |
| `ExecPlan::cache_key` | src/AI/neural_network/v3/compile/exec_plan.cpp:326 | `ir_hash\|rule_set_version\|bitmap_version` 三元组（C12） |
| `derive_bitmap` | src/AI/neural_network/v3/compile/exec_plan.cpp:147 | 位图派生（C10 删除重建；详见 [bitmap.md](./bitmap.md)） |
| `bitmap_version_of` | src/AI/neural_network/v3/compile/exec_plan.cpp:178 | 位图版本文本（含 thread_budget） |

## 4. 规范化与 hash 规则

`canonical_json()` 输出满足（C12，与 IR dump 同哲学）：

1. **节点保序**：`nodes` 按执行序写出（语义字段）；`values` / `bridges` 按名升序。
2. **参数显式标签**：`{"t":"i64","v":...}` 等，与 IR 序列化同风格，往返无歧义。
3. **排除权重**：`operators[]`（算子实例与参数字节）不进文本——权重由 `bind_weights` 编译后回填，改权重不改 plan_hash。
4. **无污染**：无时间戳、无指针（文本出现 `0x` 即缺陷）；nlohmann 对象按键有序。
5. **位图/调度/内存全整数**：成本、块数、字节、步数均为整数 ⇒ 跨进程无浮点漂移。

## 5. 缓存键与变体口径

- **缓存键三元组**：`cache_key() = ir_hash | rule_set_version | bitmap_version`——同 IR、同规则集、同位图版本 ⇒ 同键（C12）；任一段变化 ⇒ 键变化 ⇒ 缓存失效重编译。
- **变体不进缓存键**：train/infer 由 `variant` 字段与 `plan_hash` 区分（C11），缓存键保持方案原文的三元组口径。
- **infer 计划 ⇒ 推理态（eval）**：infer 变体的计划在编译末尾把算子置推理态（`set_training(false)`，src/AI/neural_network/v3/compile/compile.cpp:942），train 变体保持训练态；解释器与执行器都只消费 plan、依赖该语义（BN 用 running 统计归一化，而非 batch 统计）。
- **预算进位图版本**：`bitmap.version` 哈希含 `thread_budget` ⇒ 不同预算必产不同 `bitmap_version`，进而 `plan_hash` 可区分（C10）。

## 6. 完整示例

```cpp
const ExecPlan plan = /* compile 产物 */;
std::cout << plan.plan_hash()   << "\n"   // 结构 hash（不含权重）
          << plan.cache_key()   << "\n"   // ir|rule|bitmap 三元组
          << plan.bitmap_version << "\n"  // 位图版本（含预算）
          << plan.canonical_json();       // 取证用结构文本
```

## 7. 参考解释器

`AI::neural_network::v3::run::Interpreter`（include/AI/neural_network/v3/run/interpreter.h:24）只消费 const ExecPlan&：

| 方法 | 定义位置 | 语义 |
|---|---|---|
| `Interpreter(plan)` | include/AI/neural_network/v3/run/interpreter.h:27 | 只借用，不拷贝不修改（plan 只读，C5） |
| `forward(inputs)` | include/AI/neural_network/v3/run/interpreter.h:35 | 输入→值槽→按 nodes 序顺序执行→按 outputs 收集 |
| `plan()` | include/AI/neural_network/v3/run/interpreter.h:37 | 只读访问 |

执行语义与 V1 `execute_dag_forward_` 逐条对应（实现 src/AI/neural_network/v3/run/interpreter.cpp:21）：取入按端口字典序（零填充 ⇒ = V1 的 input_index 升序、-1 稳定排后）；单输入 `forward`、多输入 `forward_multi`（基类缺省 = `forward(inputs[0])`）；不引用 v1 图构建器/算子内调度器，执行期无外部模型格式解析（C4/C5）。

T2 参考解释器**不执行 `plan.bridges`**（桥只物化与登记生命周期，执行语义属 T4）；该边界与融合数值等价边界见 §9。

## 8. 测试与取证

| 用例 | 位置 | 覆盖 |
|---|---|---|
| `rebuild_same_hash` | tests/ai/neural_network/v3/test_plan_repro.cpp:160 | 同 IR 双编译 + 文本回解析同 hash |
| `budget_distinguishes_bitmap` | tests/ai/neural_network/v3/test_plan_repro.cpp:242 | 预算 3 vs 7：bitmap_version/plan_hash/cache_key 全区分 |
| `ruleset_version_invalidates_cache_key` | tests/ai/neural_network/v3/test_plan_repro.cpp:282 | 规则集版本变化 ⇒ 缓存键失效 |
| `cross_process_plan_hash` | tests/ai/neural_network/v3/test_plan_repro.cpp:314 | 跨进程三方同 hash（子进程 `--emit-plan-hash` 自写结果文件） |
| `office_v1_vs_v3_interpreter_memcmp` | tests/ai/neural_network/v3/test_interpreter_vs_v1.cpp:124 | 解释器 vs V1 位级 + 前向后 plan_hash 不变（只读） |

实测：`cross_process_plan_hash` 输出 `parent=17f387ea6a97dfd0 child1=17f387ea6a97dfd0 child2=17f387ea6a97dfd0`（t2_v3_logs/test_plan_repro.out）。

## 9. 范围与边界

T2 的 ExecPlan 与参考解释器有两条明确边界（不属 T2 质量门失败项）：

1. **融合后的数值/位级等价不在 T2 验收范围**：T2 只验结构与「规则只改注册表」——融合由注册表驱动、融合节点结构正确、plan_hash 可区分；`conv_bn_silu` vs conv+bn+silu 三连的逐位一致属 T9 对拍框架（T9 门「conv_bn_silu vs 三连位级一致」）。T2 的 office 位级门走的是无融合规则的 37 节点图。
2. **T2 参考解释器不执行 `plan.bridges`**：桥只物化进计划并登记生命周期（`PlanBridge` 字段与规范文本可见），执行语义属 T4 执行器。此时执行含桥的图会得到**未定义结果**，或在后置校验处暴露（post_check 对桥产物的 producer 只跳过步序检查，但解释器不会产出该值；见 [compile.md](./compile.md) §8）。
3. **成本模型是按 op_key 硬编码、不在注册表（T9 哲学轮 R3 / T12 标注）**：`node_cost`（src/AI/neural_network/v3/compile/exec_plan.cpp:96）对已知 op_key 走分支公式，**其余一律 512 缺省成本**；`OperatorDesc` / `BlockBitmapRule` 没有成本入口。⇒ 新算子不加分支就落 512（只影响 blocks/width 与调度，不影响数值与语义；成本是 `bitmap.version` 的输入，改公式会改 hash 基线）。详见 [bitmap.md](./bitmap.md) §3。

## 10. T4 并行执行器（本计划的消费者）

`AI::neural_network::v3::run::Session`（`class Session`，include/AI/neural_network/v3/run/executor.h:167）只消费 `const ExecPlan&`：节点执行序取 `nodes` 向量序，每节点块数取 `schedule[i].blocks`（执行期不再算宽度），每帧缓冲取 `memory.slots`（同槽即别名），输出取 `outputs`。块任务按节点派发到库统一线程池（`runtime::get_pool()`），提交后立即返回（不占线程等自己的子任务）；节点完成回调只递减消费者依赖并推入就绪队列（src/AI/neural_network/v3/run/executor.cpp:1361），不递归执行下游。`plan` 在执行期只读，`plan_hash` 不因执行而变化。详见 [executor.md](./executor.md)。
