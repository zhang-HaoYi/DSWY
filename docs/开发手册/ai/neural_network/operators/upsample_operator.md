# upsample_operator

> 模块文件：include/AI/neural_network/operators/upsample_operator.h（声明）+ src/AI/neural_network/operators/upsample_operator.cpp（实现）
> 职责：最近邻上采样算子，前向按 `scale_factor` 把 H/W 各放大整数倍，反向把 `scale_factor x scale_factor` 块的梯度求和还原，无训练参数，带 GPU 前向与 gather 式 GPU 反向。
> 交叉链接：[../README.md](../README.md)、[../core/operator.md](../core/operator.md)、[../gpu/gpu_operator.md](../gpu/gpu_operator.md)、[../gpu/shaders/upsample_shader.md](../gpu/shaders/upsample_shader.md)、[detect_head_operator.md](./detect_head_operator.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

UpsampleOperator 是无参数的空间上采样算子，`type()` 返回 `upsample`，用在检测头的多尺度融合前放大特征图。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 最近邻上采样与梯度还原 | 本模块 | CPU 全实现 |
| GPU 上采样核 | [../gpu/shaders/upsample_shader.md](../gpu/shaders/upsample_shader.md) | 前向逐元素复制，反向 gather 累加 |
| 参数管理 | [../core/operator.md](../core/operator.md) | 无参数，`parameters()` 恒空 |

设计要点：

1. 只支持 `nearest` 模式。构造时可传其他字符串，但前向、反向与 GPU 核都会以 `unsupported` 拒绝。
2. 支持 `[C,H,W]` 与 `[N,C,H,W]`，输出 rank 不变，H/W 各乘 `scale_factor`。
3. 反向不需要前向数据，只需缓存的输入形状，因此 `sync` 零数据下载，只补 shape。
4. GPU 反向用 gather 累加（每输入一线程，无原子操作），与 CPU 的 `(sh,sw)` 求和顺序一致。
5. 全程 `mylib::result`，不抛异常。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/operators/upsample_operator.h"
```

头文件内部引入树：

```text
upsample_operator.h
├── #include "AI/neural_network/core/operator.h"      → OperatorBase
├── #include "AI/neural_network/core/tensor.h"        → Tensor
├── #include "AI/neural_network/gpu/gpu_operator.h"   → gpu::GpuOperator / ComputeInput / ComputeOutput
└── #include <string> <vector> <random>
```

实现文件追加引入：

```text
upsample_operator.cpp
├── #include "AI/neural_network/registry/operator_registry.h"
├── #include "AI/neural_network/compute/compute_context.h"
├── #include "AI/neural_network/gpu/shaders/upsample_shader.h"
├── #include "AI/neural_network/gpu/shaders/fp16_select.h"
├── #include "AI/neural_network/compute/gpu_path_telemetry.h"
└── #include <nlohmann/json.hpp> <algorithm> <string>
```

链接目标：静态库 `mylib_ai_neural_network`。

## 3. 类型定义

本模块只定义 `UpsampleOperator`，无新 enum 与 struct。

结构参数：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| scale_factor | int | 2 | 上采样倍数，必须大于 0 |
| mode | std::string | `"nearest"` | 上采样模式，仅 `nearest` 可执行 |

序列化格式（JSON）：

| 键 | 类型 | 说明 |
|---|---|---|
| scale_factor | int | 上采样倍数 |
| mode | string | 上采样模式 |

## 4. API 参考

### 4.1 构造与结构参数

```cpp
UpsampleOperator();                                                  // sf=2, nearest
UpsampleOperator(int scale_factor, const std::string& mode = "nearest");
int scale_factor() const;
const std::string& mode() const;
```

构造不做校验，非法值在 forward/backward 时被拒绝。访问器直接返回成员。

### 4.2 forward

```cpp
mylib::result<Tensor> forward(const Tensor& input) override;
```

| 参数 | 说明 |
|---|---|
| input | `[C,H,W]` 或 `[N,C,H,W]` 张量 |

成功值：同 rank 输出，`H_out = H * scale_factor`、`W_out = W * scale_factor`。

失败值：

| 失败点 | 返回 |
|---|---|
| `ndim` 不是 3 或 4 | `invalid_argument` |
| `mode_ != "nearest"` | `unsupported`（消息注明仅支持 nearest） |
| `scale_factor_ <= 0` | `invalid_argument` |

处理流程（与实现一致）：

1. 依次校验维度、模式、倍数。
2. 缓存 `cached_input_shape_ = input.shape()`。
3. 3D 与 4D 各自按 `(sh, sw)` 双层循环把每个输入元素复制到输出的 `scale_factor x scale_factor` 块。
4. 返回输出。

### 4.3 backward

```cpp
mylib::result<Tensor> backward(const Tensor& grad_output) override;
```

| 参数 | 说明 |
|---|---|
| grad_output | 与前向输出同形状的上游梯度 |

成功值：与前向输入同形状的梯度，每个输入位置的值是对应 `scale_factor x scale_factor` 块的梯度之和。

失败值：

| 失败点 | 返回 |
|---|---|
| `cached_input_shape_` 为空 | `not_initialized` |
| `mode_ != "nearest"` | `unsupported` |
| grad_output 形状与缓存输入推导的输出形状不一致 | `invalid_argument`（消息注明梯度形状不匹配缓存输入形状） |

处理流程（与实现一致）：

1. 检查缓存形状与模式。
2. 3D 与 4D 各自校验 grad_output 每一维等于 `cached_input_shape_` 各维乘以 `scale_factor`（非空间维不变）。
3. 对每个输入位置累加其输出块内 `sf*sf` 个梯度值，写入 grad_input。

> ⚠️ CPU backward 对 grad_output 做了完整形状校验，这一点与部分算子只比对元素数不同，形状不匹配会响亮报 `invalid_argument` 而不会静默错算。

### 4.4 init_params 与 parameters

```cpp
mylib::result<void> init_params(std::mt19937& /*rng*/) override;   // 头文件内联
const std::vector<Parameter*>& parameters() override;
```

无参数，`init_params` 恒成功，`parameters()` 恒为空列表。

### 4.5 serialize / deserialize

```cpp
mylib::result<std::string> serialize() const override;
mylib::result<void> deserialize(const std::string& data) override;
```

| 操作 | 成功值 | 失败值 |
|---|---|---|
| serialize | JSON `{"scale_factor":..,"mode":".."}` | 无 |
| deserialize | 成功 | `parse_error`（JSON 解析或字段转换异常） |

两个键都可选，缺失保留当前值。deserialize 不校验取值，`scale_factor` 解析为 0 或负数会在 forward 时被拦。

### 4.6 GPU 接口

```cpp
bool supports_gpu() const override { return true; }
bool gpu_kernel_supported() const override;
mylib::result<gpu::ComputeOutput> forward_device(const gpu::ComputeInput& in) override;
mylib::result<gpu::GpuTensor> backward_gpu_tensor(const gpu::GpuTensor& grad_output) override;
bool sync_cpu_backward_cache_from_gpu() override;
```

`gpu_kernel_supported()` 只在 `mode == "nearest" && scale_factor > 0` 时为 true。非 nearest 时 `run_gpu_forward` 入口即失败，`forward_device` 走 CPU 回退，而 CPU `forward` 同样以 `unsupported` 拒绝，两条路径语义一致。

`forward_device` 处理流程（与实现一致）：

1. from_cpu 输入时记录单图 H/W 到 `gpu_in_h_`/`gpu_in_w_`（GPU-only 链由 `forward_gpu_impl` 用输入 shape 推导）。
2. GPU 核成功：补 `cached_input_shape_`（from_cpu 免费拷贝；GPU-only 优先取 `gpu_input_cache_` 的 shape，否则从输出 shape 除以 `scale_factor` 还原），返回 GPU 结果。
3. GPU 失败且无 CPU 输入：清空 `gpu_output_cache_` 后返回 `internal_error`（消息注明 GPU 回退缺少 CPU 输入）。
4. GPU 失败且有 CPU 输入：`diagnostics::note_gpu_fallback` 记账，走 CPU `forward`，成功返回 CPU 结果，失败原样转发。

`backward_gpu_tensor` 守卫与错误：

| 失败点 | 返回 |
|---|---|
| GPU 上下文不可用 | `unavailable` |
| 非 nearest 或 `scale_factor <= 0` | `unsupported` |
| grad_output 无 GPU 缓冲或元素数为 0 | `invalid_argument` |
| 输入几何未知（前向未记录且 grad 无 shape 可反推） | `unavailable`（消息注明回退 CPU） |
| 梯度元素数与几何不自洽 | `invalid_argument` |
| 推导的输入尺寸为 0 | `invalid_argument` |
| 输出分配、shader 设置、调度失败 | `internal_error` |

反向核输出形状设为输入几何（dy 的 H/W 除以 sf 还原），dX 保持 GPU 驻留。旧通道 `backward_gpu_impl`（CPU 梯度进出）供 `run_gpu_backward` 使用，同样只在 nearest 下工作。

`sync_cpu_backward_cache_from_gpu()`（与实现一致）：

1. `cached_input_shape_` 非空直接返回 true。
2. `gpu_input_cache_` 带 shape 则拷贝为 `cached_input_shape_` 并返回 true。
3. 无 shape 可用返回 false（CPU 反向缺形状无法安全执行）。

## 5. 行为详解

### 5.1 边界行为

| 场景 | 行为 |
|---|---|
| `scale_factor = 1` | 恒等拷贝，反向块求和退化为单点取值 |
| `scale_factor <= 0` | forward / backward / GPU 核都拒绝 |
| 非 nearest 模式 | 全部执行路径报 `unsupported` |
| grad 形状与缓存不符 | `invalid_argument`，不静默错算 |
| GPU-only 链无 shape | 反向报 `unavailable` 回退 CPU |

### 5.2 几何推导

GPU 路径的输出几何 `out_elements = out_c * (in_h*sf) * (in_w*sf)`，`out_c = element_count / (in_h*in_w)`。`prepare_upsample_geometry` 在 scale、H/W 或元素数不自洽时返回 false，调用方回退 CPU。反向的几何优先用前向记录的 `gpu_in_h_`/`gpu_in_w_`，缺失时从 grad_output 的 shape 除以 sf 反推。

### 5.3 CPU 与 GPU 梯度顺序

GPU 反向是 gather 累加：每个输入位置一线程，把输出块内的梯度求和，无原子操作，浮点求和顺序与 CPU 的 `(sh,sw)` 双层循环一致，数值路径同源。

### 5.4 错误码对照

| 错误码 | 触发点 |
|---|---|
| invalid_argument | forward 维度或 scale_factor 非法；backward 梯度形状不匹配；GPU 反向 grad 缓冲/元素数/推导尺寸非法 |
| unsupported | 非 nearest 模式（forward、backward、GPU 核） |
| not_initialized | backward 未先 forward |
| parse_error | deserialize 解析失败 |
| unavailable | GPU 上下文不可用；GPU 反向输入几何未知 |
| internal_error | GPU 回退缺 CPU 输入；GPU 分配、shader、调度失败 |

### 5.5 并发与缓存

实例内只有 `cached_input_shape_`、`gpu_in_h_`、`gpu_in_w_` 三个轻量缓存，没有数据张量缓存。同一实例仍不可并发前后向（写缓存），不同实例互不影响。sync 不产生数据下载，是回退 CPU 反向里最便宜的一类。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 典型用法

```cpp
#include "AI/neural_network/operators/upsample_operator.h"
#include "AI/neural_network/core/tensor.h"

using AI::neural_network::Tensor;
using AI::neural_network::operators::UpsampleOperator;

int main() {
    UpsampleOperator up(2, "nearest");
    Tensor x({1, 16, 8, 8});       // [N,C,H,W]
    auto y = up.forward(x);        // [1, 16, 16, 16]
    if (!y.ok()) return 1;

    Tensor dy({1, 16, 16, 16}, 1.0f);
    auto dx = up.backward(dy);     // [1, 16, 8, 8]，每位置值为 4
    return dx.ok() ? 0 : 1;
}
```

### 6.2 3D 输入

```cpp
UpsampleOperator up(2);
Tensor x({16, 8, 8});              // [C,H,W]
auto y = up.forward(x);            // [16, 16, 16]
```

### 6.3 错误处理范式

```cpp
#include "AI/neural_network/operators/upsample_operator.h"
#include "mylib/result.hpp"

using AI::neural_network::Tensor;
using AI::neural_network::operators::UpsampleOperator;

bool forward_or_false(UpsampleOperator& up, const Tensor& x, Tensor& y_out) {
    auto y = up.forward(x);
    if (!y.ok()) {
        switch (y.error()) {
            case mylib::error_code::unsupported:
                // 改用 nearest 模式
                return false;
            case mylib::error_code::invalid_argument:
                // 维度或 scale_factor 非法
                return false;
            default:
                return false;
        }
    }
    y_out = y.value();
    return true;
}
```

## 7. 常见问题

**Q：能用 bilinear 上采样吗？**

不能。mode 只接受 `"nearest"`，其余模式在 CPU 前向与 GPU 核都报 `unsupported`。构造函数不拦截该字符串，但没有任何执行路径支持它。

**Q：GPU 前向后走 CPU 反向需要下载数据吗？**

不需要。最近邻反向只依赖输入形状，`sync_cpu_backward_cache_from_gpu()` 只补 `cached_input_shape_`，没有数据传输。形状拿不到时 sync 返回 false，调用方改走 GPU 反向或重跑前向。

**Q：反向为什么是块求和而不是平均？**

前向把一个输入元素复制到 `sf*sf` 个输出位置，链式法则要求把这些位置的上游梯度全部加回该输入元素，平均会缩小梯度。示例 6.1 中全 1 梯度回传后每个输入位置得到 4（2x2 块求和）。

**Q：`scale_factor` 传 0 会除零吗？**

不会。forward 与 GPU 反向都显式拒绝 `scale_factor <= 0`。deserialize 写入 0 也会在第一次执行时被拦。
