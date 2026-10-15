# sppf_operator

> 模块文件：include/AI/neural_network/operators/sppf_operator.h（声明）+ src/AI/neural_network/operators/sppf_operator.cpp（实现）
> 职责：SPPF（Spatial Pyramid Pooling - Fast）复合算子，cv1（1x1 卷积 + BN + SiLU）后串三级 same padding 最大池化，四路通道拼接再过 cv2，带分支驻留的 GPU 前向与 GPU 张量反向。
> 交叉链接：[../README.md](../README.md)、[composite_operator.md](./composite_operator.md)、[pooling_operator.md](./pooling_operator.md)、[conv_bn_silu_operator.md](./conv_bn_silu_operator.md)、[concat_operator.md](./concat_operator.md)、[channel_slice_operator.md](./channel_slice_operator.md)、[elementwise_add_operator.md](./elementwise_add_operator.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

SPPFOperator 继承 `CompositeOperator` 与 `gpu::GpuOperator`，`type()` 返回 `sppf`。它把多感受野的池化结果拼在通道维上，是检测主干里的标准组件。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 子算子链搭建 | 本模块 `setup` | 经 registry 的 `create_sub` 构造，见 [../registry/operator_registry.md](../registry/operator_registry.md) |
| 分支拓扑前向/反向 | 本模块 | x0 同时进 mp1 与 concat，需要 override `forward` |
| 池化实现 | [pooling_operator.md](./pooling_operator.md) | mp1/mp2/mp3 为 MaxPoolOperator |
| 通道拼接 | [concat_operator.md](./concat_operator.md) | GPU 路径用局部 ConcatOperator(dim=1) |
| GPU 反向拆分/累加原语 | [channel_slice_operator.md](./channel_slice_operator.md)、[elementwise_add_operator.md](./elementwise_add_operator.md) | `slice_op_` / `add_op_`，不进 `subs_` |

设计要点：

1. 前向固定拓扑：`x0 = cv1(input)`，`x1 = mp1(x0)`，`x2 = mp2(x1)`，`x3 = mp3(x2)`，输出 `cv2(cat([x0,x1,x2,x3]))`。
2. 统一 4D `[N,C,H,W]` 整批处理，forward 只接受 4D 输入，backward 回传 4D 梯度。
3. 三级池化都按 `(kernel_size, stride=1, padding=kernel_size/2)` 构造，输出与输入同尺寸，四路拼接后通道数为 `mid_channels * 4`。
4. `mid_channels` 缺省等于 `out_channels`，保持旧行为位级兼容。
5. GPU 前向整链驻留，x0 的 GPU 缓冲同时供 mp1 与 concat 复用，零冗余传输；任一子环节失败整层失败，由 DAG 层回退整体 CPU 前向。
6. 全程 `mylib::result`，不抛异常。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/operators/sppf_operator.h"
```

头文件内部引入树：

```text
sppf_operator.h
├── #include "AI/neural_network/operators/composite_operator.h"        → CompositeOperator
├── #include "AI/neural_network/operators/channel_slice_operator.h"    → ChannelSliceOperator
├── #include "AI/neural_network/operators/elementwise_add_operator.h"  → ElementwiseAddOperator
└── #include "AI/neural_network/gpu/gpu_operator.h"                    → gpu::GpuOperator
```

实现文件追加引入：

```text
sppf_operator.cpp
├── conv2d_operator.h / batch_norm_operator.h / silu_operator.h / pooling_operator.h / concat_operator.h
├── #include "AI/neural_network/registry/operator_registry.h"   → create_sub
├── #include "AI/neural_network/compute/compute_context.h"
└── #include <any> <cmath> <cstring> <string>
```

链接目标：静态库 `mylib_ai_neural_network`。

## 3. 类型定义

本模块只定义 `SPPFOperator`，无新 enum 与 struct。

配置键（`OperatorConfig::params`，经 `std::any` 读取）：

| 键 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| in_channels | int | 0（必填） | 输入通道数，必须为正 |
| out_channels | int | 0（必填） | 输出通道数，必须为正 |
| mid_channels | int | out_channels | cv1 输出通道数，必须为正 |
| kernel_size | int | 5 | 池化核边长，必须为正 |

参数读取接受 `int`、`double`、`float` 三种 any 类型，类型不符或键缺失时取默认值。

子算子链（`setup` 构建顺序即 `subs_` 顺序）：

| 顺序 | 成员 | 构造 | 说明 |
|---|---|---|---|
| 1 | cv1_conv_ | conv2d(in→mid, k=1,s=1,p=0) | 1x1 卷积 |
| 2 | cv1_bn_ | batch_norm(out_channels=mid) | 批归一化 |
| 3 | cv1_silu_ | silu | 激活 |
| 4 | mp1_ | MaxPool(k, s=1, p=k/2) | same padding 池化 |
| 5 | mp2_ | 同上 | |
| 6 | mp3_ | 同上 | |
| 7 | cv2_conv_ | conv2d(mid*4→out, k=1,s=1,p=0) | 1x1 卷积 |
| 8 | cv2_bn_ | batch_norm(out_channels=out) | |
| 9 | cv2_silu_ | silu | |

`slice_op_`（`_channel_slice`）与 `add_op_`（`_elementwise_add`）经 `create_sub` 构造但不加入 `subs_`，避免污染 `parameters()` / `init_params` / `sync` 的遍历语义，它们只是 GPU 反向的组装工具。

## 4. API 参考

### 4.1 setup

```cpp
mylib::result<void> setup(const OperatorConfig& config);
```

| 参数 | 说明 |
|---|---|
| config | 含上表四个键的算子配置 |

成功值：子算子链构建完成。失败值：

| 失败点 | 返回 |
|---|---|
| in_channels 或 out_channels 非正 | `invalid_argument` |
| mid_channels 非正 | `invalid_argument` |
| kernel_size 非正 | `invalid_argument` |
| 任一 create_sub 失败 | 转发子错误码，消息加 `SPPFOperator::setup: 创建 xxx 失败` 前缀 |
| `_channel_slice` / `_elementwise_add` 类型转换失败 | `internal_error` |

处理流程（与实现一致）：

1. 读取四个配置键并校验取值为正。
2. 依次 create_sub 构造 cv1 的 conv2d、batch_norm、silu，加入 `subs_`。
3. 直接 `make_shared<MaxPoolOperator>(kernel_size, 1, kernel_size/2)` 三次，加入 `subs_`。
4. 构造 cv2 的 conv2d、batch_norm、silu，加入 `subs_`。
5. 构造 `_channel_slice` 与 `_elementwise_add` 两个编排原语，dynamic_pointer_cast 失败报 `internal_error`。

### 4.2 forward

```cpp
mylib::result<Tensor> forward(const Tensor& input) override;
```

| 参数 | 说明 |
|---|---|
| input | 4D `[N,C,H,W]` 张量 |

成功值：`[N, out_channels, H, W]`（池化保尺寸）。失败值：

| 失败点 | 返回 |
|---|---|
| `ndim() != 4` | `invalid_argument` |
| 任一子算子 forward 失败 | 转发子错误码，消息加 `SPPFOperator::forward: xxx 失败` 前缀 |

处理流程（与实现一致）：

1. 校验 4D。
2. cv1 三件套顺序执行得 x0，缓存 `cached_x0_`。
3. mp1(x0) → x1，mp2(x1) → x2，mp3(x2) → x3，逐个缓存。
4. `cat_4d_channels({x0,x1,x2,x3})` 沿通道拼接为 `[N, 4*mid, H, W]`。
5. cv2 三件套顺序执行，返回输出。

### 4.3 backward

```cpp
mylib::result<Tensor> backward(const Tensor& grad_output) override;
```

| 参数 | 说明 |
|---|---|
| grad_output | 4D `[N, out_channels, H, W]` 上游梯度 |

成功值：`[N, in_channels, H, W]` 梯度，末尾经 `sanitize_grad` 把 NaN/inf 元素置 0。

失败值：

| 失败点 | 返回 |
|---|---|
| `cached_x0_` 为空（未前向或缓存失效） | `not_initialized` |
| 任一子算子 backward 失败 | 转发子错误码，消息加 `SPPF backward: xxx` 后缀 |

处理流程（与实现一致）：

1. cv2 逆序：silu → bn → conv，得 grad_cat `[N, 4*mid, H, W]`。
2. 沿通道切四路，每路 `mid` 通道：grad_x0 至 grad_x3。
3. mp3 反向 grad_x3，结果与 grad_x2 相加；mp2 反向更新后的 grad_x2，与 grad_x1 相加；mp1 反向，与 grad_x0 相加（实现为 `grad_xi.add(mp.backward(...))`）。
4. cv1 逆序：silu → bn → conv，得 grad_input。
5. `sanitize_grad` 原地清 NaN/inf 后返回。

> ⚠️ 步骤 3 的 `add` 失败被静默忽略：`add` 不成功时保留未累加的 `grad_xi` 继续执行，池化分支的梯度贡献丢失但不报错。正常执行 `Tensor::add` 不会失败，此处属静默降级路径。

> ⚠️ 切分段宽用 `mid_channels_`，forward 入口不校验 `grad_output` 通道数与 `out_channels_` 的一致性，调用方保证前后向配对。

### 4.4 GPU 接口

```cpp
bool supports_gpu() const override { return true; }
mylib::result<gpu::ComputeOutput> forward_device(const gpu::ComputeInput& in) override;
mylib::result<gpu::GpuTensor> backward_gpu_tensor(const gpu::GpuTensor& grad_output) override;
bool sync_cpu_backward_cache_from_gpu() override;
```

`forward_device` 前置条件与失败值：

| 失败点 | 返回 |
|---|---|
| `compute_device() != RHI` 或 GPU 上下文不可用或 `in_channels_ == 0`（未 setup） | `unavailable`（消息注明 SPPF GPU 路径不可用） |
| 任一子环节失败 | 转发子错误码，消息加 `SPPF GPU: xxx 失败` 前缀 |

处理流程（与实现一致）：

1. 入口无条件清空 `cached_x0_..cached_x3_` 与 `gpu_forward_valid_`（防 sync 早退退化成一次性闩锁）。
2. 把 `compute_device()` 下发给 `subs_` 全体与 `slice_op_`、`add_op_`。
3. cv1 三件套走 `forward_device`，x0 的 GPU 结果存 `gpu_x0_`。
4. mp1/mp2/mp3 链式走 `forward_device`，中间结果存 `gpu_x1_..gpu_x3_`。
5. 局部 `ConcatOperator concat(1)` 对四路做 `forward_multi_device`，零下载拼接。
6. cv2 三件套走 `forward_device`，置 `gpu_forward_valid_ = true` 后返回。

`backward_gpu_tensor` 是 CPU `backward` 的 GPU 镜像（dX 不出 GPU）：cv2 逆序 → `slice_op_->copy_into_gpu` 拆四路 → 逆序 MaxPool `backward_gpu_tensor` 并经 `add_op_->forward_multi_device` 累加 → cv1 逆序。失败值：

| 失败点 | 返回 |
|---|---|
| GPU 上下文不可用 / 编排原语缺失 / `gpu_forward_valid_` 为假 | `unavailable` |
| grad_output 无 GPU 缓冲、无 4D shape、通道数与 out_channels 不符、尺寸为 0 | `invalid_argument` |
| cv1/cv2/MaxPool 子算子不支持 GPU 或返回非 GPU 张量 | `unavailable` / `invalid_argument` |
| 拆分、分配、梯度累加失败 | `internal_error` 或转发子错误码 |
| grad_input 元素数与 `B*in_channels*H*W` 不符 | `invalid_argument` |

参数梯度处理与 T-P1 系列约定一致：`warm_prologue_params` 递归预热带参子算子，`flush_param_grads_to_parameters` / `collect_pending_param_grads` / `finish_pending_param_grads` / `clear_pending_param_grads` 递归转发到子算子。GPU 反向失败回退 CPU 前，调用方先 `sync_cpu_backward_cache_from_gpu()` 再 `clear_pending_param_grads()`，防参数梯度双重累加。

### 4.5 sync_cpu_backward_cache_from_gpu

```cpp
bool sync_cpu_backward_cache_from_gpu() override;
```

返回 true 表示 CPU 反向缓存已就绪，false 表示取回失败。

处理流程（与实现一致）：

1. `cached_x0_` 非空直接返回 true（覆盖本轮前向走 CPU 的情形）。
2. `gpu_forward_valid_` 为假或四路 GPU 缓冲任一缺失，返回 false。
3. 下载 `gpu_x0_..gpu_x3_` 重建四份缓存。下载的共享副本必须带 shape，否则返回 false。
4. 遍历 `subs_` 调各子算子的 `sync_cpu_backward_cache_from_gpu()`，任一失败整体返回 false。
5. 在下载回的分支输入上重放 CPU 池化前向重建 argmax 索引：mp1←x0、mp2←x1、mp3←x2。重放失败返回 false。

> ⚠️ 步骤 5 是必需步骤。MaxPool 的 GPU 前向清空 argmax 索引且其 `sync` 不产索引（见 [pooling_operator.md](./pooling_operator.md) §5.3），SPPF 的 CPU 反向必然走三个 mp 的 `backward`，不重放会整层反向失败。三个 mp 保尺寸（stride=1、p=k/2，k 为奇数时输出等于输入），重放代价与一次池化前向同量级。

## 5. 行为详解

### 5.1 几何与通道变换

| 阶段 | 形状 |
|---|---|
| input | `[N, in_channels, H, W]` |
| x0（cv1 后） | `[N, mid_channels, H, W]` |
| x1 / x2 / x3 | 同 x0（池化保尺寸） |
| concat | `[N, 4*mid_channels, H, W]` |
| output（cv2 后） | `[N, out_channels, H, W]` |

k 为奇数时 `padding = k/2` 使 `out = (H + 2*(k/2) - k)/1 + 1 = H`，四路同尺寸。k 为偶数时 `2*(k/2) = k`，`out = H + 1`，x1/x2/x3 比 x0 大一圈，concat 阶段会因空间尺寸不一致失败，生产配置只用奇数 kernel_size。

### 5.2 梯度防护语义

CPU `backward` 末尾对 grad_input 做 `sanitize_grad`（NaN/inf 置 0）。中间梯度（grad_cat、四路分支、累加结果）不 sanitize。GPU 反向路径不做 sanitize。这一点与 [c2f_operator.md](./c2f_operator.md) 的链尾统一置零语义同源，GPU 路径数值行为以子算子核为准。

### 5.3 GPU 前向失败时的缓存契约

| 事件 | cached_x0_..x3_ | gpu_forward_valid_ |
|---|---|---|
| forward_device 入口 | 全部清空 | false |
| GPU 前向成功 | 保持空（GPU 驻留） | true |
| GPU 前向中途失败 | 保持空 | false |
| sync 成功 | 下载重建 | 保持 true |
| CPU forward | 填充 | 不变 |

GPU 前向中途失败后 sync 返回 false，`dag_trainer` 会跳过该算子的整个反向（响亮丢弃），不会沿用上一轮的陈旧分支缓存。

> ⚠️ `sync` 内注释写「SPPF 不实现 backward_gpu_tensor」，与头文件和实现不符（该接口已实现）。注释描述的是 `run_gpu_backward` 旧通道的回退情形，以代码为准。

### 5.4 错误码对照

| 错误码 | 触发点 |
|---|---|
| invalid_argument | setup 参数非正；forward 非 4D；GPU 反向 grad_output 形状/通道/尺寸非法；梯度累加返回 CPU 结果；grad_input 元素数不匹配 |
| not_initialized | CPU backward 在未前向时调用 |
| unavailable | GPU 路径不可用（设备/上下文/未 setup）；GPU 反向前置不满足；子算子不支持 GPU；sync 前置不满足 |
| internal_error | setup 类型转换失败；GPU 反向缓冲分配失败；转发的子算子错误 |

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 典型用法

```cpp
#include "AI/neural_network/operators/sppf_operator.h"
#include "AI/neural_network/core/tensor.h"

using AI::neural_network::Tensor;
using AI::neural_network::operators::SPPFOperator;
using AI::neural_network::OperatorConfig;

int main() {
    SPPFOperator sppf;
    OperatorConfig cfg;
    cfg.params["in_channels"] = 32;
    cfg.params["out_channels"] = 64;
    cfg.params["mid_channels"] = 32;
    cfg.params["kernel_size"] = 5;

    auto s = sppf.setup(cfg);
    if (!s.ok()) return 1;

    Tensor x({1, 32, 8, 8});        // 4D 必须
    auto y = sppf.forward(x);       // [1, 64, 8, 8]
    if (!y.ok()) return 1;

    Tensor dy({1, 64, 8, 8}, 1.0f);
    auto dx = sppf.backward(dy);    // [1, 32, 8, 8]
    return dx.ok() ? 0 : 1;
}
```

### 6.2 mid_channels 缺省

```cpp
OperatorConfig cfg;
cfg.params["in_channels"] = 32;
cfg.params["out_channels"] = 64;
// mid_channels 缺省 = out_channels = 64，cv2 输入通道 = 256
cfg.params["kernel_size"] = 5;
```

### 6.3 错误处理范式

```cpp
#include "AI/neural_network/operators/sppf_operator.h"
#include "mylib/result.hpp"

bool run(SPPFOperator& sppf, const Tensor& x, Tensor& y_out) {
    auto y = sppf.forward(x);
    if (!y.ok()) {
        switch (y.error()) {
            case mylib::error_code::invalid_argument:
                // 输入不是 4D 或 setup 参数非法
                return false;
            default:
                // 子算子失败，消息带 "SPPFOperator::forward: xxx 失败" 前缀
                return false;
        }
    }
    y_out = y.value();
    return true;
}
```

## 7. 常见问题

**Q：为什么 forward 只接受 4D？**

分支拓扑与通道切片都按 `[N,C,H,W]` 实现，3D 输入会直接报 `invalid_argument`。需要处理 3D 输入时在上游先 `unsqueeze(0)`。

**Q：GPU 前向成功后 CPU 反向为什么还要重放池化？**

MaxPool 的 GPU 前向不产 argmax 索引，而 CPU 反向的三个 mp 必须查索引。`sync` 在下载回的 x0/x1/x2 上各重放一次 CPU 池化前向重建索引，这是「GPU 前向 → CPU 反向」链路在 SPPF 上可用的原因，也是一次训练迭代里该链路的固定开销。

**Q：mp1/mp2/mp3 会降采样吗？**

不会。三级池化都按 `(kernel_size, stride=1, padding=kernel_size/2)` 构造，奇数 kernel_size 下输出与输入同尺寸，四路拼接只在通道维扩展。

**Q：`_channel_slice` 与 `_elementwise_add` 为什么不出现在 `parameters()` 里？**

它们只在 GPU 反向里做梯度拆分与累加，不参与参数化计算，因此刻意不加入 `subs_`，避免 `init_params`、参数梯度 flush 等遍历把它们当成计算链的一环。

**Q：setup 里 kernel_size 传 4 会怎样？**

通过校验（只要求为正），池化按 `(4, 1, 2)` 构造，输出尺寸为 `H+1`（`2*(k/2) = k` 使 same padding 多出一圈），x0 与 x1 形状不同，concat 阶段的通道拼接会因空间尺寸不一致失败。生产配置都用奇数 kernel_size（默认 5）。
