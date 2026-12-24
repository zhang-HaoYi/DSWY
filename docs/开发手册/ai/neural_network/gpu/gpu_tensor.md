# gpu_tensor

> 模块文件：include/AI/neural_network/gpu/gpu_tensor.h（全部实现内联在头文件中，无对应 .cpp）
> 职责：GPU 张量，承载显存缓冲、元素计数、布局标记、存储精度标记与可选主机镜像。
> 交叉链接：[../README.md](../README.md)、[compute_io.md](./compute_io.md)、[gpu_operator.md](./gpu_operator.md)、[../core/layout.md](../core/layout.md)、[../compute/compute_context.md](../compute/compute_context.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

GpuTensor 是神经网络分支里算子之间传递 GPU 数据的载体。它只负责持有数据与描述数据（元素数、布局、存储精度、可选形状），不做任何设备操作。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 持有显存缓冲 | GpuTensor | `std::shared_ptr<rhi::buffer>` 共享所有权，可多算子复用 |
| 持有主机镜像 | GpuTensor | `host_data_` 可选，仅在上传/读回时填充 |
| 上传 / 读回 | compute_context | GpuTensor 不内嵌传输逻辑，由持有 device 的 compute_context 执行，见 [../compute/compute_context.md](../compute/compute_context.md) |
| 布局校验 | core/layout | 布局枚举与兼容性校验定义在 [../core/layout.md](../core/layout.md)，本模块只携带标记 |

设计要点（均与头文件实现一致）：

1. 自建类型，不依赖旧框架 AI/network 类型，避免新分支被旧分支污染。
2. 全程 RAII，无裸 new 持有；缓冲生命周期由 shared_ptr 管理。
3. `host_data_` 恒为 float 容器。fp16 张量的边界转换收口在 compute_context 的 upload/download，本类不参与。
4. 存储精度 `dtype` 描述 GPU 缓冲侧的元素存储方式，缺省 fp32 与既有调用点位级一致。
5. `host_data_` 不是读回的必经之路：`compute_context::download_from_gpu_into`（T10）把 GPU 结果直接写入调用方缓冲（如 `Tensor::data()`），此时 `host_data_` 保持原样（通常为空），不会自动填充。依赖 `host_data_` 的消费者须走 `download_from_gpu`，见 [../compute/compute_context.md](../compute/compute_context.md) §4.8。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/gpu/gpu_tensor.h"
```

头文件内部引入树：

```text
gpu_tensor.h
├── #include <vector>                        → std::vector（主机镜像、形状）
├── #include <cstddef>                       → size_t
├── #include <cstdint>                       → uint32_t（fp16 字节计算）
├── #include <memory>                        → std::shared_ptr
└── #include "AI/neural_network/core/layout.h" → LayoutKind（见 ../core/layout.md §3）
```

依赖说明：

| 依赖 | 方式 | 说明 |
|---|---|---|
| `rhi::buffer` | 前置声明 `namespace rhi { class buffer; }` | 本头不引入其定义；构造或解引用真实缓冲对象时由使用方引入 rhi 侧头文件 |
| `AI::neural_network::LayoutKind` | 头文件引入 | 定义于 include/AI/neural_network/core/layout.h |
| 标准库 | `<vector> <cstddef> <cstdint> <memory>` | 无平台相关头 |

本模块无编译单元，不产生目标文件。`set_host` 为模板成员（模板参数 `Alloc`），兼容 `std::vector<float, AlignedAllocator<...>>` 等自定义分配器容器。

## 3. 类型定义

### 3.1 GpuDType

GPU 张量存储精度枚举，描述 GPU 缓冲侧的元素存储（P0 混合精度基础设施）。

| 枚举值 | 含义 | 典型触发场景 |
|---|---|---|
| `GpuDType::fp32` | 4 字节/元素，float 存储 | 缺省值；autocast 关闭时与现状位级一致 |
| `GpuDType::fp16` | packed 2 字节/元素，每 uint32 字存 2 个 half | autocast 路线 P2/P3，缓冲字节数按 word 取整 |

> ⚠️ `host_data_` 恒为 float，与 `dtype` 无关。`dtype` 只描述 GPU 缓冲侧存储，CPU 侧（loss、算子 CPU 分支）始终按 fp32 读写。

### 3.2 GpuTensor 字段

类定义于 `AI::neural_network::gpu` 命名空间。私有成员与默认值：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `buffer_` | `std::shared_ptr<rhi::buffer>` | 空 | GPU 显存缓冲，共享所有权 |
| `host_data_` | `std::vector<float>` | 空 | 可选 CPU 镜像，恒 float |
| `element_count_` | `size_t` | `0` | 元素计数 |
| `layout_` | `LayoutKind` | `LayoutKind::image` | 布局标记，取值见 [../core/layout.md §3](../core/layout.md) |
| `shape_` | `std::vector<size_t>` | 空 | 可选形状信息，供 BN 等需要 B/C/H/W 的算子使用 |
| `dtype_` | `GpuDType` | `GpuDType::fp32` | GPU 缓冲存储精度 |

默认构造 `GpuTensor() = default;` 得到的对象没有任何数据，`element_count()` 为 0，`has_gpu_buffer()` 与 `has_host()` 均为 false。

## 4. API 参考

### 4.1 设置类

#### `set_buffer`

```cpp
void set_buffer(std::shared_ptr<rhi::buffer> buf, size_t element_count,
                LayoutKind layout = LayoutKind::image,
                GpuDType dtype = GpuDType::fp32);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `buf` | `std::shared_ptr<rhi::buffer>` | 显存缓冲，可传入 buffer_pool 或 manual 分配的缓冲；按值传入后 move 进成员 |
| `element_count` | `size_t` | 元素计数 |
| `layout` | `LayoutKind` | 布局标记，缺省 `image` |
| `dtype` | `GpuDType` | GPU 缓冲存储精度，缺省 `fp32` |

流程（与实现一致）：依次把 `buf` move 给 `buffer_`，写入 `element_count_`、`layout_`、`dtype_`。不触碰 `host_data_` 与 `shape_`。

> ⚠️ 该函数不清空 `host_data_`。若先前 `set_host` 填过镜像，镜像与新缓冲并存，`has_host()` 仍为 true。需要清除镜像时显式 `host_data().clear()`。

#### `set_host`

```cpp
template <typename Alloc>
void set_host(const std::vector<float, Alloc>& data,
              LayoutKind layout = LayoutKind::image);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `data` | `const std::vector<float, Alloc>&` | 任意 float 容器（含 aligned_vector） |
| `layout` | `LayoutKind` | 布局标记，缺省 `image` |

流程：`host_data_.assign(data.begin(), data.end())` 全量拷贝，`element_count_` 取 `host_data_.size()`，写入 `layout_`。不改写 `dtype_`，缺省构造的张量经 `set_host` 后仍是 `fp32`。

#### `set_shape`

```cpp
void set_shape(const std::vector<size_t>& shape);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `shape` | `const std::vector<size_t>&` | 形状维列表，语义由消费算子解释（如 BN 用 B/C/H/W） |

流程：整体赋值 `shape_`。传入空 vector 等价于清除形状信息。

#### `set_dtype` / `set_layout`

```cpp
void set_dtype(GpuDType d);
void set_layout(LayoutKind l);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `d` | `GpuDType` | 目标存储精度 |
| `l` | `LayoutKind` | 目标布局 |

> ⚠️ `set_dtype` 只改标记，不转换缓冲内容，也不重算字节数。若缓冲已按 fp32 分配而改标 fp16，`size_bytes()` 会与实际分配失配。先按目标 dtype 分配缓冲，再用 `set_buffer(..., dtype)` 一并设置。

### 4.2 查询类

| 签名 | 返回 | 说明 |
|---|---|---|
| `const std::vector<size_t>& shape() const` | 形状引用 | 原样返回 `shape_` |
| `bool has_shape() const` | `bool` | `!shape_.empty()` |
| `bool has_gpu_buffer() const` | `bool` | `static_cast<bool>(buffer_)`，缓冲指针非空即 true |
| `bool has_host() const` | `bool` | `!host_data_.empty()` |
| `std::shared_ptr<rhi::buffer>& buffer()` | 可变引用 | 可直接替换或清空缓冲（两组重载，const 版返回 const 引用） |
| `const std::shared_ptr<rhi::buffer>& buffer() const` | const 引用 | 同上 |
| `rhi::buffer* buffer_ptr() const` | 裸指针 | `buffer_.get()`，可能为 nullptr |
| `const std::vector<float>& host_data() const` | const 引用 | 主机镜像（两组重载） |
| `std::vector<float>& host_data()` | 可变引用 | 同上 |
| `size_t element_count() const` | `size_t` | 元素计数 |
| `size_t size_bytes() const` | `size_t` | GPU 缓冲字节数，公式见 [§5.1](#51-size_bytes-计算) |
| `GpuDType dtype() const` | `GpuDType` | 存储精度 |
| `LayoutKind layout() const` | `LayoutKind` | 布局标记 |

### 4.3 复用与生命周期

#### `share_buffer`

```cpp
GpuTensor share_buffer() const;
```

返回一个共享同一 GPU 缓冲的新 GpuTensor，不拷贝 `host_data_`。复制的字段：`buffer_`、`element_count_`、`layout_`、`shape_`、`dtype_`。用途是多算子复用前层输出，GPU→GPU 链中后算子仍可据 `shape_` 解析 B/C/H/W。

> ⚠️ `host_data_` 不随共享复制。共享出来的张量 `has_host()` 为 false；若后续算子需要 CPU 侧数据，需另行填充或走 compute_context 读回。

#### `reset`

```cpp
void reset();
```

调用 `buffer_.reset()` 仅清空 GPU 缓冲。`host_data_`、`element_count_`、`layout_`、`shape_`、`dtype_` 全部保留。归还到调用方给回的池属调用方职责（release 语义在池侧），此处不做归还登记。

> ⚠️ `reset()` 后 `element_count()` 不归零，`size_bytes()` 仍按旧计数返回字节数。若要把张量恢复到可重用的空状态，需补 `set_host({}, ...)` 或显式处理其余字段。

## 5. 行为详解

### 5.1 size_bytes 计算

| dtype | 公式 | 说明 |
|---|---|---|
| `fp32` | `element_count × sizeof(float)` | 与旧公式逐位相同，autocast 关闭轨零变化 |
| `fp16` | `((element_count + 1) / 2) × sizeof(uint32_t)` | packed half 存储，按 word 取整 |

> ⚠️ fp16 必须按 word 取整。奇数长度时末字的高半字半空，若误用 `element_count × 2` 计算会少 2 字节；写端（含原子半字写）按 word 对齐落盘会越界 2 字节。偶数长度时两式相等。该规则与 [fp16_select.md](../gpu/shaders/fp16_select.md) 记录的 packed 奇数长度陷阱是同一约定的分配侧对应项。

fp16 例：`element_count = 5` 时 `size_bytes() = (5+1)/2 × 4 = 12` 字节，前 5 个元素占 10 字节，末 2 字节为未使用半字。

### 5.2 字段写入矩阵

| 函数 | buffer_ | host_data_ | element_count_ | layout_ | shape_ | dtype_ |
|---|---|---|---|---|---|---|
| `set_buffer` | 写入 | 不动 | 写入 | 写入 | 不动 | 写入 |
| `set_host` | 不动 | 拷贝写入 | 取容器大小 | 写入 | 不动 | 不动 |
| `set_shape` | 不动 | 不动 | 不动 | 不动 | 写入 | 不动 |
| `set_dtype` | 不动 | 不动 | 不动 | 不动 | 不动 | 写入 |
| `set_layout` | 不动 | 不动 | 不动 | 写入 | 不动 | 不动 |
| `share_buffer`（返回新对象） | 共享 | 空 | 复制 | 复制 | 复制 | 复制 |
| `reset` | 清空 | 不动 | 不动 | 不动 | 不动 | 不动 |

### 5.3 精度与主机镜像的关系

| 场景 | GPU 缓冲 | host_data_ | dtype | 边界转换位置 |
|---|---|---|---|---|
| 常规 CPU 初始化 | 未分配 | float 数据 | fp32 | 无 |
| fp16 autocast | packed half | float 数据 | fp16 | compute_context upload/download（P2 落地） |
| GPU 常驻缓存 | 已分配 | 空 | fp32 或 fp16 | 仅在需要读回时填充 host_data_ |
| 直写下载（T10） | 已分配 | 保持原样（通常空） | fp32 或 fp16 | `download_from_gpu_into` 直接写调用方缓冲，不填 host_data_ |

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 主机数据初始化与查询

```cpp
#include <cstdio>
#include <vector>
#include "AI/neural_network/gpu/gpu_tensor.h"

int main() {
    using AI::neural_network::gpu::GpuTensor;
    using AI::neural_network::gpu::GpuDType;

    // ① 主机镜像初始化
    GpuTensor t;
    std::vector<float> data(5, 1.0f);
    t.set_host(data, AI::neural_network::LayoutKind::image);
    t.set_shape({1, 5, 1, 1});

    std::printf("count=%zu host=%d shape=%d\n",
                t.element_count(), t.has_host(), t.has_shape());

    // ② fp16 字节数按 word 取整
    t.set_dtype(GpuDType::fp16);
    std::printf("size_bytes=%zu\n", t.size_bytes());
    return 0;
}
```

预期输出：

```text
count=5 host=1 shape=1
size_bytes=12
```

### 6.2 共享缓冲给下游算子

```cpp
#include "AI/neural_network/gpu/gpu_tensor.h"

using AI::neural_network::gpu::GpuTensor;

// 下游算子只读共享张量，不关心缓冲来源
void feed_next(const GpuTensor& shared);

void chain(GpuTensor& prev, std::shared_ptr<rhi::buffer> buf) {
    prev.set_buffer(buf, /*element_count=*/1024,
                    AI::neural_network::LayoutKind::image);
    prev.set_shape({1, 3, 32, 32});

    GpuTensor shared = prev.share_buffer();  // 共享 buffer_，含 shape_ 与 dtype_
    feed_next(shared);                       // shared.has_host() == false
}
```

## 7. 常见问题

**fp16 张量的字节数为什么不能用 `element_count × 2`？**

packed half 存储按 uint32 字组织，每字 2 个元素。奇数长度时最后一个字的高半字空置，实际分配必须凑满整个字，否则写端按 word 对齐落盘越界 2 字节。实现给出的公式是 `((element_count + 1) / 2) * sizeof(uint32_t)`，见 [§5.1](#51-size_bytes-计算)。

**`set_host` 会把 dtype 改成 fp32 吗？**

不会。`set_host` 只写 `host_data_`、`element_count_` 和 `layout_`，`dtype_` 原样保留。主机镜像恒为 float，fp16 转换由 compute_context 的 upload/download 处理。

**`share_buffer` 和复制 GpuTensor 有什么差别？**

`share_buffer` 共享 `buffer_` 所有权且不拷贝 `host_data_`，返回对象的主机镜像为空。语义见 [§4.3](#43-复用与生命周期)。直接拷贝 GpuTensor 会连同 `host_data_` 一起复制，缓存复用场景通常不需要这份拷贝。

**`reset()` 之后能直接重新 `set_buffer` 吗？**

可以，`set_buffer` 会整体覆盖 `buffer_`、`element_count_`、`layout_`、`dtype_`。注意 `reset()` 不清 `element_count_` 与 `host_data_`，若后续逻辑依赖 `has_host()` 或旧计数，需要显式清理。
