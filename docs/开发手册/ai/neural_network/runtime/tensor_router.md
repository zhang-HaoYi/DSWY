# tensor_router

> 模块文件：include/AI/neural_network/runtime/tensor_router.h（声明）+ src/AI/neural_network/runtime/tensor_router.cpp（实现）
> 职责：DAG 运行时的张量路由表，按名字存取 CPU Tensor 与 GPU/CPU 混合的 ComputeOutput，提供惰性 GPU 下载、批量合并读回与 CPU 副本失效能力。
> 交叉链接：[../README.md](../README.md)、[dag_builder.md](./dag_builder.md)、[runtime_scheduler.md](./runtime_scheduler.md)、[../gpu/compute_io.md](../gpu/compute_io.md)、[../compute/compute_context.md](../compute/compute_context.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

TensorRouter 是 DAG 节点之间传值的命名路由表，同一逻辑张量可能同时存在 CPU 副本与 GPU 驻留副本，本模块负责按统一取数顺序解析「权威副本」。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 按名存取张量 | 本模块 | CPU map 与 compute map 双表 |
| GPU 下载与批量读回 | 本模块 + [../compute/compute_context.md](../compute/compute_context.md) | 下载动作由 compute_context 执行 |
| GPU/CPU 混合结果类型 | [../gpu/compute_io.md](../gpu/compute_io.md) | gpu::ComputeOutput 持 gpu 与 cpu 两个字段 |
| 生产/消费时机 | [runtime_scheduler.md](./runtime_scheduler.md) | 节点执行时写入与读取 |

设计要点：

1. 双表结构：`tensors_`（CPU Tensor）与 `compute_outputs_`（gpu::ComputeOutput），`has()` 对两表任一命中即为真。
2. `get_as_cpu` 的取数顺序是权威判定：CPU map 非空命中优先，其次 GPU 下载，最后 compute 侧的 cpu 字段。
3. `erase_cpu` 维持「单一权威」：GPU 写回后删掉 CPU 旧值，防止 `get_as_cpu` 优先命中陈旧副本而静默丢梯度。
4. `get_as_cpu_multi` 把多个 GPU 张量合并成一次多缓冲读回，减少 fence 次数。
5. 本模块不用 `mylib::result`，缺名字时返回静态空张量，不报错。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/runtime/tensor_router.h"
```

头文件内部引入树：

```text
tensor_router.h
├── #include "AI/neural_network/core/tensor.h"        → Tensor
├── #include "AI/neural_network/gpu/compute_io.h"     → gpu::ComputeOutput
└── #include <string> <map> <vector>
```

实现文件追加引入 `AI/neural_network/compute/compute_context.h`。链接目标：静态库 `mylib_ai_neural_network`。

## 3. 类型定义

`TensorRouter` 的私有存储：

| 成员 | 类型 | 说明 |
|---|---|---|
| tensors_ | `std::map<std::string, Tensor>` | CPU 副本表 |
| compute_outputs_ | `std::map<std::string, gpu::ComputeOutput>` | GPU/CPU 混合结果表 |

## 4. API 参考

### 4.1 CPU Tensor 接口

```cpp
void store(const std::string& name, const Tensor& t);
const Tensor& get(const std::string& name) const;
std::vector<Tensor> get_multi(const std::vector<std::string>& names) const;
bool has(const std::string& name) const;
```

| 方法 | 成功行为 | 缺名字行为 |
|---|---|---|
| store | 覆盖写入 CPU map | 不适用 |
| get | 返回 CPU map 条目引用 | 返回静态空 Tensor（进程内共享的只读空对象） |
| get_multi | 按 names 顺序返回 get 结果 | 对应位置为空 Tensor |
| has | 两表任一命中返回 true | 返回 false |

> ⚠️ `get` 只查 CPU map。名字只在 compute 侧有数据时 `get` 返回空张量而 `has` 为真，生产代码对可能走 GPU 的名字一律用 `get_as_cpu`。

### 4.2 ComputeOutput 接口

```cpp
void store_compute(const std::string& name, const gpu::ComputeOutput& co);
bool has_compute(const std::string& name) const;
const gpu::ComputeOutput& get_compute(const std::string& name) const;
```

| 方法 | 成功行为 | 缺名字行为 |
|---|---|---|
| store_compute | 覆盖写入 compute map，不做 CPU 镜像 | 不适用 |
| has_compute | compute map 命中返回 true | false |
| get_compute | 返回 compute map 条目引用 | 返回静态空 ComputeOutput |

### 4.3 get_as_cpu

```cpp
Tensor get_as_cpu(const std::string& name) const;
```

取数顺序（与实现一致）：

1. CPU map 命中且 `size() > 0`：直接返回该副本。
2. compute 侧有 GPU 数据且 GPU 上下文可用：`share_buffer` 取视图下载，shape 取 GPU 携带的 shape，无 shape 退化为一维 `[element_count]`，拷贝 host 数据组装 Tensor 返回。
3. compute 侧有 CPU 字段：返回 `co.cpu`。
4. 全部落空：返回静态空 Tensor。

| 返回情形 | 说明 |
|---|---|
| CPU 权威副本 | 最快路径，无下载 |
| 下载得到的 Tensor | shape 来自 GPU 张量，缺失时一维 |
| compute 侧 cpu 字段 | GPU 不存在或下载不可用时 |
| 空 Tensor | 名字不存在或全链失败 |

> ⚠️ CPU map 里 `size() == 0` 的条目在 `get_as_cpu` 里被跳过（继续走 compute 侧），但 `has()` 仍为真。空张量残留会让 `has` 与 `get_as_cpu` 的判定不一致。

### 4.3.1 get_cpu_mut（P1-B，2026-10-20）

```cpp
Tensor* get_cpu_mut(const std::string& name);
```

仅查 CPU map 并返回**可变指针**，供梯度合并点（`dag_trainer.cpp` 的 `bwd_cpu_merge` / 旧通道 deps==1）做 `add_inplace` 原地累加——消 `get_as_cpu` 按值返回的整张量拷贝 + `Tensor::add` 临时分配 + `store` 回写三份拷贝。**注意**：调用方随后的 `store_compute(cpu_result)` 仍会按值拷入 compute 侧 1 次（D2 权威标记语义必需），非零拷贝路径。

| 要点 | 说明 |
|---|---|
| 命中谓词 | 与 `get_as_cpu` 的 CPU 分支**逐字一致**（条目存在且 `size() > 0`）——空条目同样返回 nullptr，调用方回退 `get_as_cpu` 值语义路径（下载/取回 → add → store） |
| 未命中 | 返回 nullptr（缺失或 size()==0 空条目） |
| 指针稳定性 | 指向 map 节点，在 `clear` / `erase_cpu` / 进程内重哈希（std::map 无重哈希）前稳定；不触发任何插入，调用后 `has()`/`get()`/`get_as_cpu()` 语义零变化 |
| 侵入性 | 纯新增接口，既有方法（store/get/get_as_cpu/has/erase_cpu）语义零改动 |

### 4.4 needs_gpu_download

```cpp
bool needs_gpu_download(const std::string& name) const;
```

返回 true 的条件（与 `get_as_cpu` 取数顺序一致）：CPU map 无非空命中且 compute 侧 `has_gpu()`。CPU 命中或只有 cpu 字段时返回 false。供 dag_trainer 判断「仅当真要下载才关批」，避免空拆批。

### 4.5 get_as_cpu_multi

```cpp
std::vector<Tensor> get_as_cpu_multi(const std::vector<std::string>& names) const;
```

| 参数 | 说明 |
|---|---|
| names | 目标名字列表 |

返回值：与 names 等长、同顺序的 Tensor 列表，语义与逐个 `get_as_cpu` 等价。

处理流程（与实现一致）：

1. 逐名分类：CPU map 非空命中直接取；无 compute 条目填空 Tensor；有 GPU 的收集到待下载列表（记下下标与 `share_buffer` 视图）；只有 cpu 字段直接取。
2. 待下载列表非空且条目多于 1：调 `download_from_gpu_multi` 做一次多缓冲合并读回。
3. 逐条兜底：host 数据为空或长度与元素数不符时，退回单条 `download_from_gpu`。
4. 用 `make_cpu_tensor` 组装：shape 为空退化为 `[host.size()]`，拷贝 `min(host.size, t.size)` 个元素。

### 4.6 erase_cpu

```cpp
void erase_cpu(const std::string& name);
```

只删 CPU map 条目，不动 compute 侧。调用后 `has()` 仍为真（compute 条目在），`get(name)` 返回空张量，`get_as_cpu(name)` 走下载分支拿 GPU 权威值。

用途（与实现注释一致）：GPU 侧写回成功后必须调用本方法，否则同名的 CPU 旧值会被 `get_as_cpu` 优先命中，读到少累加的值，静默丢梯度。

> ⚠️ CPU 写回路径（`store` + `store_compute(cpu_result)`）不需要调用本方法，权威天然在 CPU 侧。

### 4.7 clear

```cpp
void clear();
```

清空两张表。无失败分支。

## 5. 行为详解

### 5.1 权威副本判定矩阵

| tensors_ 条目 | compute 侧 | get_as_cpu 结果 | has |
|---|---|---|---|
| 非空 | 任意 | CPU 条目 | true |
| 空/无 | has_gpu | 下载结果（失败则回落 cpu 字段） | true |
| 空/无 | 仅 has_cpu | co.cpu | true |
| 空/无 | 无 | 空 Tensor | false |
| erase_cpu 后 | has_gpu | 下载的 GPU 权威值 | true |

### 5.2 下载与共享缓冲

`get_as_cpu` 与 `get_as_cpu_multi` 都用 `share_buffer()` 取 GPU 缓冲视图再下载，下载把 host 数据写进该视图的 `host_data()`。`get_as_cpu_multi` 的兜底条件（host 数据为空或长度与元素数不符）会复用已下载的 host 数据，不重复下载。

### 5.3 错误处理

本模块没有错误码。所有失败都以「空 Tensor / false / 空引用」表达：

| 情形 | 表达 |
|---|---|
| 名字不存在 | 静态空 Tensor / 空 ComputeOutput |
| GPU 上下文不可用 | get_as_cpu 回落 compute 侧 cpu 字段 |
| 下载失败 | 同上，或 get_as_cpu_multi 逐条重试后仍失败则组装空/短张量 |

### 5.4 并发行为

`std::map` 无锁。`get_as_cpu` 是 const 方法但会触发下载（写共享缓冲的 host 镜像），多线程并发读同一名字需要调用方自行串行化下载路径。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 CPU 路径存取

```cpp
#include "AI/neural_network/runtime/tensor_router.h"

using AI::neural_network::Tensor;
using AI::neural_network::runtime::TensorRouter;

int main() {
    TensorRouter router;
    Tensor x({4}, 1.0f);
    router.store("x", x);                    // ① 写入
    const Tensor& y = router.get("x");       // ② 读取
    return (router.has("x") && y.size() == 4) ? 0 : 1;
}
```

### 6.2 GPU 写回后失效 CPU 侧

```cpp
#include "AI/neural_network/runtime/tensor_router.h"

using AI::neural_network::runtime::TensorRouter;
using AI::neural_network::gpu::ComputeOutput;

void gpu_writeback(TensorRouter& router, const ComputeOutput& co) {
    router.store_compute("grad_x", co);   // ① GPU 权威写回
    router.erase_cpu("grad_x");           // ② 删 CPU 旧值，get_as_cpu 走下载
}
```

### 6.3 批量合并读回

```cpp
#include "AI/neural_network/runtime/tensor_router.h"

using AI::neural_network::Tensor;
using AI::neural_network::runtime::TensorRouter;

std::vector<Tensor> read_three(TensorRouter& router) {
    // 三张 GPU 图合并成一次多缓冲下载
    return router.get_as_cpu_multi({"p3", "p4", "p5"});
}
```

## 7. 常见问题

**Q：`has` 为真但 `get` 返回空张量，是 bug 吗？**

不是。`has` 查两张表，`get` 只查 CPU map。名字只存在于 compute 侧时这个组合是预期结果，用 `get_as_cpu` 取数。

**Q：为什么 GPU 写回后必须 `erase_cpu`？**

`get_as_cpu` 优先命中非空 CPU 条目。GPU 写回的是新值而 CPU 条目是旧值时不删旧值，读到的是少累加的旧梯度，且没有任何报错。`erase_cpu` 让权威副本唯一。

**Q：`get_as_cpu_multi` 什么时候退化成逐条下载？**

单个待下载条目（`download_from_gpu_multi` 不触发）或合并读回后 host 数据为空、长度与元素数不符时，逐条 `download_from_gpu` 兜底。

**Q：返回的引用安全吗？**

`get` / `get_compute` 返回的引用指向 map 条目或进程级静态空对象。再次 `store` 同名或 `clear()` 会使旧引用失效，长生命周期持有请拷贝。
