# concat_operator

> 模块文件：include/AI/neural_network/operators/concat_operator.h（声明）+ src/AI/neural_network/operators/concat_operator.cpp（实现）
> 职责：多输入张量沿指定维度拼接，支持多输入前反向与 GPU concat shader 快路径，无训练参数。
> 交叉链接：[../README.md](../README.md)、[../core/operator.md](../core/operator.md)、[../gpu/shaders/concat_shader.md](../gpu/shaders/concat_shader.md)、[../gpu/shaders/fp16_select.md](../gpu/shaders/fp16_select.md)、[../registry/operator_registry.md](../registry/operator_registry.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

ConcatOperator 把多个张量沿 `dim_` 拼接，反向按前向记录的各输入 dim 大小切回梯度。默认 `dim_ = 1`（通道维），注册类型串 `"concat"`。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 拼接与梯度切分 | 本模块 | CPU 循环实现，前缀/后缀乘积定位元素 |
| GPU 拼接核 | [../gpu/shaders/concat_shader.md](../gpu/shaders/concat_shader.md) | `k_concat_forward_*`，最多 8 输入 |
| fp32/fp16 选核 | [../gpu/shaders/fp16_select.md](../gpu/shaders/fp16_select.md) | 按输入存储精度选变体 |

设计要点：

1. 无参数算子，`parameters()` 返回空列表，`init_params` 直接成功。
2. 单输入或 `forward(const Tensor&)` 兼容接口不拼接，原样返回输入。
3. 前向缓存 `cached_split_sizes_` 与 `cached_input_shape_`，`backward_multi` 据此切梯度。
4. GPU 路径要求全部输入在 GPU 且不超过 8 个，其余情形统一 CPU 回退并记账。
5. 全程 `mylib::result`，不抛异常。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/operators/concat_operator.h"
```

头文件内部引入树：

```text
concat_operator.h
├── #include "AI/neural_network/core/operator.h"      → OperatorBase / OperatorConfig
├── #include "AI/neural_network/core/tensor.h"        → Tensor
├── #include "AI/neural_network/gpu/compute_io.h"     → 调度配置类型
├── #include "AI/neural_network/gpu/gpu_tensor.h"     → gpu::GpuTensor
├── #include "AI/neural_network/gpu/gpu_operator.h"   → gpu::GpuOperator / ComputeInput / ComputeOutput
└── #include <vector> <random> <string>
```

实现文件追加引入：

```text
concat_operator.cpp
├── #include "AI/neural_network/operators/concat_operator.h"
├── #include "AI/neural_network/registry/operator_registry.h"
├── #include "AI/neural_network/compute/compute_context.h"
├── #include "AI/neural_network/compute/gpu_path_telemetry.h"
├── #include "AI/neural_network/gpu/shaders/concat_shader.h"
├── #include "AI/neural_network/gpu/shaders/fp16_select.h"
├── #include "mylib/result.hpp"
└── #include <sstream> <algorithm> <numeric>
```

链接目标为静态库 `mylib_ai_neural_network`。

## 3. 类型定义

本模块不定义独立类型。构造与结构状态：

| 成员 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `dim_` | `int` | 1 | 拼接维度，`dim()` 可读 |
| `parameters_` | `std::vector<Parameter*>` | 空 | 无参数 |
| `cached_split_sizes_` | `std::vector<size_t>` | 空 | 各输入在 dim 维的大小 |
| `cached_input_shape_` | `std::vector<size_t>` | 空 | 参考输入形状（非拼接维全同） |

`serialize` 输出 `{"dim":N}`，`deserialize` 用字符串查找解析 `"dim"` 字段后 `std::stoi` 赋值，找不到字段则保持现状并返回成功。

## 4. API 参考

### 4.1 构造

```cpp
ConcatOperator();          // dim = 1
explicit ConcatOperator(int dim);
```

无 setup 通路，拼接维度只由构造函数与 `deserialize` 决定。

### 4.2 forward / forward_multi

```cpp
mylib::result<Tensor> forward(const Tensor& input) override;
mylib::result<Tensor> forward_multi(const std::vector<Tensor>& inputs) override;
```

`forward` 是兼容接口：缓存 `cached_input_shape_` 与 `cached_split_sizes_ = {input.dim(dim_)}` 后原样返回输入。`forward_multi` 失败分支：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| 输入列表为空 | `invalid_argument` | concat forward_multi: 输入列表为空 |
| `dim_` 越界 | `invalid_argument` | concat forward_multi: dim 超出维度范围 |
| 各输入 rank 不一致 | `invalid_argument` | concat forward_multi: 输入维度数不一致 |
| 非拼接维尺寸不一致 | `invalid_argument` | concat forward_multi: 输入形状在非拼接维度上不一致 |

单元素列表直接返回该输入。多输入时先按参考形状校验，再缓存各输入 dim 大小，输出形状为参考形状把 dim 维换成各输入之和，逐段拷贝拼接。

### 4.3 backward / backward_multi

```cpp
mylib::result<Tensor> backward(const Tensor& grad_output) override;
mylib::result<std::vector<Tensor>> backward_multi(const Tensor& grad_output) override;
```

`backward` 是兼容接口，直接成功返回梯度本身。`backward_multi` 失败分支：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| 无前向缓存 | `invalid_argument` | concat backward_multi: 未找到前向缓存，请先调用 forward_multi |

切分按 `prefix × total_dim × suffix` 的输出线性布局定位：对每个输入 i，把输出区间 `[offset, offset+dim_size)` 段拷进形状为 `cached_input_shape_` 把 dim 维换成 `dim_size` 的新张量。`prefix` 是 dim 之前维的乘积，`suffix` 是 dim 之后维的乘积。

> ⚠️ `backward` 兼容接口不做切分，返回的是完整梯度。多输入场景必须用 `backward_multi`，否则下游拿不到各自形状的梯度。

### 4.4 GPU 多输入前向

```cpp
mylib::result<gpu::ComputeOutput>
forward_multi_device(const std::vector<gpu::ComputeInput>& inputs) override;
bool supports_gpu() const override { return true; }
```

处理流程：

1. 输入列表为空返回 `invalid_argument`（"concat forward_multi_device: 输入列表为空"）。
2. 全部输入带 GPU 缓冲、输入数 ≤ 8、`compute_context` 可用时走 `k_concat_forward_glsl/hlsl` 及 fp16 变体（选核经 fp16_select），分支数据零下载，push 布局见 [../gpu/shaders/concat_shader.md](../gpu/shaders/concat_shader.md)。
3. 其余情形统一走 `cpu_fallback`：经 `diagnostics::note_gpu_fallback` 记账（含 GPU 输入时提示“将触发下载”），GPU-only 输入先下载成 CPU Tensor，再调 `forward_multi`，返回 CPU 结果。
4. dim 维大小收集遇到既无 shape 又无法推断维长的输入时也走同一 `cpu_fallback`，两条路径语义逐字相同。

GPU 路径失败点：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| GPU 输入下载失败 | `internal_error` | concat forward_multi_device: GPU 输入下载失败 |
| 输入既无 CPU 也无 GPU 数据 | `invalid_argument` | concat forward_multi_device: 输入无数据 |
| 形状信息不足或 dim 越界 | `invalid_argument` | concat forward_multi_device: 形状信息不足 |
| 输出分配失败 | `internal_error` | concat forward_multi_device: 输出分配失败 |
| 着色器设置失败 | `internal_error` | concat forward_multi_device: 设置着色器失败 |
| 描述符集创建失败 | `internal_error` | concat forward_multi_device: 创建描述符集失败 |
| 调度失败 | `internal_error` | 消息含调度器错误 |

### 4.5 无参接口

```cpp
const std::vector<Parameter*>& parameters() override;   // 空
std::string type() const override;                       // "concat"
mylib::result<void> init_params(std::mt19937&) override; // 恒成功
mylib::result<std::string> serialize() const override;   // {"dim":N}
mylib::result<void> deserialize(const std::string&) override;
int dim() const;
```

## 5. 行为详解

### 5.1 错误码对照表

| 失败点 | 返回错误码 |
|---|---|
| forward_multi 输入校验、backward_multi 无缓存、GPU 形状守卫 | `invalid_argument` |
| GPU 下载、分配、着色器、描述符、调度失败 | `internal_error` |
| forward / backward 兼容接口 | 无失败路径 |
| init_params / serialize | 无失败路径 |

### 5.2 兼容接口与多输入接口对照

| 场景 | 正确接口 | 兼容接口行为 |
|---|---|---|
| 多输入拼接 | `forward_multi` | 不适用 |
| 多输入梯度切分 | `backward_multi` | `backward` 返回完整梯度，不切分 |
| 单输入透传 | 两者皆可 | `forward` 原样返回输入 |

### 5.3 GPU 走核条件

| 条件 | 结果 |
|---|---|
| 全部输入有 GPU 缓冲、≤8 个、上下文可用 | concat shader，零传输 |
| 任一输入在 CPU | CPU 回退，GPU 输入下载后拼接 |
| 输入数 > 8 | CPU 回退 |
| 上下文不可用 | CPU 回退 |
| dim 维长不可推断 | CPU 回退 |

shader 的 binding 约束是 8 个输入槽（binding 0-7）加输出（binding 8），未用槽位绑定方式见 [../gpu/shaders/concat_shader.md](../gpu/shaders/concat_shader.md)。各维度长度须小于 2^31，push 常量全 int。

### 5.4 序列化格式

`serialize` 产出 `{"dim":N}`。`deserialize` 不是完整 JSON 解析，只查找 `"dim"` 冒号后的整数（支持负号），格式不符或字段缺失时保持原 `dim_` 并返回成功。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 通道拼接与梯度切分

```cpp
#include "AI/neural_network/operators/concat_operator.h"

using AI::neural_network::core::Tensor;

int main() {
    // ① 沿通道维（dim=1，默认）拼接
    AI::neural_network::operators::ConcatOperator cat;

    Tensor a({1, 4, 2, 2});
    Tensor b({1, 6, 2, 2});
    std::fill(a.values().begin(), a.values().end(), 1.0f);
    std::fill(b.values().begin(), b.values().end(), 2.0f);

    // ② 前向：输出 [1, 10, 2, 2]
    auto fr = cat.forward_multi({a, b});
    if (!fr.success) return 1;

    // ③ 反向：切回 [1,4,2,2] 与 [1,6,2,2] 两份梯度
    Tensor g(fr.value().shape());
    std::fill(g.values().begin(), g.values().end(), 1.0f);
    auto br = cat.backward_multi(g);
    return br.success ? 0 : 1;
}
```

### 6.2 错误处理范式

```cpp
auto fr = cat.forward_multi(inputs);
if (!fr.success) {
    switch (fr.error) {
        case mylib::error_code::invalid_argument:
            // 列表为空、dim 越界或非拼接维形状不一致
            break;
        default:
            break;
    }
}
```

### 6.3 序列化恢复 dim

```cpp
auto sr = cat.serialize();
// sr.value == "{\"dim\":1}"

AI::neural_network::operators::ConcatOperator cat2(1);
cat2.deserialize("{\"dim\":3}");
// cat2.dim() == 3
```

## 7. 常见问题

**backward 返回的梯度形状为什么不对？**

多输入场景要用 `backward_multi`。`backward` 是兼容接口，直接返回完整梯度，只在单输入透传时有意义。

**输入超过 8 个还能拼接吗？**

CPU 路径可以。GPU shader 只有 8 个输入槽，超过 8 个自动 CPU 回退并经 `diagnostics::note_gpu_fallback` 记账。

**GPU 输入能和 CPU 输入混着传吗？**

可以，但会走 CPU 回退：GPU 输入先下载成 CPU Tensor 再拼接，输出是 CPU 结果。全 GPU 输入才走零传输 shader 路径。

**deserialize 解析失败会报错吗？**

不会。`deserialize` 找不到 `"dim"` 字段时保持原值并返回成功。它不是完整 JSON 解析，只抽取冒号后的整数。

**dim 可以是 0 或负数吗？**

构造函数不校验。`forward_multi` 在 dim 越界时报 `invalid_argument`，`forward` 兼容接口读 `input.dim(dim_)` 时的行为由 Tensor 实现决定。生产配置走通道维 dim=1。
