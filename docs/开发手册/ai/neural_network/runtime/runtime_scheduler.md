# runtime_scheduler

> 模块文件：include/AI/neural_network/runtime/runtime_scheduler.h（声明）+ src/AI/neural_network/runtime/runtime_scheduler.cpp（实现）
> 职责：DAG 运行时调度器，管理节点依赖图编译、权重优先的就绪队列、inter-op / intra-op 两层并行执行与完成等待。
> 交叉链接：[../README.md](../README.md)、[dag_node.md](./dag_node.md)、[dag_builder.md](./dag_builder.md)、[tensor_router.md](./tensor_router.md)、[../core/cpu_dispatch.md](../core/cpu_dispatch.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

RuntimeScheduler 消费 [dag_node.md](./dag_node.md) 的节点描述，把依赖满足的节点按权重提交到全局线程池，节点内部再分发子任务。[dag_builder.md](./dag_builder.md) 负责把算子装进节点，本模块只管何时执行。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 依赖图编译与环检测 | 本模块 | compile_graph |
| 并发调度与负载均衡 | 本模块 | 权重优先队列 + 位图动态子任务数 |
| 节点内容（prepare/subtask） | [dag_node.md](./dag_node.md) | 本模块只调用 |
| 线程池 | thread::get_pool() | 全局物理线程池 |
| CPU/GEMM 能力探测 | [../core/cpu_dispatch.md](../core/cpu_dispatch.md) | init 时一次性触发 |

设计要点：

1. 双层并行：inter-op 阶段在轻量任务里跑 `prepare_fn`，intra-op 阶段把 `subtask_fn` 拆成 `num_subtasks` 份并发。
2. 每次执行编译一份全新的 scheduler_state，天然支持重复执行，无需手动复位。
3. 提交唯一性由调度不变量保证：节点的前置计数只在最后一个依赖完成时归零一次，因此只入队、提交一次。
4. 错误通过 `last_error()` 与日志暴露（只保留第一条），方法本身返回 void。
5. 禁止拷贝与移动，调度器实例只能以指针/引用持有（DAGBuildResult 用 unique_ptr）。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/runtime/runtime_scheduler.h"
```

头文件内部引入树：

```text
runtime_scheduler.h
├── #include "dag_node.h"                                → DAGNode
├── #include "AI/network/core/bitmap_manager.h"          → bitmap_manager（动态子任务数）
└── #include <atomic> <condition_variable> <functional> <memory> <mutex> <string> <vector>
```

实现文件追加引入：

```text
runtime_scheduler.cpp
├── #include "AI/neural_network/core/cpu_dispatch.h"     → CPUDispatch
├── #include "AI/neural_network/core/gemm.h"             → gemm_impl_to_string
├── #include "thread/pool.hpp"                           → thread::get_pool
└── #include <queue> <mutex> <cassert>
```

链接目标：静态库 `mylib_ai_neural_network`。头文件前向声明 `Network`，不依赖网络实现。

## 3. 类型定义

### 3.1 ExecutionMode

| 枚举值 | 说明 | forward/backward 的实际行为 |
|---|---|---|
| CPU_DAG | DAG 位图并发 | `execute()` + `wait()` |
| GPU_SERIAL | 串行执行 | `execute_serial()`（同步） |
| AUTO | 自动选择 | 走非 GPU_SERIAL 分支，即与 CPU_DAG 相同的异步路径 |

### 3.2 RuntimeScheduler 成员

| 成员 | 类型 | 说明 |
|---|---|---|
| st_ | `shared_ptr<scheduler_state>` | PIMPL：节点快照、前置计数、反向依赖、就绪队列、完成同步 |
| initialized_ | bool | init 后为 true |
| mode_ | ExecutionMode | 执行模式 |
| core_threads_ | size_t | 核心线程数 |
| nodes_ | `vector<shared_ptr<DAGNode>>` | 节点列表 |
| bitmap_ | `bitmap_manager*` | 可选，动态子任务数来源 |
| last_error_ / error_mutex_ | string / mutex | 首条错误记录 |

scheduler_state（私有）关键字段：

| 字段 | 说明 |
|---|---|
| nodes | 节点 shared_ptr 快照，保证异步执行期间生命周期 |
| prereq | 每节点未满足的前置依赖数 |
| dependents | 反向依赖表（节点完成时派生下游） |
| ready | 优先队列 `(weight, index)`，权重大者先出 |
| bitmap | bitmap_manager 快照 |
| pending_nodes | 未完成节点计数，归零唤醒 wait |
| completion_mutex / completion_cv | wait 同步 |

## 4. API 参考

### 4.1 init

```cpp
void init(ExecutionMode mode, size_t core_threads = 0);
```

| 参数 | 说明 |
|---|---|
| mode | 执行模式 |
| core_threads | 0 表示自动检测 |

处理流程（与实现一致）：

1. 重置 `initialized_`、设置 mode、清空 last_error_。
2. `core_threads == 0` 时取全局线程池的 `core_threads()`（池未初始化则 0），仍为 0 时取 `hardware_concurrency()`。
3. 全局线程池未初始化则 `pool.init(core_threads_)`（已初始化时跳过，`thread_pool::init` 重复调用会抛异常）。
4. `CPUDispatch::instance().init()` 探测 CPU 能力并打日志（GEMM 实现选择）。
5. 置 `initialized_ = true`。

### 4.2 build_dag

```cpp
void build_dag(const Network& network);
```

入参 `network` 不使用（网络结构已并入节点回调）。调 `compile_graph()` 把 `nodes_` 编译进 `st_`，失败打 error 日志。未初始化时记错误并返回。依赖合法性与环检测在这里完成。

### 4.3 forward / backward

```cpp
void forward(Network& network, const Tensor& input);
void backward(Network& network, const Tensor& grad);
```

两个入参都不使用，实际计算在节点回调内。未初始化时静默返回。处理流程（与实现一致）：

1. `mode_ == GPU_SERIAL`：`execute_serial()` 同步执行。
2. 其他模式（含 AUTO）：`execute()` 异步提交后 `wait()` 阻塞到完成。

> ⚠️ forward 与 backward 的行为完全相同（都触发一次 DAG 执行）。正向与反向的区别在调用方给节点换上不同的 prepare/subtask 回调，不在本接口。

### 4.4 execute（私有）

处理流程（与实现一致）：

1. 校验已初始化、线程池已初始化，失败记错误返回。
2. `compile_graph()` 新建状态；节点为空打 warning 跳过。
3. `st_ = st`，把 `bitmap_` 复制进状态。
4. `pending_nodes` 清零，把 `prereq == 0` 的根节点按权重压入 ready，锁内全部取出、锁外提交。
5. 每个提交前 `pending_nodes` 先加 1。

### 4.5 execute_serial（私有）

Kahn 拓扑排序（compile_graph 已保证无环）后按序同步执行：先 `prepare_fn()(idx)`，再按 `num_subtasks` 顺序调 `subtask_fn()(s, tot)`。子任务在串行模式下不并发。

### 4.6 submit_node（私有，static）

| 步骤 | 行为 |
|---|---|
| 子任务数修正 | `num_subtasks` 为负取 0；`eff > 0` 且有 bitmap 时 `decide_subtask_count(eff)`，结果小于 1 取 1 |
| eff > 0 | 线程池提交轻量任务：prepare 后并发 eff 个子任务，共享原子计数器，最后一个触发 on_node_complete |
| eff == 0 | 轻量任务只跑 prepare，随后 on_node_complete |

prepare 与 subtask 回调都先做真值检查（空 function 不调用），异常（含未知类型）捕获后打 error 日志，子任务异常也照常递减计数。

### 4.7 on_node_complete（私有，static）

处理流程（与实现一致）：

1. 锁内：遍历 `dependents[index]` 递减前置计数，归零者按权重压 ready；随后把 ready 全部取出。
2. 锁外：逐个 `pending_nodes` 加 1 并 `submit_node`（避免提交递归导致锁重入）。
3. `pending_nodes` 递减，归零时持 completion_mutex 并 `notify_all` 唤醒 wait。

### 4.8 wait

```cpp
void wait();
```

阻塞到 `pending_nodes <= 0`。未初始化或尚无执行状态（`st_` 为空）时直接返回。

### 4.9 节点管理与状态查询

```cpp
int add_node(std::shared_ptr<DAGNode> node);        // 返回插入索引
std::shared_ptr<DAGNode> node(int index) const;     // 越界返回 nullptr
const std::vector<std::shared_ptr<DAGNode>>& nodes() const;
size_t node_count() const;
bool is_initialized() const;
ExecutionMode mode() const;
size_t core_threads() const;
void set_bitmap(AI::network::core::bitmap_manager* bm);   // nullptr 禁用位图感知
AI::network::core::bitmap_manager* bitmap() const;
std::string last_error() const;
```

`add_node` 顺序追加并返回索引。`node()` 对负索引或越界返回 nullptr。查询接口无失败分支。

## 5. 行为详解

### 5.1 错误记录语义

所有错误都经 `set_error` 记录，只保留第一条（后续错误被丢弃），并打对应级别的日志：

| 情形 | 表达 |
|---|---|
| 未初始化就 build_dag / execute | last_error + warning 日志 |
| 依赖索引非法（负数、越界、自依赖） | last_error + build/execute 失败 |
| DAG 有环 | last_error（含可调度节点数） |
| 节点回调抛异常 | error 日志，执行继续（计数照常递减） |
| 线程池未初始化 | last_error + error 日志 |

> ⚠️ 节点回调异常不会中断 DAG 执行，也不会传播给 forward/backward 的调用方。静默失败排查要结合日志与 `last_error()`。

### 5.2 就绪顺序

ready 是 `priority_queue<pair<int,int>>`：权重降序；权重相同时索引较大的节点先出（pair 的字典序比较）。串行模式的拓扑序则按节点索引升序选取（每步取第一个未完成且入度为 0 的节点）。

### 5.3 完成计数平衡

on_node_complete 先派生就绪下游（pending 加 1）再递减自身计数，保证 `pending_nodes` 单调平衡，wait 不会在还有未提交的下游时被提前唤醒。提交在锁外进行，避免 ready_mutex 重入死锁。

### 5.4 并发与线程

| 资源 | 保护 |
|---|---|
| ready 队列 / prereq | ready_mutex |
| last_error_ | error_mutex_ |
| pending_nodes | atomic |
| wait 阻塞 | completion_mutex + condition_variable |
| 节点快照 | shared_ptr 共享，执行期间不可变 |

线程池是全局单例 `thread::get_pool()`，`core_threads_` 只在 init 时生效。CPU 能力探测（CPUDispatch）只执行一次并缓存。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 手工建两个节点并执行

```cpp
#include "AI/neural_network/runtime/runtime_scheduler.h"
#include "AI/neural_network/runtime/dag_node.h"

using namespace AI::neural_network;
using AI::neural_network::runtime::RuntimeScheduler;
using AI::neural_network::runtime::DAGNode;
using AI::neural_network::runtime::ExecutionMode;

int run_once(RuntimeScheduler& sched, Network& net, const Tensor& input);

int run_demo(Network& net, const Tensor& dummy) {
    RuntimeScheduler sched;
    sched.init(ExecutionMode::CPU_DAG);            // ① 初始化（线程池 + CPU 探测）

    auto a = std::make_shared<DAGNode>();
    a->set_prepare_fn([](int) { /* 计算 A */ });
    a->set_weight(10);

    auto b = std::make_shared<DAGNode>();
    b->set_prepare_fn([](int) { /* 计算 B，依赖 A 完成 */ });
    b->add_dependency(0);                          // ② 依赖节点 0

    sched.add_node(a);                             // 索引 0
    sched.add_node(b);                             // 索引 1

    // forward 的 network / input 形参不被消费，计算全在节点回调里
    return run_once(sched, net, dummy);            // ③ 异步执行 + wait
}


int run_once(RuntimeScheduler& sched, Network& net, const Tensor& input) {
    sched.forward(net, input);
    return sched.last_error().empty() ? 0 : 1;
}
```

### 6.2 串行模式

```cpp
#include "AI/neural_network/runtime/runtime_scheduler.h"

using AI::neural_network::runtime::RuntimeScheduler;
using AI::neural_network::runtime::ExecutionMode;

void gpu_style(RuntimeScheduler& sched) {
    sched.init(ExecutionMode::GPU_SERIAL);
    // forward / backward 走 execute_serial：拓扑序同步执行，无并发
}
```

### 6.3 依赖校验失败

```cpp
#include "AI/neural_network/runtime/runtime_scheduler.h"
#include "AI/neural_network/runtime/dag_node.h"

using namespace AI::neural_network;
using AI::neural_network::runtime::RuntimeScheduler;
using AI::neural_network::runtime::DAGNode;

bool self_dep_fails(Network& net, const Tensor& dummy) {
    RuntimeScheduler sched;
    sched.init(AI::neural_network::runtime::ExecutionMode::CPU_DAG);
    auto n = std::make_shared<DAGNode>();
    n->set_prepare_fn([](int) {});
    n->add_dependency(0);                          // 自依赖
    sched.add_node(n);
    sched.forward(net, dummy);
    return !sched.last_error().empty();            // "依赖索引无效或自依赖"
}
```

## 7. 常见问题

**Q：forward 和 backward 有什么区别？**

接口行为一样，都是触发一次 DAG 执行（GPU_SERIAL 走串行，其余异步加 wait）。正反向的差异在节点回调里：dag_builder 的 prepare_fn 只装 forward，训练器在反向前把节点换成 backward 回调。

**Q：AUTO 模式会自动选 GPU 吗？**

不会。`forward` 只区分 `GPU_SERIAL` 与其他，AUTO 走与 CPU_DAG 相同的异步并发路径。模式选择的实际决策在调用方。

**Q：节点回调抛异常会怎样？**

被 submit_node 捕获并打日志，子任务照常递减完成计数，DAG 继续执行。`last_error()` 不记录回调异常，只记录图编译与初始化错误。

**Q：重复执行需要复位吗？**

不需要。execute 每次 `compile_graph()` 新建状态（节点快照、前置计数、完成计数都是新的），天然复位。build_dag 编译的状态只是缓存，会被下一次 execute 的新状态替换。

**Q：位图管理器是干什么的？**

`set_bitmap` 注入 bitmap_manager 后，`num_subtasks > 0` 的节点会用 `decide_subtask_count` 按当前系统负载（如空闲线程、亲和掩码）缩放 intra-op 并行度，最少保留 1 个子任务。传 nullptr 恢复静态子任务数。
