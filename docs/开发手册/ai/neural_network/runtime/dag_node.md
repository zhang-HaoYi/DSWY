# dag_node

> 模块文件：include/AI/neural_network/runtime/dag_node.h（声明）+ src/AI/neural_network/runtime/dag_node.cpp（实现）
> 职责：DAG 执行引擎的节点抽象，承载准备函数、子任务函数、依赖索引与调度权重。
> 交叉链接：[../README.md](../README.md)、[dag_builder.md](./dag_builder.md)、[runtime_scheduler.md](./runtime_scheduler.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

DAGNode 是纯数据加轻量设置接口的节点对象，被 [dag_builder.md](./dag_builder.md) 组装、被 [runtime_scheduler.md](./runtime_scheduler.md) 消费。它不执行任何计算，也不校验函数指针是否为空。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 节点数据与设置接口 | 本模块 | 函数、子任务数、权重、依赖 |
| 图组装 | [dag_builder.md](./dag_builder.md) | 决定依赖结构与节点内容 |
| 调度与执行 | [runtime_scheduler.md](./runtime_scheduler.md) | 按权重与依赖调度 prepare/subtask |

设计要点：

1. 两段执行模型：`prepare_fn` 在 inter-op 阶段同步执行，`subtask_fn` 在 intra-op 阶段被并行调用。
2. 禁止拷贝、允许移动，节点可以放进容器但不能共享复制。
3. 本模块不用 `mylib::result`，所有 setter 无返回值，非法输入静默忽略或照单全收。
4. `weight` 越大越优先，默认 1；`num_subtasks` 默认 0。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/runtime/dag_node.h"
```

头文件内部引入树：

```text
dag_node.h
└── #include <cstdint> <functional> <vector>
```

头文件对 `Tensor` 只有前向声明（`class Tensor;`），不依赖张量实现。实现文件只引入自身头文件。链接目标：静态库 `mylib_ai_neural_network`。

## 3. 类型定义

`DAGNode` 的成员：

| 成员 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| prepare_fn_ | `std::function<void(int)>` | 空 | 准备函数，入参为节点索引 |
| subtask_fn_ | `std::function<void(int, int)>` | 空 | 子任务函数，入参为子任务 id 与总数 |
| num_subtasks_ | int | 0 | 子任务数量 |
| weight_ | int | 1 | 调度权重，越大越优先 |
| dependencies_ | `std::vector<int>` | 空 | 依赖节点索引列表 |

## 4. API 参考

### 4.1 构造与移动

```cpp
DAGNode();
~DAGNode() = default;
DAGNode(const DAGNode&) = delete;
DAGNode& operator=(const DAGNode&) = delete;
DAGNode(DAGNode&&) = default;
DAGNode& operator=(DAGNode&&) = default;
```

默认构造把 `num_subtasks_` 置 0、`weight_` 置 1。拷贝构造与拷贝赋值被删除，移动构造与移动赋值默认生成。无失败分支。

### 4.2 set_prepare_fn

```cpp
void set_prepare_fn(std::function<void(int)> fn);
```

| 参数 | 说明 |
|---|---|
| fn | `void(int node_index)` 形状的准备函数，可传空 function |

入参移动到成员，覆盖旧值。空函数不报错，执行侧调用前需自行判空。

### 4.3 set_subtask_fn

```cpp
void set_subtask_fn(std::function<void(int, int)> fn);
```

| 参数 | 说明 |
|---|---|
| fn | `void(int subtask_id, int total_subtasks)` 形状的子任务函数 |

入参移动到成员，覆盖旧值。空函数不报错。

### 4.4 set_num_subtasks

```cpp
void set_num_subtasks(int num);
```

| 参数 | 说明 |
|---|---|
| num | 子任务数量 |

直接赋值，负数与 0 都照单全收，不做校验。

> **T4a（2026-11-02）起 `num_subtasks` 的消费方（重要）**：
> - **V1 / 训练链**（`RuntimeScheduler`）：仍按「子任务 → 池任务」解释（`submit_node` 按 `num_subtasks` 分发 intra-op 子任务）；`DAGBuilder` 缺省**不声明**（恒 0），行为不变。
> - **V2 推理**（`ParallelInferenceEngine`）：`DAGBuilder::BuildOptions::declare_intraop_subtasks=true` 时由 builder 声明（含 GEMM 的算子 = 并行宽度上限，其余 0），V2 帧执行器把它作为**线程局部 intra-op 提示**包住该节点 `forward`，由 `core::gemm()` → `gemm_mt` 按 **M 行块**消费（位级等价单线程）。语义与「子任务函数」不同：V2 不按 `subtask_fn` 切分，而是让算子内部的 GEMM 自己切块。
> 详见 [gemm.md](../core/gemm.md) §4.6.1、[parallel_inference_engine.md](../inference/parallel_inference_engine.md) §4、[dag_builder.md](./dag_builder.md) §4.1。

### 4.5 set_subtasks_by_bitmap

```cpp
int set_subtasks_by_bitmap(uint64_t bitmap);
```

| 参数 | 说明 |
|---|---|
| bitmap | 每个置位 bit 代表一个活跃子任务 |

返回值：置位 bit 数（popcount），同时写入 `num_subtasks_`。

处理流程（与实现一致）：Brian Kernighan popcount，循环 `b &= b - 1` 清除最低位 1 并计数，直到 b 为 0。

| bitmap | 返回值 | num_subtasks_ |
|---|---|---|
| 0 | 0 | 0 |
| 0b1011 | 3 | 3 |
| UINT64_MAX | 64 | 64 |

### 4.6 set_weight

```cpp
void set_weight(int weight);
```

直接赋值，负权重合法（会排在低优先级），无校验。

### 4.7 add_dependency

```cpp
void add_dependency(int node_index);
```

| 参数 | 说明 |
|---|---|
| node_index | 依赖节点索引 |

> ⚠️ 负索引被静默忽略（直接 return，不进列表）。非负索引追加进列表，重复索引不去重，也不校验索引是否越界。

### 4.8 只读访问器

```cpp
const std::function<void(int)>& prepare_fn() const;
const std::function<void(int, int)>& subtask_fn() const;
int num_subtasks() const;
int weight() const;
const std::vector<int>& dependencies() const;
```

全部直接返回成员引用或值，无失败分支。

## 5. 行为详解

### 5.1 容错语义汇总

| 输入 | 行为 |
|---|---|
| 空 function | 存进去，执行侧自行判空 |
| `set_num_subtasks(-1)` | 照单全收 |
| `set_weight(-5)` | 照单全收，调度时低优先级 |
| `add_dependency(-1)` | 静默忽略 |
| `add_dependency` 重复索引 | 重复存储 |
| `set_subtasks_by_bitmap(0)` | 返回 0，子任务数清零 |

### 5.2 并发与生命周期

DAGNode 自身没有任何锁。构建期（dag_builder 写、scheduler 读）应串行；执行期若要并行访问同一节点，由调度器保证只读或互斥。移动后源对象处于默认可析构状态（function 为空、容器为空）。

### 5.3 与调度器的契约

| 字段 | 调度器用法 |
|---|---|
| dependencies | 依赖满足后才入 ready 队列 |
| weight | ready 队列排序依据，越大越先执行 |
| prepare_fn | inter-op 阶段同步调用，入参 node_index |
| subtask_fn | intra-op 阶段并行调用，入参 (subtask_id, total_subtasks) |
| num_subtasks | intra-op 并行度，0 表示没有子任务 |

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 构造一个带依赖的节点

```cpp
#include "AI/neural_network/runtime/dag_node.h"

using AI::neural_network::runtime::DAGNode;

int main() {
    DAGNode node;
    node.set_weight(10);
    node.set_prepare_fn([](int node_index) { (void)node_index; });
    node.set_subtask_fn([](int id, int total) { (void)id; (void)total; });
    node.set_num_subtasks(4);          // 静态配置
    node.add_dependency(0);            // 依赖节点 0
    node.add_dependency(1);            // 依赖节点 1
    node.add_dependency(-1);           // 静默忽略

    return node.dependencies().size() == 2 ? 0 : 1;
}
```

### 6.2 位图动态决定并行度

```cpp
#include "AI/neural_network/runtime/dag_node.h"

using AI::neural_network::runtime::DAGNode;

int demo(DAGNode& node, uint64_t affinity_mask) {
    int n = node.set_subtasks_by_bitmap(affinity_mask);   // popcount
    return n;                                             // 也是 num_subtasks()
}
```

### 6.3 移动语义

```cpp
#include "AI/neural_network/runtime/dag_node.h"

using AI::neural_network::runtime::DAGNode;

DAGNode make_node() {
    DAGNode n;
    n.set_weight(3);
    return n;                    // 移动构造
}
// DAGNode copy = make_node();  // 编译错误：拷贝被 delete
```

## 7. 常见问题

**Q：`add_dependency(-1)` 为什么没有错误返回？**

本模块的 setter 全部无返回值，负索引按「无效输入忽略」处理。需要校验的场景由 [dag_builder.md](./dag_builder.md) 在组装期做。

**Q：`set_num_subtasks` 与 `set_subtasks_by_bitmap` 谁生效？**

后调用的覆盖前者，两者都写 `num_subtasks_`。位图版本适合并行度随运行时资源变化的场景（如按空闲线程亲和掩码），静态场景用 `set_num_subtasks`。

**Q：为什么禁止拷贝？**

节点持有 `std::function` 与依赖列表，拷贝会带来共享语义歧义。容器用移动语义（如 `emplace_back` + `std::move`）或原地构造。

**Q：空的 prepare_fn / subtask_fn 调用会崩溃吗？**

调用空 `std::function` 会抛 `std::bad_function_call`。本模块不拦，执行侧（[runtime_scheduler.md](./runtime_scheduler.md)）或构建方必须保证设置了函数或自行判空。
