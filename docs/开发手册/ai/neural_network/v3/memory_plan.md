# v3/memory_plan

> 模块文件：include/AI/neural_network/v3/compile/exec_plan.h（`MemorySlot` / `MemoryPlan` 字段）；实现 src/AI/neural_network/v3/compile/compile.cpp（`plan_memory` 生命周期分析与槽分配，编译期 P7 段）
> 职责：编译期内存计划——生命周期（first/last step）→ arena 槽 / 同尺寸别名 / 峰值核算 / 动态轴登记，全整数、确定性、执行期只消费。
> 交叉链接：[compile.md](./compile.md)、[exec_plan.md](./exec_plan.md)、[bitmap.md](./bitmap.md)、[ir.md](./ir.md)
> 命名空间：`AI::neural_network::v3`
> 构建目标：`mylib_ai_neural_network_v3`

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 类型定义](#2-类型定义)
- [3. 生命周期与槽分配算法](#3-生命周期与槽分配算法)
- [4. 峰值、别名与动态轴](#4-峰值别名与动态轴)
- [5. API 参考](#5-api-参考)
- [6. 完整示例](#6-完整示例)
- [7. 测试与取证](#7-测试与取证)

## 1. 模块定位

方案 §2 基线：v1 的 Tensor 自持缓冲、无图级内存计划；V3 把生命周期分析前移到编译期（C5 编译期重活），执行侧（T2 解释器、T4 执行器）只读计划。T2 口径：

| 要素 | T2 行为 | 后续任务 |
|---|---|---|
| 生命周期 | 步 = 节点下标；图输入 first_step = -1 | T4 执行器按步分配 |
| arena 槽 | 同尺寸 + 生命周期不重叠 ⇒ 复用（别名） | T4 消费 |
| 峰值/预算 | `peak_bytes` / `arena_bytes` 核算 | 可观测字段候选（C16） |
| 动态轴 | 符号维（-1/空形状）⇒ `dynamic=true`、size 0、独立槽 | 执行期分配（方案 §2 允许的唯一例外） |
| 梯度缓冲 | 不做 | T7 train 变体扩展 |

## 2. 类型定义

| 类型/字段 | 定义位置 | 含义 |
|---|---|---|
| `MemorySlot` | include/AI/neural_network/v3/compile/exec_plan.h:100 | 每 value 一条记录（按 value 名升序） |
| `size_bytes` | include/AI/neural_network/v3/compile/exec_plan.h:103 | 已知尺寸字节数；未知 = 0 且 dynamic |
| `dynamic` | include/AI/neural_network/v3/compile/exec_plan.h:104 | 动态轴标记（执行期分配） |
| `first_step` | include/AI/neural_network/v3/compile/exec_plan.h:105 | 定义步 = 生产者节点下标；图输入 = -1 |
| `last_step` | include/AI/neural_network/v3/compile/exec_plan.h:106 | 最后使用步 = 末端消费者下标（输出值 = 末步） |
| `MemoryPlan` | include/AI/neural_network/v3/compile/exec_plan.h:109 | slots[] / aliases[] / peak / arena 聚合 |
| `aliases` | include/AI/neural_network/v3/compile/exec_plan.h:111 | 复用同一槽的 (value, slot) 记录 |
| `peak_bytes` | include/AI/neural_network/v3/compile/exec_plan.h:112 | 已知尺寸值的最大同时存活字节 |
| `arena_bytes` | include/AI/neural_network/v3/compile/exec_plan.h:113 | 槽尺寸之和（动态槽按 0 计） |

## 3. 生命周期与槽分配算法

实现 src/AI/neural_network/v3/compile/compile.cpp:447 的 `plan_memory`，五步、全整数：

1. **步位**：`step_of[node] = 计划节点下标`；节点产出值 first_step = 该下标；图输入（producer 为空）= -1；桥产出值（不进 nodes）落到首个消费者步。
2. **末用**：last_step = 消费者下标最大值；无消费者（图输出）= 计划末步；`last < first` 时收敛到 first。
3. **尺寸**：`value_bytes`（src/AI/neural_network/v3/compile/compile.cpp:421）= 各维乘积 × `dtype_bytes`（src/AI/neural_network/v3/compile/compile.cpp:424，f32=4/f16=2/i32=4/i64=8/u8=1/boolean=1）；任一维 < 0 或形状为空 ⇒ 未知（-1）。
4. **分配序**：按 (first_step, value 名) 升序——同步长时按名定序，跨进程确定。
5. **槽选择**：已知尺寸值优先复用「同尺寸且 `occupied_until < first_step`」的最低槽号；无则开新槽。动态值恒开独立槽（不参与复用与核算）。

## 4. 峰值、别名与动态轴

- **峰值**：对 step ∈ [-1, N-1] 逐步累加存活已知尺寸值取最大（src/AI/neural_network/v3/compile/compile.cpp:531 起）。
- **别名**：复用发生时登记 `aliases`——同槽即别名，槽尺寸 = 占用者同尺寸（构造保证），故 `arena_bytes ≥ peak_bytes` 恒成立。
- **别名安全边界（2026-11-15 T4 修复轮补记）**：编译期的复用条件只是**步号**不重叠（`occupied_until < first_step`），它保证「前占用者的最后使用步在数值上早于新生产者的定义步」，但**不保证**执行序不重叠——独立分支节点可以合法地取到更大的步号并与之并行执行。因此执行器 `Session::init` 对每条别名做**依赖可达性校验**（新生产者必须传递依赖前一占用者最后消费者，否则 `V3R1014` 拒绝，见 [executor.md](./executor.md) §6/§9）。office 单链图全部别名通过；T5 多分支图上线前必须由编译 pass 同步保证别名只在依赖路径上复用（或引入读者计数），不能只依赖本条步号规则。
- **动态轴**：`dynamic=true` 的值不计入 peak/arena（按 0 计），执行期分配——这是方案 §2「执行期不自行分配（除动态轴）」的登记面。
- **确定性**：算法只依赖计划结构与整数 ⇒ 同 IR 同预算重建逐字段一致（编译两次 plan_hash 相等即含内存计划）。

## 5. API 参考

`plan_memory` 是编译管线 P7 的内部段（src/AI/neural_network/v3/compile/compile.cpp:447），经 `compile()` 填充 `ExecPlan::memory`；执行侧只读 `plan.memory` 字段（include/AI/neural_network/v3/compile/exec_plan.h:109）。尺寸口径复用 IR value 的 `shape`/`dtype`（见 [ir.md](./ir.md)），lowering 未做形状传播时全部按动态登记（T3 前端补齐形状）。

## 6. 完整示例

```cpp
const MemoryPlan& m = plan.memory;
for (const auto& s : m.slots) {           // 每 value 一条
    std::cout << s.value << " step[" << s.first_step << "," << s.last_step
              << "] " << s.size_bytes << "B"
              << (s.dynamic ? " dynamic" : "") << " slot=" << s.slot << "\n";
}
for (const auto& [v, slot] : m.aliases) { // 同槽别名
    std::cout << v << " -> slot " << slot << "\n";
}
std::cout << "peak=" << m.peak_bytes << " arena=" << m.arena_bytes << "\n";
```

## 7. 测试与取证

| 用例 | 位置 | 覆盖 |
|---|---|---|
| `memory_plan_lifecycle_and_alias` | tests/ai/neural_network/v3/test_compile_passes.cpp:823 | 具体形状链：first/last 步位、192/512/1024B 尺寸、4 记录 3 槽、v3 复用 v1 槽、peak=1536 arena=1728、动态中段 peak=704、编译两次同 hash |
| `rebuild_same_hash` | tests/ai/neural_network/v3/test_plan_repro.cpp:160 | 内存计划入 plan_hash：重建逐字段一致 |

实测（t2_v3_logs/test_compile_passes.out）：`[memory] slots=4 peak=1536 arena=1728` 与 `[memory] dynamic mid: peak=704 arena=704`。
