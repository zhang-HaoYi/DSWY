# silu_operator

> 模块文件：include/AI/neural_network/operators/silu_operator.h（声明）+ src/AI/neural_network/operators/silu_operator.cpp（实现）
> 职责：SiLU 激活算子，逐元素计算 `y = x * sigmoid(x)`，反向按 `dx = dy * (sig + y * (1 - sig))` 回传，无训练参数，带 GPU 前向与反向核。
> 交叉链接：[../README.md](../README.md)、[../core/operator.md](../core/operator.md)、[../gpu/gpu_operator.md](../gpu/gpu_operator.md)、[../gpu/shaders/elementwise_shader.md](../gpu/shaders/elementwise_shader.md)、[batch_norm_operator.md](./batch_norm_operator.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

SiluOperator 是逐元素激活算子，`type()` 返回 `silu`，在卷积块（如 CBS 融合块）里做非线性。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| SiLU 前向与反向 | 本模块 | 逐元素，无形状变换 |
| 激活导数缓存 | 本模块 | `cached_sigmoid_` 与 `cached_output_` |
| GPU 逐元素核 | [../gpu/shaders/elementwise_shader.md](../gpu/shaders/elementwise_shader.md) | 复用 elementwise shader 的 silu 入口 |
| 融合使用方 | [conv_bn_silu_operator.md](./conv_bn_silu_operator.md) | 推理态 fuse_forward 由 CBS 自行融合，不经本类 |

设计要点：

1. 无参数：`parameters()` 返回空列表，`init_params` 直接成功，序列化恒为 `"{}"`。
2. 前向把 `sigmoid(x)` 与 `y` 同时缓存，反向直接查表，不重复计算指数函数。
3. GPU 前向在不下载的前提下尽量填充 CPU 反向缓存：`from_cpu` 输入免费填充，`from_gpu` 输入保持缓存为空，真正回退 CPU 反向时才 `sync` 下载一次。
4. 全程 `mylib::result`，不抛异常。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/operators/silu_operator.h"
```

头文件内部引入树：

```text
silu_operator.h
├── #include "AI/neural_network/core/operator.h"      → OperatorBase
├── #include "AI/neural_network/core/tensor.h"        → Tensor
├── #include "AI/neural_network/gpu/gpu_operator.h"   → gpu::GpuOperator / ComputeInput / ComputeOutput
└── #include <vector>（经基类间接）
```

实现文件追加引入：

```text
silu_operator.cpp
├── #include "AI/neural_network/registry/operator_registry.h"
├── #include "AI/neural_network/compute/compute_context.h"
├── #include "AI/neural_network/gpu/shaders/elementwise_shader.h"
├── #include "AI/neural_network/gpu/shaders/fp16_select.h"
├── #include "AI/neural_network/compute/gpu_path_telemetry.h"
└── #include <cmath> <string>
```

链接目标：静态库 `mylib_ai_neural_network`。

## 3. 类型定义

本模块只定义 `SiluOperator`，无 enum 与 struct。

| 成员 | 类型 | 说明 |
|---|---|---|
| cached_input_ | Tensor | 前向输入 x |
| cached_sigmoid_ | Tensor | 前向 `sigmoid(x)` |
| cached_output_ | Tensor | 前向输出 `y = x * sig` |

## 4. API 参考

### 4.1 forward

```cpp
mylib::result<Tensor> forward(const Tensor& input) override;
```

| 参数 | 说明 |
|---|---|
| input | 任意形状的 Tensor，逐元素处理，输出同形状 |

成功值：同形状输出张量 `y = x * sigmoid(x)`。失败值：无显式失败分支。

处理流程（与实现一致）：

1. 缓存 `cached_input_ = input`，为 `cached_sigmoid_` 与输出分配同形状张量。
2. 逐元素计算 `sig = 1/(1+exp(-x))`，写入 `cached_sigmoid_`，输出 `x * sig`。
3. 缓存 `cached_output_` 后返回输出。

### 4.2 backward

```cpp
mylib::result<Tensor> backward(const Tensor& grad_output) override;
```

| 参数 | 说明 |
|---|---|
| grad_output | 与前向输出同形状的上游梯度 |

成功值：同形状梯度张量，逐元素 `dx = dy * (sig + y * (1 - sig))`。

失败值：

| 失败点 | 返回 | 说明 |
|---|---|---|
| `cached_sigmoid_` 或 `cached_output_` 为空 | `unavailable` | 消息注明缺少前向缓存，无法反向 |

处理流程（与实现一致）：

1. 检查两份求导缓存非空，任一为空立即失败。
2. 按 `grad_output` 的形状与长度逐元素查缓存计算梯度。

> ⚠️ 梯度长度没有与缓存长度比对。传入比前向输出大的梯度会越界读缓存，调用方必须保证前后向调用配对、形状一致。

> ⚠️ 缺缓存的失败码是 `unavailable`，与池化、卷积等算子的 `not_initialized` 不同，错误处理不要写死单一码。

### 4.3 init_params 与 parameters

```cpp
mylib::result<void> init_params(std::mt19937& /*rng*/) override;   // 头文件内联
const std::vector<Parameter*>& parameters() override;
```

无参数，`init_params` 恒成功，`parameters()` 恒为空列表。

### 4.4 serialize / deserialize

```cpp
mylib::result<std::string> serialize() const override;
mylib::result<void> deserialize(const std::string& data) override;
```

| 操作 | 成功值 | 失败值 |
|---|---|---|
| serialize | 恒为 `"{}"` | 无 |
| deserialize | 恒成功（忽略入参） | 无 |

### 4.5 GPU 接口

```cpp
bool supports_gpu() const override { return true; }
bool gpu_kernel_supported() const override;                       // 恒 true
mylib::result<gpu::ComputeOutput> forward_device(const gpu::ComputeInput& in) override;
mylib::result<gpu::GpuTensor> backward_gpu_tensor(const gpu::GpuTensor& grad_output) override;
bool sync_cpu_backward_cache_from_gpu() override;
```

protected 核接口：

```cpp
mylib::result<gpu::GpuTensor> forward_gpu_impl(const gpu::GpuTensor& input) override;
mylib::result<Tensor> backward_gpu_impl(const Tensor& grad_output) override;
```

`forward_device` 处理流程（与实现一致）：

1. 调 `run_gpu_forward` 走 GPU 核，成功则返回 GPU 结果。
2. GPU 失败且无 CPU 输入：返回 `internal_error`（消息注明 GPU 回退缺少 CPU 输入）。
3. GPU 失败且有 CPU 输入：经 `diagnostics::note_gpu_fallback` 记账后走 CPU `forward`，返回 CPU 结果。

`forward_gpu_impl` 的 CPU 缓存策略（与实现一致）：

| 输入来源 | cached_input_ | cached_sigmoid_ / cached_output_ |
|---|---|---|
| 有 host 镜像（from_cpu） | 从 host 数据拷贝填充 | 由 `build_cpu_backward_cache_()` 重建 |
| 无 host 镜像（from_gpu） | 清空 | 清空 |

`backward_gpu_tensor` 守卫与错误：

| 失败点 | 返回 |
|---|---|
| GPU 上下文不可用 | `unavailable` |
| `grad_output` 无 GPU 缓冲或元素数为 0 | `invalid_argument` |
| 缺少前向 GPU 输入缓存 `gpu_input_cache_` | `unavailable` |
| 输入缓存元素数与梯度不一致 | `invalid_argument` |
| dy 与输入缓存 dtype 不一致（混合精度链） | `unavailable`（消息注明回退 CPU） |
| 输出分配、上传、shader 设置、调度失败 | `internal_error` |

反向核复用前向的 `gpu_input_cache_`（零重传），dX 分配在 GPU 上并保持驻留。旧通道 `backward_gpu_impl`（CPU 梯度进出，由 `run_gpu_backward` 分派）会把 dy 上传 GPU、算完下载 dX，仅在 CPU 梯度通道使用。

`sync_cpu_backward_cache_from_gpu()` 处理流程（与实现一致）：

1. `cached_input_` 已非空则直接返回 true。
2. 无 `gpu_input_cache_` 或下载失败返回 false。
3. 下载 `gpu_input_cache_` 的共享副本，按 shape（无 shape 则按 element_count）重建 `cached_input_`，再由 `build_cpu_backward_cache_()` 重建两份求导缓存，返回 true。

## 5. 行为详解

### 5.1 数值行为

`sigmoid` 用 `1/(1+exp(-x))` 单行计算，无溢出保护分支，但该形式在 `x` 为大负数时 `exp(-x)` 溢出到 inf，结果自然趋于 0，不会产生 NaN。`x` 为大正数时结果趋于 `x` 本身。

### 5.2 缓存生命周期

| 事件 | cached_input_ | cached_sigmoid_ / cached_output_ |
|---|---|---|
| CPU forward | 填充 | 填充 |
| GPU 前向（from_cpu） | 填充 | 重建 |
| GPU 前向（from_gpu） | 清空 | 清空 |
| sync 成功 | 从 GPU 下载重建 | 重建 |
| CPU backward 前提 | 不直接检查 | 二者必须非空 |

### 5.3 错误码对照

| 错误码 | 触发点 |
|---|---|
| unavailable | CPU backward 缺求导缓存；GPU 反向缺输入缓存或上下文不可用；dtype 不一致回退 |
| invalid_argument | GPU 反向 grad_output 无缓冲；元素数不一致 |
| internal_error | GPU 回退缺 CPU 输入；GPU 分配、上传、下载、shader、调度失败 |

### 5.4 并发与内存

实例内的三份缓存没有锁，同一实例的前向与反向不能并发。GPU 路径的零下载策略让纯 GPU 链上 CPU 内存占用为零，代价是回退 CPU 反向时有一次全量下载。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 典型用法

```cpp
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/core/tensor.h"

using AI::neural_network::Tensor;
using AI::neural_network::operators::SiluOperator;

int main() {
    SiluOperator act;
    Tensor x({4});
    x.data()[0] = 0.0f; x.data()[1] = 1.0f;
    x.data()[2] = -1.0f; x.data()[3] = 2.0f;

    auto y = act.forward(x);     // y[i] = x[i] * sigmoid(x[i])
    if (!y.ok()) return 1;

    Tensor dy({4}, 1.0f);        // 全 1 上游梯度
    auto dx = act.backward(dy);
    return dx.ok() ? 0 : 1;
}
```

### 6.2 错误处理范式

```cpp
#include "AI/neural_network/operators/silu_operator.h"
#include "mylib/result.hpp"

using AI::neural_network::Tensor;
using AI::neural_network::operators::SiluOperator;

bool backward_or_false(SiluOperator& op, const Tensor& dy, Tensor& dx_out) {
    auto dx = op.backward(dy);
    if (!dx.ok()) {
        if (dx.error() == mylib::error_code::unavailable) {
            // 缺前向缓存：先 forward 或先 sync_cpu_backward_cache_from_gpu()
            return false;
        }
        return false;
    }
    dx_out = dx.value();
    return true;
}
```

## 7. 常见问题

**Q：GPU 前向后想走 CPU 反向，为什么先调 `sync_cpu_backward_cache_from_gpu()`？**

GPU 前向在 `from_gpu` 链上不填 CPU 缓存，直接调 `backward` 会报 `unavailable`。`sync` 会把前向输入下载回来并重建 sigmoid 与输出缓存，之后 CPU 反向可用。`from_cpu` 链上缓存免费填充，`sync` 是空操作。

**Q：反向的导数公式为什么用缓存的 y 而不是重算？**

`dx = dy * (sig + y * (1 - sig))` 里的 `sig` 与 `y` 都是前向已算过的值，直接查缓存省一次指数运算。这也意味着两份缓存必须与本次梯度逐元素对齐，形状变了要重跑前向。

**Q：dtype 混合链上 GPU 反向会静默算错吗？**

不会。dy 与前向输入缓存 dtype 不一致时 `backward_gpu_tensor` 返回 `unavailable` 并注明回退 CPU，由调用方走 CPU 反向。

## 8. T8-4 评估记录（2026-12-16）

T8-4 曾评估用 `core::exp_neg_clamp`（向量化 2^r 多项式近似）替换前向/反向里的
`std::exp` 以求 SiLU 提速。评估结论是**不采用**：该近似与 libm 的最多 1 ulp 差异会改变
fp32 末位，进而漂移冻结的 v3 训练 profile 输出指纹（fnv1a64=13099571715898345582）与 v1
数值不回退门。本轮只在 `src/AI/neural_network/operators/silu_operator.cpp` 增加评估注释，
行为零变化；路径仍为 libm 精确 exp。
