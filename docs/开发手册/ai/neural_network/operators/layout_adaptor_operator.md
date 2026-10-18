# layout_adaptor_operator

> 模块文件：include/AI/neural_network/operators/layout_adaptor_operator.h（声明）+ src/AI/neural_network/operators/layout_adaptor_operator.cpp（实现）
> 职责：布局转换算子，image→seq 把 `[B,C,H,W]` 转成 `[B,H*W,C]`，seq→image 反向转回，反向按置换回填梯度，带 GPU layout shader 快路径。
> 交叉链接：[../README.md](../README.md)、[../core/operator.md](../core/operator.md)、[../core/layout.md](../core/layout.md)、[../gpu/shaders/layout_adaptor_shader.md](../gpu/shaders/layout_adaptor_shader.md)、[../builder/network_builder.md](../builder/network_builder.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
  - [4.1 构造与 setup](#41-构造与-setup)
  - [4.2 forward](#42-forward)
  - [4.3 backward](#43-backward)
  - [4.4 GPU 路径与其他接口](#44-gpu-路径与其他接口)
  - [4.5 backward_gpu_tensor（GPU 常驻反向）](#45-backward_gpu_tensorgpu-常驻反向)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

LayoutAdaptorOperator 是 DAGBuilder 在布局不兼容的边上自动插入的内部算子，不在用户配置里出现。方向由 `LayoutAdaptorKind` 决定，无参数。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 布局置换与梯度回填 | 本模块 | NCHW ↔ [B,T,C] 线性转置 |
| 插入时机 | [../builder/network_builder.md](../builder/network_builder.md) | 布局不兼容的边自动插入 |
| GPU 置换核 | [../gpu/shaders/layout_adaptor_shader.md](../gpu/shaders/layout_adaptor_shader.md) | layout adaptor shader |

设计要点：

1. 两个方向是互为置换的线性变换，反向直接按同一映射回填，梯度 scatter-add 退化为纯转置。
2. 无 batch 的 3D/2D 输入视作 B=1，输出保持无 batch 形状。
3. seq→image 必须先经 `set_spatial(H, W)` 或 `setup` 的 `spatial` 键给出目标空间尺寸，且 `H*W` 等于序列长。
4. 无参数，序列化恒为 `"{}"`。
5. 全程 `mylib::result`，不抛异常。

> ⚠️ 头文件顶部注释写“不支持 GPU（supports_gpu 默认 false）”，与类内 `supports_gpu() override { return true; }` 及 `forward_device` 实现冲突。以代码为准：本算子支持 GPU layout shader 路径。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/operators/layout_adaptor_operator.h"
```

头文件内部引入树：

```text
layout_adaptor_operator.h
├── #include "AI/neural_network/core/operator.h"      → OperatorBase / OperatorConfig
├── #include "AI/neural_network/core/tensor.h"        → Tensor
├── #include "AI/neural_network/core/layout.h"        → LayoutKind
├── #include "AI/neural_network/basic/parameter.h"    → Parameter
├── #include "AI/neural_network/gpu/compute_io.h"     → 调度配置类型
├── #include "AI/neural_network/gpu/gpu_tensor.h"     → gpu::GpuTensor
├── #include "AI/neural_network/gpu/gpu_operator.h"   → gpu::GpuOperator / ComputeInput / ComputeOutput
└── #include <vector> <random>
```

实现文件追加引入：

```text
layout_adaptor_operator.cpp
├── #include "AI/neural_network/operators/layout_adaptor_operator.h"
├── #include "AI/neural_network/compute/compute_context.h"
├── #include "AI/neural_network/gpu/shaders/layout_adaptor_shader.h"
└── #include <algorithm> <any> <cmath>
```

链接目标为静态库 `mylib_ai_neural_network`。

## 3. 类型定义

### 3.1 LayoutAdaptorKind

| 枚举值 | 含义 | 典型触发场景 |
|---|---|---|
| `IMAGE_TO_SEQ` | `[B,C,H,W]` → `[B,H*W,C]` | 卷积骨干后接 sequence 算子 |
| `SEQ_TO_IMAGE` | `[B,T,C]` → `[B,C,H,W]` | sequence 算子后接卷积头 |

### 3.2 配置与状态

`setup` 只认一个可选键：

| 键 | 期望类型 | 说明 |
|---|---|---|
| `spatial` | `std::vector<int>`（长度 2） | 目标 `[H, W]`，仅 seq→image 需要；长度不等于 2 时静默忽略 |

内部状态：

| 成员 | 说明 |
|---|---|
| `kind_` | 转换方向，`kind()` 读、`set_kind()` 写 |
| `spatial_` | 目标空间尺寸，`set_spatial(h, w)` 写 |
| `cached_input_` / `cached_b_` / `cached_c_` / `cached_h_` / `cached_w_` / `cached_t_` | 前向缓存，反向取用 |

`type()` 返回 `"_layout_adaptor_image_to_seq"` 或 `"_layout_adaptor_seq_to_image"`。`layout()` 输出布局：image→seq 给 sequence，seq→image 给 image。`accepted_input_layouts()` 与之互补。

## 4. API 参考

### 4.1 构造与 setup

```cpp
LayoutAdaptorOperator();                        // 默认 image→seq
explicit LayoutAdaptorOperator(LayoutAdaptorKind kind);
mylib::result<void> setup(const OperatorConfig& config);
```

`setup` 无失败路径：解析 `spatial` 成功则覆盖 `spatial_`，解析失败静默保持原值。

### 4.2 forward

```cpp
mylib::result<Tensor> forward(const Tensor& input) override;
```

image→seq 失败分支：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| rank 非 3/4 | `invalid_argument` | LayoutAdaptorOperator::forward(image_to_seq): 输入须为 [B,C,H,W] 或 [C,H,W] |
| C=0 或 H/W ≤ 0 | `invalid_argument` | LayoutAdaptorOperator::forward: 输入空间尺寸非法 |

seq→image 失败分支：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| rank 非 2/3 | `invalid_argument` | LayoutAdaptorOperator::forward(seq_to_image): 输入须为 [B,T,C] 或 [T,C] |
| C=0 或 T=0 | `invalid_argument` | LayoutAdaptorOperator::forward: 输入序列尺寸非法 |
| `spatial` 缺失或长度错 | `invalid_argument` | LayoutAdaptorOperator::forward: 缺少目标空间尺寸 spatial（无法确定 H*W） |
| `H*W != T` 或 H/W ≤ 0 | `invalid_argument` | LayoutAdaptorOperator::forward: spatial 与序列长 T=H*W 不匹配 |

映射公式（与实现一致）：

| 方向 | 映射 |
|---|---|
| image→seq | `out[b][t][c] = in[b][c][t]`，`t = h*W + w`，NCHW 线性索引 `c*T + t` |
| seq→image | `out[b][c][t] = in[b][t][c]` |

输出布局分别置 sequence / image。3D 或 2D 输入（batchless）输出同样去 batch 维。

### 4.3 backward

```cpp
mylib::result<Tensor> backward(const Tensor& grad_output) override;
```

失败分支只有一条：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| 缺少前向缓存 | `unavailable` | LayoutAdaptorOperator::backward: 缺少前向缓存 |

梯度回填即前向映射的逆置换：image→seq 反向把 `[B,T,C]` 梯度写回 `[B,C,H,W]`，seq→image 反向反之，输出布局与前向输入侧一致。无显式形状校验，梯度元素数不对时行为由 Tensor 越界保证，见 §5.3。

### 4.4 GPU 路径与其他接口

```cpp
bool supports_gpu() const override { return true; }
mylib::result<gpu::ComputeOutput> forward_device(const gpu::ComputeInput& in) override;
mylib::result<gpu::GpuTensor> backward_gpu_tensor(const gpu::GpuTensor& grad_output) override;
const std::vector<Parameter*>& parameters() override;   // 空
mylib::result<void> init_params(std::mt19937&) override; // 恒成功
mylib::result<std::string> serialize() const override;   // 恒 "{}"
LayoutAdaptorKind kind() const;
void set_kind(LayoutAdaptorKind k);
void set_spatial(int h, int w);
```

`forward_device` 用 [../gpu/shaders/layout_adaptor_shader.md](../gpu/shaders/layout_adaptor_shader.md) 的置换核保持 GPU 零传输。失败分支：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| 无输入数据 | `invalid_argument` | layout_adaptor forward_device: 无输入数据 |
| GPU 上下文/前置不可用 | `unavailable` | 消息含具体原因 |
| 缺少形状信息 | `invalid_argument` | layout_adaptor forward_device: 缺少形状信息 |
| image→seq 输入非 4D | `invalid_argument` | layout_adaptor GPU: image→seq 需要 4D 输入 |
| seq→image 输入非 3D | `invalid_argument` | layout_adaptor GPU: seq→image 需要 3D 输入 |
| seq→image 缺 spatial | `invalid_argument` | layout_adaptor GPU: seq→image 缺少 spatial 尺寸 |
| spatial 与序列长不符 | `invalid_argument` | layout_adaptor GPU: spatial 与序列长不匹配 |
| 输出分配失败 | `internal_error` | layout_adaptor GPU: 输出分配失败 |
| 着色器 / 描述符 / 调度失败 | `internal_error` | layout_adaptor GPU: 设置着色器失败 / 创建描述符集失败 / 调度失败 |

GPU 路径要求输入带 4D/3D shape，spatial 校验与 CPU 同口径。

### 4.5 backward_gpu_tensor（GPU 常驻反向）

```cpp
mylib::result<gpu::GpuTensor> backward_gpu_tensor(const gpu::GpuTensor& grad_output) override;
```

GPU 常驻反向入口：`grad_output` 已在 GPU 上时全程不出 GPU，返回 GPU 上的 dX。与 `forward_device` 对称，但**零新 shader**——直接复用对向前向 shader（见下方复用映射）。

反向不依赖 `gpu_input_cache_`（`forward_device` 不走 `run_gpu_forward` ⇒ 该缓存恒空），只依赖前向标量缓存 `cached_b_` / `cached_c_` / `cached_h_` / `cached_w_` / `cached_t_`。无参数、无 pending 梯度；不覆写 `sync_cpu_backward_cache_from_gpu`——CPU backward 依赖标量缓存 + `cached_input_`（batchless 判定）；GPU 前向后 `cached_input_` 为空的回退残余为既有已知问题（质量门 P2 挂账），sync 覆写留后续轮。

#### 4.5.1 守卫链

前缀 `"LayoutAdaptor backward GPU"`。按序校验：

| # | 守卫 | 失败返回 | 附带消息要点 |
|---|---|---|---|
| 1 | `!ctx.available()` | `unavailable` | GPU 上下文不可用 |
| 2 | `!grad_output.has_gpu_buffer() \|\| element_count()==0` | `invalid_argument` | grad_output 无有效 GPU 缓冲 |
| 3 | `cached_c_==0 \|\| cached_t_<=0` | `unavailable` | 缺少前向缓存（对齐 CPU backward） |
| 4 | `grad_output.dtype()==fp16` | `unavailable` | fp16 存储输入（变体属 P3），回退 CPU（对齐 forward_device） |
| 4b | `cached_h_<=0 \|\| cached_w_<=0` | `unavailable` | 缺少空间尺寸缓存，回退 CPU（CPU 前向 seq→image 不写 H/W；IMAGE_TO_SEQ 必写 H/W>0，不误拒正常路径） |
| 5 | `n != B*T*C` | `invalid_argument` | 梯度元素数与前向缓存不一致（`B*T*C = B*C*H*W`，两方向同一校验式） |
| 6 | `!grad_output.has_shape()` 或 `shape().size()` 与 kind_ 不匹配 | `invalid_argument` | 缺形状信息 / 形状秩与方向不匹配（IMAGE_TO_SEQ 反向 grad 应为 3D `[B,T,C]`；SEQ_TO_IMAGE 反向 grad 应为 4D `[B,C,H,W]`） |

#### 4.5.2 复用映射（零新 shader）

关键洞察：两个方向互为精确逆置换 ⇒ 反向直接复用对向前向 shader，无需新增任何着色器。

| kind_（前向方向） | 反向变换 | 复用 shader | binding[0]（src） | binding[1]（dx） | dx 形状 | dx 布局 | 管线缓存名 |
|---|---|---|---|---|---|---|---|
| `IMAGE_TO_SEQ` | grad `[B,T,C]` → dx `[B,C,H,W]` | `k_layout_seq_to_image_{glsl,hlsl}` | grad | 新分配 dx | `[B,C,H,W]` | `image` | `"layout_seq_to_image"` |
| `SEQ_TO_IMAGE` | grad `[B,C,H,W]` → dx `[B,T,C]` | `k_layout_image_to_seq_{glsl,hlsl}` | grad | 新分配 dx | `[B,T,C]` | `sequence` | `"layout_image_to_seq"` |

push constants 两方向相同：`{B=cached_b_, C=cached_c_, H=cached_h_, W=cached_w_, total}`；`total` = dx 元素数（`B*C*H*W` 或 `B*T*C`，数值相等）。dtype 仅 fp32（守卫 4 拦 fp16）⇒ 直接选 glsl/hlsl，无需 `pick_shader` 四变体。同源同名合法：管线缓存键 = name（非空时；`compute_shader.h` `set_shader` 实现，两方向 name 不同、同名必同源），本调用只是同一批 shader 的另一次参数化使用，与前向共用缓存。

#### 4.5.3 等价性论证

CPU `backward` 的 `+=` 在 GPU 路径退化为 `=`，因为置换无重复映射（每 `(b,c,t)` 恰一个原像）。

- **IMAGE_TO_SEQ 反向**：CPU 实现 `o[b*C*T + c*T + t] += g[b*T*C + t*C + c]`（`:189-197`）。`k_layout_seq_to_image` 的 `out[b,c,h,w]=in[b,t,c]`（`t=h*W+w`）与之逐 token 对应（`T=H*W`）。grad 作 shader 的 `in`，dx 作 `out`。
- **SEQ_TO_IMAGE 反向**：CPU 实现 `o[b*T*C + t*C + c] += g[b*C*T + c*T + t]`（`:210-218`）。`k_layout_image_to_seq` 的 `out[b,t,c]=in[b,c,h,w]`（`t=h*W+w`）与之逐 token 对应。grad 作 shader 的 `in`，dx 作 `out`。

#### 4.5.4 失败分支

| 失败点 | 返回错误码 | 附带消息 |
|---|---|---|
| GPU 上下文不可用 | `unavailable` | LayoutAdaptor backward GPU: GPU 上下文不可用 |
| 无有效 GPU 缓冲 / 空元素 | `invalid_argument` | LayoutAdaptor backward GPU: grad_output 无有效 GPU 缓冲 |
| 缺少前向缓存 | `unavailable` | LayoutAdaptor backward GPU: 缺少前向缓存 |
| fp16 存储输入 | `unavailable` | LayoutAdaptor backward GPU: fp16 存储输入（变体属 P3），回退 CPU |
| 缺少空间尺寸缓存（守卫 4b） | `unavailable` | LayoutAdaptor backward GPU: 缺少空间尺寸缓存，回退 CPU |
| 元素数不匹配 | `invalid_argument` | LayoutAdaptor backward GPU: 梯度元素数与前向缓存不一致 |
| 缺形状 / 形状秩不匹配 | `invalid_argument` | LayoutAdaptor backward GPU: grad_output 缺形状信息 / 形状秩与方向不匹配 |
| 输出分配失败 | `internal_error` | LayoutAdaptor backward GPU: 输出分配失败 |
| 着色器 / 描述符 / 调度失败 | `internal_error` | LayoutAdaptor backward GPU: 设置着色器失败 / dispatch 失败 |

## 5. 行为详解

### 5.1 错误码对照表

| 失败点 | 返回错误码 |
|---|---|
| forward 形状、空间尺寸、spatial 校验 | `invalid_argument` |
| backward 缺前向缓存 | `unavailable` |
| GPU 形状与 spatial 校验 | `invalid_argument` |
| GPU 分配、着色器、描述符、调度失败 | `internal_error` |
| backward_gpu_tensor 守卫 1/3/4/4b（上下文、缺缓存、fp16、缺空间尺寸） | `unavailable` |
| backward_gpu_tensor 守卫 2/5/6（缓冲、元素数、形状秩） | `invalid_argument` |
| backward_gpu_tensor 分配、着色器、调度失败 | `internal_error` |
| setup / init_params / serialize | 无失败路径 |

### 5.2 形状对照

| 方向 | 输入 | 输出 |
|---|---|---|
| image→seq | `[B,C,H,W]` 或 `[C,H,W]` | `[B,H*W,C]` 或 `[H*W,C]` |
| seq→image | `[B,T,C]` 或 `[T,C]` | `[B,C,H,W]` 或 `[C,H,W]` |

### 5.3 易错点

| 项 | 行为 |
|---|---|
| seq→image 未设 spatial | `invalid_argument`，不是自动开方推断 |
| spatial 与 T 不匹配 | `invalid_argument` |
| backward 未 forward | `unavailable` |
| 梯度形状错 | 无显式校验，按缓存形状回填 |

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 image→seq 与反向

```cpp
#include "AI/neural_network/operators/layout_adaptor_operator.h"

using AI::neural_network::core::Tensor;
using AI::neural_network::operators::LayoutAdaptorKind;

int main() {
    // ① 默认方向 image→seq
    AI::neural_network::operators::LayoutAdaptorOperator adapt;

    Tensor x({2, 8, 4, 4});   // [B,C,H,W]
    std::fill(x.values().begin(), x.values().end(), 1.0f);

    // ② 前向：[2, 16, 8]
    auto fr = adapt.forward(x);

    // ③ 反向：梯度回填 [2, 8, 4, 4]
    if (fr.success) {
        Tensor g(fr.value().shape());
        std::fill(g.values().begin(), g.values().end(), 1.0f);
        auto br = adapt.backward(g);
        return br.success ? 0 : 1;
    }
    return 1;
}
```

### 6.2 seq→image 带 spatial

```cpp
AI::neural_network::operators::LayoutAdaptorOperator adapt(
    LayoutAdaptorKind::SEQ_TO_IMAGE);
adapt.set_spatial(4, 4);        // T 必须等于 16

Tensor seq({2, 16, 8});         // [B,T,C]
auto fr = adapt.forward(seq);   // 输出 [2, 8, 4, 4]
```

### 6.3 缺 spatial 报错

```cpp
AI::neural_network::operators::LayoutAdaptorOperator adapt(
    LayoutAdaptorKind::SEQ_TO_IMAGE);
Tensor seq({2, 16, 8});
auto fr = adapt.forward(seq);
// fr.success == false
// fr.error == mylib::error_code::invalid_argument
// fr.error_msg 含 "缺少目标空间尺寸 spatial"
```

## 7. 常见问题

**seq→image 的 H、W 从哪来？**

必须显式给。`set_spatial(h, w)` 或 `setup` 的 `spatial = {H, W}`，且 `H*W` 等于序列长。算子不猜。

**头注释说不支持 GPU？**

头文件顶部注释与类内实现冲突，以代码为准：`supports_gpu()` 返回 true，`forward_device` 有完整 shader 路径。

**batchless 输入输出什么形状？**

3D `[C,H,W]` 进出输出 `[H*W,C]`，2D `[T,C]` 进出输出 `[C,H,W]`，始终不补 batch 维。

**backward 需要传原始输入吗？**

不需要。形状信息在 forward 时缓存，backward 只要 grad_output 与前向输出对应。

**这个算子能在用户配置里写吗？**

不建议。它是 DAGBuilder 的布局适配产物，注册类型串带下划线前缀，配置层按内部算子处理。
