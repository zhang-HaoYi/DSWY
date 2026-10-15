# compute_io

> 模块文件：include/AI/neural_network/gpu/compute_io.h（全部实现内联在头文件中，无对应 .cpp）
> 职责：设备感知的算子输入/输出承载，ComputeInput 与 ComputeOutput 各自携带 CPU Tensor 或 GPU GpuTensor，以及设备与布局标记。
> 交叉链接：[../README.md](../README.md)、[gpu_tensor.md](./gpu_tensor.md)、[gpu_operator.md](./gpu_operator.md)、[../compute/compute_device.md](../compute/compute_device.md)、[../core/tensor.md](../core/tensor.md)、[../core/layout.md](../core/layout.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

ComputeInput 与 ComputeOutput 是 GPU 路径（`forward_device`）里算子与调用方之间的数据容器。两者只放数据和标记，不承载执行逻辑。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 承载输入/输出数据与标记 | ComputeInput / ComputeOutput | 本模块，纯数据结构 |
| 数据内容本身 | core::Tensor、gpu::GpuTensor | CPU 侧见 [../core/tensor.md](../core/tensor.md)，GPU 侧见 [gpu_tensor.md](./gpu_tensor.md) |
| 设备一致性判断与传输决策 | GpuOperator | 据设备标记选择一致的 buffer 排布与线程映射，实现最少传输，见 [gpu_operator.md](./gpu_operator.md) |
| 执行调度 | 算子实现 | `forward(const Tensor&)` 契约不变，本类型只在设备感知路径使用 |

设计要点：

1. 不承载任何执行逻辑，仅数据加标记。
2. 原 `forward(const Tensor&)` 契约不变，本类型仅在 `forward_device` 路径使用。
3. 设备与布局标记随数据一起传递，供 GPU 上下文选择一致的 buffer 排布与线程映射。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/gpu/compute_io.h"
```

头文件内部引入树：

```text
compute_io.h
├── #include "AI/neural_network/compute/compute_device.h" → compute::compute_device（CPU / RHI）
├── #include "AI/neural_network/core/tensor.h"            → Tensor（CPU 侧数据）
├── #include "AI/neural_network/core/layout.h"            → LayoutKind（布局标记）
└── #include "AI/neural_network/gpu/gpu_tensor.h"          → GpuTensor（GPU 侧数据）
```

依赖说明：

| 依赖 | 方式 | 说明 |
|---|---|---|
| `compute::compute_device` | 头文件引入 | 枚举定义于 include/AI/neural_network/compute/compute_device.h |
| `Tensor` | 值成员 | 定义于 include/AI/neural_network/core/tensor.h |
| `GpuTensor` | 值成员 | 定义于 include/AI/neural_network/gpu/gpu_tensor.h |
| 标准库 | 无直接引入 | 容器语义经由 Tensor / GpuTensor 传递 |

本模块无编译单元。全部成员函数内联定义在结构体内。

## 3. 类型定义

### 3.1 compute_device（引入类型）

定义于 [../compute/compute_device.md](../compute/compute_device.md)，本模块作为字段类型使用。

| 枚举值 | 含义 | 典型触发场景 |
|---|---|---|
| `compute::compute_device::CPU` | 纯 CPU 执行（SIMD GEMM） | CPU 回退、下载后的结果 |
| `compute::compute_device::RHI` | 经 RHI 计算着色器执行 | dispatch 成功、数据留在 GPU |

### 3.2 ComputeInput

GPU 路径的算子输入。

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `device` | `compute::compute_device` | `CPU` | 数据当前所在设备 |
| `layout` | `LayoutKind` | `LayoutKind::image` | 布局标记 |
| `cpu` | `Tensor` | 默认 Tensor | 有效当 `device==CPU` 或源在 CPU（后层 CPU 通道） |
| `gpu` | `GpuTensor` | 默认 GpuTensor | 有效当源在 GPU（后层 GPU 通道，共享 buffer） |

### 3.3 ComputeOutput

GPU 路径的算子输出。

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `device` | `compute::compute_device` | `CPU` | 结果所在设备 |
| `layout` | `LayoutKind` | `LayoutKind::image` | 布局标记 |
| `cpu` | `Tensor` | 默认 Tensor | 结果在 CPU（CPU 回退 / 下载后） |
| `gpu` | `GpuTensor` | 默认 GpuTensor | 结果在 GPU（dispatch 成功，最小传输） |

## 4. API 参考

### 4.1 有效性查询

两个结构体提供同签名的查询函数：

```cpp
bool has_cpu() const;  // return cpu.size() > 0;
bool has_gpu() const;  // return gpu.has_gpu_buffer();
```

| 函数 | 判定依据 | 返回 true 的条件 |
|---|---|---|
| `has_cpu()` | `cpu.size() > 0` | CPU Tensor 元素数大于 0 |
| `has_gpu()` | `gpu.has_gpu_buffer()` | GpuTensor 持有非空 `shared_ptr<rhi::buffer>` |

> ⚠️ `has_cpu()` 按元素数判空。构造一个元素数为 0 的 Tensor 填入后 `has_cpu()` 返回 false，与 `device` 标记无关。有效性查询只看数据，不看标记。

### 4.2 ComputeInput 构造

#### `from_cpu`

```cpp
static ComputeInput from_cpu(const Tensor& t, LayoutKind l = LayoutKind::image);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `t` | `const Tensor&` | CPU 侧输入，按值拷入 `cpu` 字段 |
| `l` | `LayoutKind` | 布局标记，缺省 `image` |

流程（与实现一致）：默认构造 `ComputeInput`，置 `device = CPU`、`layout = l`，`cpu = t`。返回对象的 `gpu` 字段为空。

#### `from_gpu`

```cpp
static ComputeInput from_gpu(const GpuTensor& g, LayoutKind l = LayoutKind::image);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `g` | `const GpuTensor&` | GPU 侧来源，经 `g.share_buffer()` 共享进 `gpu` 字段 |
| `l` | `LayoutKind` | 布局标记，缺省 `image` |

流程：置 `device = RHI`、`layout = l`，`gpu = g.share_buffer()`。共享语义见 [gpu_tensor.md §4.3](./gpu_tensor.md)：`buffer_`、`element_count_`、`layout_`、`shape_`、`dtype_` 随共享复制，`host_data_` 不拷贝。

> ⚠️ `from_gpu` 得到的输入 `has_cpu()` 为 false。若算子 CPU 回退分支需要主机数据，须先经 compute_context 读回并另行填充 `cpu` 字段。

### 4.3 ComputeOutput 构造

#### `cpu_result`

```cpp
static ComputeOutput cpu_result(Tensor t, LayoutKind l = LayoutKind::image);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `t` | `Tensor` | 按值传入，move 进 `cpu` 字段 |
| `l` | `LayoutKind` | 布局标记，缺省 `image` |

流程：置 `device = CPU`、`layout = l`，`cpu = std::move(t)`。用于 CPU 回退与下载后的结果。

#### `gpu_result`

```cpp
static ComputeOutput gpu_result(GpuTensor g, LayoutKind l = LayoutKind::image);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `g` | `GpuTensor` | 按值传入，move 进 `gpu` 字段 |
| `l` | `LayoutKind` | 布局标记，缺省 `image` |

流程：置 `device = RHI`、`layout = l`，`gpu = std::move(g)`。语义是 dispatch 成功且结果不下载，保持最小传输。

## 5. 行为详解

### 5.1 构造结果与字段状态矩阵

| 工厂函数 | device | cpu 字段 | gpu 字段 | has_cpu() | has_gpu() |
|---|---|---|---|---|---|
| `ComputeInput::from_cpu(t)` | CPU | t 的拷贝 | 空 | t 非空时 true | false |
| `ComputeInput::from_gpu(g)` | RHI | 空 | g 的共享视图 | false | g 持有缓冲时 true |
| `ComputeOutput::cpu_result(t)` | CPU | move 自 t | 空 | t 非空时 true | false |
| `ComputeOutput::gpu_result(g)` | RHI | 空 | move 自 g | false | g 持有缓冲时 true |

### 5.2 标记与数据的一致性

四个工厂函数保证 `device` 标记与实际填充的数据字段一致。结构体字段均为公开成员，手工填充时该一致性由调用方保证。下游判结果位置的推荐顺序：先用 `has_gpu()` / `has_cpu()` 看数据，再用 `device` 标记决定后续通道。

### 5.3 最少传输路径

`from_gpu` 与 `gpu_result` 是 GPU→GPU 链路的两端。输入侧共享上游缓冲，输出侧持有 dispatch 结果缓冲，两者都不产生主机拷贝。只有 CPU 回退或显式读回时才经 compute_context 填充 `cpu` 字段。

### 5.4 布局标记传递

`layout` 由工厂函数参数决定，缺省 `image`。它是给 GPU 上下文选线程映射用的标记，本模块不做布局兼容性校验。校验规则见 [../core/layout.md](../core/layout.md)。

## 6. 完整示例

示例未在本环境编译，属源码推导。

```cpp
#include <cstdio>
#include <vector>
#include "AI/neural_network/gpu/compute_io.h"

using namespace AI::neural_network;
using AI::neural_network::gpu::ComputeInput;
using AI::neural_network::gpu::ComputeOutput;
using AI::neural_network::gpu::GpuTensor;

// 算子设备感知路径的骨架签名
ComputeOutput forward_device(const ComputeInput& in);

ComputeOutput forward_device(const ComputeInput& in) {
    if (in.has_gpu()) {
        // GPU 通道：构造不下载的结果
        GpuTensor out = in.gpu.share_buffer();  // 示例沿用同一缓冲
        return ComputeOutput::gpu_result(out, in.layout);
    }
    // CPU 回退通道
    Tensor out = in.cpu;                        // 示例直接回显
    return ComputeOutput::cpu_result(out, in.layout);
}

int main() {
    // ① CPU 输入
    Tensor t({3}, {1.0f, 2.0f, 3.0f});
    ComputeInput in = ComputeInput::from_cpu(t, LayoutKind::image);
    std::printf("in: cpu=%d gpu=%d\n", in.has_cpu(), in.has_gpu());

    // ② 走设备感知路径
    ComputeOutput out = forward_device(in);
    std::printf("out: device=%d cpu=%d gpu=%d\n",
                out.device == compute::compute_device::CPU,
                out.has_cpu(), out.has_gpu());
    return 0;
}
```

预期输出：

```text
in: cpu=1 gpu=0
out: device=1 cpu=1 gpu=0
```


## 7. 常见问题

**`has_cpu()` 为什么和 `device` 标记可能不一致？**

`has_cpu()` 只看 `cpu.size() > 0`，`device` 是单独的标记字段。工厂函数保证两者一致，手工构造时不一致时以数据字段为准。

**`from_gpu` 的输入能直接喂给只支持 CPU 的旧接口吗？**

不能。`from_gpu` 的结果 `has_cpu()` 为 false，`cpu` 字段为空。旧接口走 `forward(const Tensor&)` 契约，需要先经 compute_context 把数据读回到 CPU Tensor。

**结果在 GPU 还是 CPU 怎么判断？**

先看 `has_gpu()`：为 true 说明 dispatch 成功且数据留在 GPU（`gpu_result` 路径）；否则看 `has_cpu()`。`device` 标记与两个工厂函数的产出一致，可用作快速分支，见 [§5.1](#51-构造结果与字段状态矩阵)。

**`from_gpu` 会拷贝显存数据吗？**

不会。它调用 `GpuTensor::share_buffer()`，共享 `buffer_` 所有权，无显存拷贝也无主机拷贝。细节见 [gpu_tensor.md §4.3](./gpu_tensor.md)。
