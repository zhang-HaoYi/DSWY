# dag_builder

> 模块文件：include/AI/neural_network/runtime/dag_builder.h（声明）+ src/AI/neural_network/runtime/dag_builder.cpp（实现）
> 职责：把 NetworkConfig 转换为可执行 DAG：自动融合 conv2d→batch_norm→silu 三连、插入布局适配器、Kahn 拓扑排序、从注册表创建算子并 setup、组装 DAGNode 与 RuntimeScheduler。
> 交叉链接：[../README.md](../README.md)、[dag_node.md](./dag_node.md)、[runtime_scheduler.md](./runtime_scheduler.md)、[tensor_router.md](./tensor_router.md)、[../registry/operator_registry.md](../registry/operator_registry.md)、[../operators/conv_bn_silu_operator.md](../operators/conv_bn_silu_operator.md)、[../operators/layout_adaptor_operator.md](../operators/layout_adaptor_operator.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

DAGBuilder 是纯静态工具类，`build()` 一次走完图变换、排序、实例化、校验与调度器组装。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 图变换（融合、布局适配） | 本模块（内部匿名函数） | 只改 DAG 实例的副本，不污染 config |
| 拓扑排序与环检测 | 本模块 | Kahn 算法 |
| 算子实例化与 setup | 本模块 + [../registry/operator_registry.md](../registry/operator_registry.md) | dynamic_cast 分派 setup |
| 节点函数组装 | 本模块 | prepare_fn 内做 forward / forward_multi |
| 执行 | [runtime_scheduler.md](./runtime_scheduler.md) | `init(ExecutionMode::CPU_DAG)` 后运行 |
| 数据传递 | [tensor_router.md](./tensor_router.md) | prepare_fn 读写路由表 |

设计要点：

1. `build` 返回 `unique_ptr<DAGBuildResult>`，因为 RuntimeScheduler 禁止拷贝与移动。
2. 两个图变换 pass 的顺序固定：先融合（`config.operator_fusion` 开关），后插布局适配器，再拓扑排序。
3. 融合采用末端名（silu 的名字）作为融合算子名，下游按该名取张量，路由不断。
4. 通道匹配校验是尽力而为，只打 warning 不失败。
5. 全程 `mylib::result`，不抛异常。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/runtime/dag_builder.h"
```

头文件内部引入树：

```text
dag_builder.h
├── #include "AI/neural_network/core/config.h"          → NetworkConfig / OperatorConfig / Connection
├── #include "AI/neural_network/runtime/tensor_router.h"
├── #include "AI/neural_network/runtime/runtime_scheduler.h"
├── #include "AI/neural_network/core/operator.h"        → OperatorBase
└── #include <vector> <memory> <map> <string>
```

实现文件追加引入：

```text
dag_builder.cpp
├── operator_registry.h / core/tensor.h / core/layout.h
├── conv2d_operator.h / batch_norm_operator.h / dense_operator.h / c2f_operator.h /
│   sppf_operator.h / detect_head_operator.h / concat_operator.h /
│   conv_bn_silu_operator.h / activation_operator.h   → dynamic_cast 分派 setup
├── message/print.hpp            → LOG_WARN
└── <queue> <set> <algorithm> <optional>
```

链接目标：静态库 `mylib_ai_neural_network`。

## 3. 类型定义

### 3.1 DAGBuildResult

| 字段 | 类型 | 说明 |
|---|---|---|
| scheduler | `std::unique_ptr<RuntimeScheduler>` | DAG 调度器（非拷贝/移动） |
| router | TensorRouter | 张量路由表 |
| operators | `std::vector<std::shared_ptr<OperatorBase>>` | 算子实例，拓扑序 |
| operator_names | `std::vector<std::string>` | 算子名，与 operators 一一对应 |
| connections | `std::vector<Connection>` | 实际生效的连接（含融合重连与适配器边），运行时路由的唯一准则 |

> ⚠️ 调用方做路由时必须用 `result->connections`，不能用原始 `config.connections`。融合与适配器插入都会改边。

### 3.2 Connection（外部类型，消费方式）

| 字段 | 本模块用法 |
|---|---|
| from | 源算子名，`"input"` 是虚拟输入节点 |
| to | 目标算子名 |
| input_index | 多输入算子的输入位序，`-1` 表示未指定 |

## 4. API 参考

### 4.1 build

```cpp
struct BuildOptions {                          // T4a（2026-11-02）
    bool declare_intraop_subtasks = false;      // 缺省 false = 历史行为逐位不变
    size_t intraop_subtask_cap = 0;             // 0 = 池核心线程数（池未初始化取硬件并发）
};

static mylib::result<std::unique_ptr<DAGBuildResult>> build(
    const NetworkConfig& config, BuildOptions opts = {});
```

| 参数 | 说明 |
|---|---|
| config | 网络配置：算子列表 + 连接 + `operator_fusion` 开关 |
| opts | 构建选项。**缺省 = 历史行为**：`declare_intraop_subtasks=false` ⇒ 各 `DAGNode::num_subtasks` 恒 0（V1 与训练链零变化，方案 C1）。V2 `ParallelInferenceEngine` 传 `true`：含 GEMM 的算子（conv2d / conv_bn_silu / c2f / sppf / detect_head / dense）声明 `num_subtasks = intraop_subtask_cap`，其余声明 0；声明值由 V2 帧执行器作为线程局部 intra-op 提示传给算子内 GEMM（见 [gemm.md](../core/gemm.md) §4.6.1 与 [parallel_inference_engine.md](../inference/parallel_inference_engine.md) §4） |

成功值：`DAGBuildResult` 的 unique_ptr。

失败值：

| 失败点 | 返回 |
|---|---|
| 拓扑排序检测到环 | `invalid_argument`（消息含算子数与已排序数） |
| 拓扑结果里的名字在配置中找不到 | `not_found` |
| `OperatorRegistry::create` 失败 | 转发（未注册时 `not_found`，消息带算子名与 type） |
| setup 失败 | 转发算子的错误码 |
| 相邻节点布局不兼容 | `invalid_argument`（消息由 `layout_mismatch_error` 生成） |

处理流程（与实现一致）：

1. Step 0：`config.operator_fusion` 为真时跑 `fuse_conv_bn_silu`，否则原样。
2. Step 0.5：`insert_layout_adaptors` 在布局不兼容的边上插适配器。
3. Step 1：`topological_sort` 得拓扑序，失败原样转发。
4. Step 2：按拓扑序逐个 `OperatorRegistry::create(type)` + `try_setup_operator`，任何一步失败即整体失败。
5. Step 2.5：校验每条边 `from` 的输出布局落在 `to` 的 `accepted_input_layouts()` 里，不兼容报 `invalid_argument`。
6. Step 2.5.5：尽力而为的通道校验，from 的 `out_channels` 与 to 的 `in_channels` 都存在且不等时 `LOG_WARN`，不失败。
7. Step 3：为每个算子建 DAGNode，`get_dependencies` 取依赖名并映射为拓扑序索引；输入数 ≤1 的节点 prepare_fn 用 `get` + `forward`，多输入节点用 `get_multi` + `forward_multi`，成功才 `store`。
8. Step 4：`scheduler->init(ExecutionMode::CPU_DAG)`，`result->connections = cfg.connections` 后返回。

### 4.2 build_adjacency

```cpp
static std::map<std::string, std::vector<std::string>> build_adjacency(
    const std::vector<Connection>& connections);
```

返回 `source -> [target...]` 邻接表，同一 from 的多条边按出现顺序进列表。无失败分支。

### 4.3 topological_sort

```cpp
static mylib::result<std::vector<std::string>> topological_sort(
    const std::vector<OperatorConfig>& operators,
    const std::vector<Connection>& connections);
```

| 参数 | 说明 |
|---|---|
| operators | 算子配置列表（空名被忽略） |
| connections | 连接列表 |

成功值：拓扑序的名字列表。失败值：

| 失败点 | 返回 |
|---|---|
| 排序结果数 ≠ 算子数（有环） | `invalid_argument`（消息注明检测到环） |

处理流程（与实现一致）：

1. 收集非空名的算子名集合，入度初始化 0。
2. 只有 from 与 to 都在集合内的连接才计入入度（指向未知名字的边被忽略）。
3. Kahn：入度 0 入队（按 `std::map` 的字典序入队），出队后对邻接目标减入度。
4. 排序数与算子数不等判定为环。

### 4.4 get_dependencies

```cpp
static std::vector<std::string> get_dependencies(
    const std::string& name,
    const std::vector<Connection>& connections);
```

| 参数 | 说明 |
|---|---|
| name | 目标算子名 |
| connections | 连接列表 |

返回值：所有 `to == name` 的源节点名，按 `input_index` 升序；`input_index == -1` 的排在最后并保持出现顺序（stable_sort）。

## 5. 行为详解

### 5.1 融合 pass（fuse_conv_bn_silu）

命中条件（全部满足才融合）：

| 条件 | 说明 |
|---|---|
| conv2d 后继唯一且是 batch_norm | 无分支 |
| batch_norm 前驱唯一是该 conv、后继唯一是 silu | 链中无旁路 |
| silu 前驱唯一是该 bn | 末端无其他输入 |

融合动作：

| 动作 | 说明 |
|---|---|
| silu 条目 | type 改为 `conv_bn_silu`，params 换成 conv 的结构参数 |
| conv、bn 条目 | 从算子列表移除 |
| X→conv 的边 | 重连为 X→silu（末端名接管） |
| conv→bn、bn→silu 的边 | 删除 |
| silu 的下游边 | 原样保留 |

独立的 bn / silu / 其他块一律不动。被折叠的原子算子由融合算子以子算子持有（见 [../operators/conv_bn_silu_operator.md](../operators/conv_bn_silu_operator.md)）。`operator_fusion` 关闭时保留独立三算子（训练态路径）。

### 5.2 布局适配 pass（insert_layout_adaptors）

| 情形 | 动作 |
|---|---|
| from 布局 == to 布局 | 原边保留 |
| image → sequence | 插 `_layout_adaptor_image_to_seq_<idx>`，边改两段 |
| sequence → image | 插 `_layout_adaptor_seq_to_image_<idx>`，并尝试给 `spatial` 参数 |
| 其他组合 | 原样保留，后续 Step 2.5 校验报错 |

布局来源：`"input"` 节点固定 image；未知名字取 image；其余查注册表 `get_layout`。

> ⚠️ seq→image 适配器的 `spatial` 只在下游 params 里有 `kernel_size > 0` 且 `stride > 0` 时写入，且值是占位的 `{1,1}`，真实空间尺寸由运行期从 tensor shape 推断。下游没有这两个参数时适配器不带 spatial。

### 5.3 setup 分派（try_setup_operator）

按 dynamic_cast 顺序匹配，命中即调 `setup(config)` 并返回：

| 类型 | setup |
|---|---|
| Conv2dOperator / BatchNormOperator / DenseOperator / C2fOperator / SPPFOperator / DetectHeadOperator / ConvBnSiLUOperator / ActivationOperator | 有 |
| 其余（Silu、Concat、Upsample、Pooling 等） | 无，直接成功 |

### 5.4 错误码对照

| 错误码 | 触发点 |
|---|---|
| invalid_argument | 拓扑排序检测到环；布局不兼容 |
| not_found | 拓扑结果的名字不在配置中；注册表查不到算子 type |
| 转发 | 算子 create 或 setup 的失败码原样传递 |

### 5.5 节点函数与失败语义

prepare_fn 里 forward 失败时不 store，也不报错给调度器（lambda 无返回值）。节点输出缺失的表现是下游读到空张量（见 [tensor_router.md](./tensor_router.md) §4.1）。排查 forward 失败要看算子层日志或在算子上单独复现。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 从配置构建 DAG

```cpp
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/registry/builtin_registry.h"

using namespace AI::neural_network;
using AI::neural_network::runtime::DAGBuilder;

int main() {
    ensure_built_in_registered();                  // ① 先登记内置算子

    NetworkConfig config;
    OperatorConfig conv, bn, silu;
    conv.type = "conv2d";  conv.name = "conv1";
    conv.params["in_channels"] = 3; conv.params["out_channels"] = 16;
    conv.params["kernel_size"] = 3;
    bn.type = "batch_norm"; bn.name = "bn1";   bn.params["out_channels"] = 16;
    silu.type = "silu";     silu.name = "act1";
    config.operators = {conv, bn, silu};
    config.connections = {
        {"input", "conv1", -1}, {"conv1", "bn1", -1}, {"bn1", "act1", -1}
    };
    config.operator_fusion = true;                 // ② 三连折叠为 conv_bn_silu

    auto built = DAGBuilder::build(config);        // ③ 拓扑 + 实例化 + 调度器
    return built.ok() ? 0 : 1;
}
```

### 6.2 环检测

```cpp
#include "AI/neural_network/runtime/dag_builder.h"

using AI::neural_network::runtime::DAGBuilder;
using AI::neural_network::OperatorConfig;
using AI::neural_network::Connection;

bool has_cycle() {
    std::vector<OperatorConfig> ops(2);
    ops[0].name = "a"; ops[1].name = "b";
    std::vector<Connection> conns = {{"a", "b", -1}, {"b", "a", -1}};
    auto r = DAGBuilder::topological_sort(ops, conns);
    return !r.ok();                                // invalid_argument：检测到环
}
```

### 6.3 依赖排序

```cpp
#include "AI/neural_network/runtime/dag_builder.h"

using AI::neural_network::runtime::DAGBuilder;
using AI::neural_network::Connection;

void demo() {
    std::vector<Connection> conns = {
        {"x", "cat", 1}, {"y", "cat", 0}, {"z", "cat", -1}
    };
    auto deps = DAGBuilder::get_dependencies("cat", conns);
    // deps == {"y", "x", "z"}：input_index 0,1 在前，-1 的 z 最后
}
```

## 7. 常见问题

**Q：运行时按 config.connections 还是 result->connections 路由？**

必须用 `result->connections`。融合与适配器插入都会改边（X→conv 改成 X→silu、一条边变两段），原始 config 的边已不代表生效拓扑。

**Q：融合为什么会丢 conv、bn 的名字？**

融合算子采用 silu 的末端名，下游路由按该名取张量。conv 与 bn 的名字从算子列表消失，`operator_names` 里不再出现。训练态要保留独立算子就关掉 `operator_fusion`。

**Q：通道不匹配为什么只是 warning？**

通道校验是尽力而为：C2f 内部构造、DetectHead 的 `in_channels_list` 等通道由内部推导或非标准命名，强制校验会误杀。明确的不匹配只 `LOG_WARN`，真正的形状错误由 forward 在运行期报。

**Q：prepare_fn 里 forward 失败去哪了？**

失败不 store，节点输出缺位，下游拿到空张量。调度器不感知失败（lambda 无返回值），排查要看算子层错误或单独复现 forward。

**Q：`input` 是什么节点？**

虚拟输入节点，不在算子列表里，布局固定 image。拓扑排序忽略指向未知名字的边；构建时 `"input"` 作为依赖名出现，但 `name_to_index` 查不到就不加依赖索引，prepare_fn 里 `dep_name` 为 `"input"` 时从路由表读 `"input"` 张量。
