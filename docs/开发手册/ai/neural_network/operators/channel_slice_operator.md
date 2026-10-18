# channel_slice_operator

> 模块文件：include/AI/neural_network/operators/channel_slice_operator.h（声明）+ src/AI/neural_network/operators/channel_slice_operator.cpp（实现）
> 职责：通道区间拷贝内部算子，把输入 `[src_off, src_off+count)` 通道搬到输出 `[dst_off, dst_off+count)`，供 C2f 的 chunk 拆分、梯度拆分与梯度回填共用。
> 交叉链接：[../README.md](../README.md)、[../core/operator.md](../core/operator.md)、[c2f_operator.md](c2f_operator.md)、[../gpu/shaders/channel_slice_shader.md](../gpu/shaders/channel_slice_shader.md)、[../gpu/gpu_operator.md](../gpu/gpu_operator.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)
- [8. 反向 GPU 通道（backward_gpu_tensor）](#8-反向-gpu-通道backward_gpu_tensor)

## 1. 模块定位

ChannelSliceOperator 是复合算子的编排原语，注册类型串 `"_channel_slice"`，由 `CompositeOperator::create_sub` 构造。同一切片语义覆盖三种用途：前向 chunk 拆分、反向梯度拆分、反向梯度回填，只换偏移参数。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 通道区间搬运 | 本模块 | CPU 循环与 GPU shader 两条实现 |
| 部分写入已有缓冲 | 本模块 `copy_into_gpu` | 区间外保留目标原值 |
| GPU 着色器核 | [../gpu/shaders/channel_slice_shader.md](../gpu/shaders/channel_slice_shader.md) | `k_channel_slice_*` 整缓冲、`k_channel_slice_into_*` 部分写 |
| 调用编排 | [c2f_operator.md](c2f_operator.md) | 每次调用前 `set_slice` 设定偏移 |

设计要点：

1. `set_slice()` 是唯一配置入口。框架的 `create_sub` / DAGBuilder 只对硬编码类型列表转发 config，本类型不在列表中，`setup(config)` 不可达且会被静默丢弃。
2. 前向输出宽度 `dst_off + count`，`[0, dst_off)` 通道显式写 0，与 GPU 路径一致。
3. 反向输出宽度取前向输入通道数（`cached_src_channels_`），未执行过前向时显式失败，不猜宽度。
4. `forward_device` 整缓冲覆盖（区间外写 0），`copy_into_gpu` 部分写（区间外保留），两者分工固定。
5. 无参数无超参，`serialize` / `deserialize` 恒为空对象 `"{}"`。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/operators/channel_slice_operator.h"
```

头文件内部引入树：

```text
channel_slice_operator.h
├── #include "AI/neural_network/core/operator.h"       → OperatorBase
├── #include "AI/neural_network/core/tensor.h"         → Tensor
├── #include "AI/neural_network/basic/parameter.h"     → Parameter
├── #include "AI/neural_network/gpu/compute_io.h"      → 调度配置类型
├── #include "AI/neural_network/gpu/gpu_tensor.h"      → gpu::GpuTensor
├── #include "AI/neural_network/gpu/gpu_operator.h"    → gpu::GpuOperator / ComputeInput / ComputeOutput
└── #include <vector> <random>
```

实现文件追加引入：

```text
channel_slice_operator.cpp
├── #include "AI/neural_network/operators/channel_slice_operator.h"
├── #include "AI/neural_network/compute/compute_context.h"
├── #include "AI/neural_network/compute/gpu_path_telemetry.h"
├── #include "AI/neural_network/gpu/shaders/channel_slice_shader.h"
├── #include "AI/neural_network/gpu/shaders/fp16_select.h"
└── #include <algorithm>
```

链接目标为静态库 `mylib_ai_neural_network`。着色器管线名 `channel_slice` 与 `channel_slice_into`，入口点 `main`。

## 3. 类型定义

本模块不定义独立类型。切片参数不走配置文件，由 `set_slice` 逐次设定：

| 成员 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `src_off_` | `size_t` | 0 | 源通道起始偏移 |
| `dst_off_` | `size_t` | 0 | 目标通道起始偏移 |
| `count_` | `size_t` | 0 | 搬运通道数，0 表示未设置 |
| `cached_src_channels_` | `size_t` | 0 | 前向输入通道数，反向宽度的唯一正确来源 |

## 4. API 参考

### 4.1 set_slice

```cpp
void set_slice(size_t src_channel_offset, size_t dst_channel_offset, size_t channel_count);
```

| 参数 | 说明 |
|---|---|
| `src_channel_offset` | 源张量通道起点 |
| `dst_channel_offset` | 目标张量通道起点 |
| `channel_count` | 拷贝通道数 |

直接覆盖三个成员，无校验无返回值。越界在 forward / backward / copy_into_gpu 入口各自检查。

### 4.2 forward

```cpp
mylib::result<Tensor> forward(const Tensor& input) override;
```

语义：`out[b, dst_off + c, :, :] = src[b, src_off + c, :, :]`，`c ∈ [0, count)`，其余通道为 0。输出形状 `[B, dst_off + count, H, W]`。

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| 输入非 4D | `invalid_argument` | ChannelSlice: 输入须为 4D [N,C,H,W] |
| `count_ == 0` | `invalid_argument` | ChannelSlice: count 未设置 |
| `src_off + count > C_src` | `invalid_argument` | ChannelSlice: src 通道区间越界 |

成功前把 `cached_src_channels_` 记为输入通道数，输出缓冲整体填 0 后按区间逐段 `std::copy`。

### 4.3 backward

```cpp
mylib::result<Tensor> backward(const Tensor& grad_output) override;
```

语义：把梯度 `[dst_off, dst_off+count)` 回填到 `[src_off, src_off+count)`，其余通道为 0。输出形状 `[B, cached_src_channels_, H, W]`。

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| 梯度非 4D | `invalid_argument` | ChannelSlice::backward: 梯度须为 4D |
| 未执行过前向 | `invalid_argument` | ChannelSlice::backward: 前向未执行，无法确定梯度宽度 |
| `dst_off + count > C_dst` | `invalid_argument` | ChannelSlice::backward: dst 通道区间越界 |
| `src_off + count > C_src`（缓存宽度） | `invalid_argument` | ChannelSlice::backward: src 通道区间越界 |

> ⚠️ 反向必须先成功调用一次 `forward`。宽度不能由 `src_off + count` 推断：切片不达源尾部时该式偏小，会静默丢掉尾部通道梯度。实现为此显式报错，见 .cpp 内注释。

### 4.4 forward_device

```cpp
mylib::result<gpu::ComputeOutput> forward_device(const gpu::ComputeInput& in) override;
```

GPU 整缓冲版本，调 `k_channel_slice_glsl/hlsl` 及其 fp16 变体（选核经 [../gpu/shaders/fp16_select.md](../gpu/shaders/fp16_select.md)），输出区间外写 0。

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| GPU 不可用且无 CPU 输入 | `unavailable` | ChannelSlice GPU 回退缺少 CPU 输入 |
| GPU 侧缺 4D shape 且无 CPU 数据 | `invalid_argument` | ChannelSlice: GPU 输入缺少 4D shape 且无 CPU 数据 |
| src 区间越界 | `invalid_argument` | ChannelSlice: src 通道区间越界 |
| 元素总数为 0 | `invalid_argument` | ChannelSlice: 元素总数为 0 |
| 输出分配 / 上传失败 | `internal_error` | `ctx.last_error()` |
| 着色器设置失败 | `internal_error` | ChannelSlice 着色器设置失败 |
| 调度失败 | `internal_error` | ChannelSlice 调度失败: + 调度器错误消息 |

CPU 输入存在时上传走 `diagnostics::upload_site_scope("chan_slice_from_cpu")` 记账。

### 4.5 copy_into_gpu

```cpp
mylib::result<void> copy_into_gpu(const gpu::GpuTensor& src, gpu::GpuTensor& dst,
                                  size_t src_off, size_t dst_off, size_t count,
                                  size_t batch, size_t hw);
```

| 参数 | 说明 |
|---|---|
| `src` | 源张量，须带 4D shape |
| `dst` | 已分配的目标缓冲，通道维由 `element_count() / (batch*hw)` 反推 |
| `src_off` / `dst_off` / `count` | 本次切片区间 |
| `batch` / `hw` | 批与空间尺寸，线程数 = `batch * count * hw` |

部分写语义：只写 `[dst_off, dst_off+count)`，区间外保留 dst 原值，供复合算子逐段填充同一 cat 输出缓冲。使用 `k_channel_slice_into_glsl/hlsl` 及 fp16 变体，管线名 `channel_slice_into`。

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| GPU 上下文不可用 | `unavailable` | ChannelSlice::copy_into_gpu: GPU 上下文不可用 |
| GPU 缓冲不可用 | `unavailable` | ChannelSlice::copy_into_gpu: GPU 缓冲不可用 |
| 尺寸非法（batch/hw/count 为 0 等） | `invalid_argument` | ChannelSlice::copy_into_gpu: 尺寸非法 |
| src 缺 4D shape | `invalid_argument` | ChannelSlice::copy_into_gpu: src 缺 4D shape |
| src 区间越界 | `invalid_argument` | ChannelSlice::copy_into_gpu: src 通道区间越界 |
| dst 区间越界 | `invalid_argument` | ChannelSlice::copy_into_gpu: dst 通道区间越界 |
| src/dst 存储精度不一致 | `invalid_argument` | ChannelSlice::copy_into_gpu: src/dst 存储精度不一致 |
| 着色器设置失败 | `internal_error` | ChannelSlice::copy_into_gpu 着色器设置失败 |
| 调度失败 | `internal_error` | ChannelSlice::copy_into_gpu 调度失败: + 调度器错误消息 |

### 4.6 无参接口

```cpp
const std::vector<Parameter*>& parameters() override;  // 恒空
std::string type() const override;                      // "_channel_slice"
mylib::result<void> init_params(std::mt19937&) override; // 恒成功
mylib::result<std::string> serialize() const override;   // 恒 "{}"
mylib::result<void> deserialize(const std::string&) override; // 恒成功
```

## 5. 行为详解

### 5.1 错误码对照表

| 失败点 | 返回错误码 |
|---|---|
| forward / backward 输入校验、区间越界、count 未设置、前向未执行 | `invalid_argument` |
| GPU 回退缺 CPU 输入、copy_into_gpu 上下文/缓冲不可用 | `unavailable` |
| GPU 分配、上传、着色器、调度失败 | `internal_error` |
| init_params / serialize / deserialize | 无失败路径 |

### 5.2 前反向宽度对照

| 阶段 | 通道数 | 区间内容 | 区间外 |
|---|---|---|---|
| forward | `dst_off + count` | 拷贝自 src 的 `[src_off, src_off+count)` | 写 0 |
| backward | `cached_src_channels_` | 拷贝自 grad 的 `[dst_off, dst_off+count)` | 写 0 |

前向输出可以比输入窄（chunk 场景 dst_off=0）也可以带零头（回填场景 dst_off>0）。反向宽度恒等于前向输入的真实通道数。

### 5.3 两个 GPU 入口的差别

| 入口 | 缓冲归属 | 区间外 | 典型用途 |
|---|---|---|---|
| `forward_device` | 本算子分配并返回 | 写 0 | chunk 拆分、梯度拆分 |
| `copy_into_gpu` | 调用方提供 | 保留原值 | cat 输出逐段组装 |

两者都要求 src/dst 存储精度一致，fp16 与 fp32 由 [../gpu/shaders/channel_slice_shader.md](../gpu/shaders/channel_slice_shader.md) 的对应变体承担。

### 5.4 状态与复用

偏移与 count 是实例成员，复合算子顺序执行时可安全复用同一实例，但每次调用前必须重新 `set_slice`。`cached_src_channels_` 在每次成功 forward 时覆盖，反向只认最后一次前向。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 CPU 拆分与回填

```cpp
#include "AI/neural_network/operators/channel_slice_operator.h"

using AI::neural_network::core::Tensor;

int main() {
    AI::neural_network::operators::ChannelSliceOperator slice;

    // ① 取输入后 8 个通道，写到输出偏移 0
    Tensor x({1, 16, 4, 4});
    std::fill(x.values().begin(), x.values().end(), 1.0f);
    slice.set_slice(/*src_off=*/8, /*dst_off=*/0, /*count=*/8);

    // ② 前向：输出 [1, 8, 4, 4]
    auto fr = slice.forward(x);

    // ③ 反向：梯度回填到源的 [8, 16)，宽度 16
    if (fr.success) {
        Tensor g(fr.value().shape());
        std::fill(g.values().begin(), g.values().end(), 1.0f);
        auto br = slice.backward(g);
        // br.value 形状 [1, 16, 4, 4]，通道 [0,8) 为 0，[8,16) 为 1
        return br.success ? 0 : 1;
    }
    return 1;
}
```

### 6.2 未前向先反向

```cpp
Tensor g({1, 8, 4, 4});
auto br = slice.backward(g);
// br.success == false
// br.error == mylib::error_code::invalid_argument
// br.error_msg == "ChannelSlice::backward: 前向未执行，无法确定梯度宽度"
```

### 6.3 错误处理范式

```cpp
auto fr = slice.forward(x);
if (!fr.success) {
    switch (fr.error) {
        case mylib::error_code::invalid_argument:
            // rank 非 4、count 未设置或区间越界，读 error_msg 区分
            break;
        default:
            break;
    }
}
```

## 7. 常见问题

**为什么不用 OperatorConfig 配置偏移？**

`set_slice` 是唯一配置入口。框架只对 conv2d / batch_norm / dense 等硬编码类型转发 config，`"_channel_slice"` 的 `setup(config)` 不可达，配置会被静默丢弃。调用方必须显式 `set_slice(so, do, count)` 再前反向。

**forward 的输出为什么有零通道？**

输出宽度是 `dst_off + count`，`[0, dst_off)` 显式写 0，与 GPU 路径行为一致。回填场景 dst_off>0 时这部分零通道是预期结果。

**backward 能在 forward 之前调用吗？**

不能。宽度依赖 `cached_src_channels_`，未前向时显式报 `invalid_argument`。历史实现曾用 `src_off + count` 猜宽度，切片不达源尾部时会静默丢梯度，现改为报错。

**forward_device 与 copy_into_gpu 该用哪个？**

要一个全新的切片结果用 `forward_device`（整缓冲覆盖、区间外写 0）；要把切片段写进已分配的 cat 缓冲用 `copy_into_gpu`（区间外保留原值）。

**fp16 数据能走这个算子吗？**

能。GPU 侧经 fp16_select 选 packed half 变体，前提是 src 与 dst 存储精度一致，不一致报 `invalid_argument`（"src/dst 存储精度不一致"）。

## 8. 反向 GPU 通道（backward_gpu_tensor）

GPU 常驻反向：dy 入 GPU、dX 不出 GPU，全程零回读。与 CPU `backward`（.cpp :73-110）语义等价，复用前向同一对 shader（`k_channel_slice_{glsl,fp16_glsl,hlsl,fp16_hlsl}`），经 push 常量读写侧互换实现梯度回填。

```cpp
mylib::result<gpu::GpuTensor> backward_gpu_tensor(const gpu::GpuTensor& grad_output) override;
```

### 8.1 依赖与守卫链

- **唯一前向依赖 = `cached_src_channels_`**（`forward_device` :180 写入，与 CPU backward 同一依赖）。`forward_device` 不走 `run_gpu_forward` ⇒ `gpu_input_cache_` 恒空，因此本反向**不得**用「gpu_input_cache_ 缺失」作回退守卫（那会恒失败）；同理不需要 override `sync_cpu_backward_cache_from_gpu`（CPU backward 只需该 size_t 标量，保持基类默认 true）。
- 无参数 ⇒ 不涉 pending，失败路径无需 `clear_pending_param_grads`。

守卫表（前缀 `ChannelSlice backward`，按实现顺序）：

| # | 条件（失败即拒） | 错误码 | 消息 |
|---|---|---|---|
| 1 | `!ctx.available()` | `unavailable` | ChannelSlice backward: GPU 上下文不可用 |
| 2 | `!grad_output.has_gpu_buffer() \|\| n == 0` | `invalid_argument` | ChannelSlice backward: grad_output 无有效 GPU 缓冲 |
| 3 | `!grad_output.has_shape() \|\| shape.size() != 4` | `invalid_argument` | ChannelSlice backward: grad_output 缺 4D 形状 |
| 4 | `count_ == 0` | `invalid_argument` | ChannelSlice backward: count 未设置 |
| 5 | `cached_src_channels_ == 0` | `invalid_argument` | ChannelSlice backward: 前向未执行，无法确定梯度宽度 |
| 6a | `dst_off_ + count_ > grad.shape[1]` | `invalid_argument` | ChannelSlice backward: dst 通道区间越界 |
| 6b | `src_off_ + count_ > cached_src_channels_` | `invalid_argument` | ChannelSlice backward: src 通道区间越界 |
| 6c | `total == 0`（`B * cached_src_channels_ * HW`） | `invalid_argument` | ChannelSlice backward: 元素总数为 0 |
| 7 | `n != B * C_dst * HW` | `invalid_argument` | ChannelSlice backward: 梯度元素数与 4D 形状不自洽 |
| 8 | 分配失败 | `internal_error` | `ctx.last_error()` |
| 9 | 着色器设置失败 | `internal_error` | ChannelSlice backward 着色器设置失败 |
| 10 | 调度失败 | `internal_error` | ChannelSlice backward 调度失败: + 调度器错误消息 |

守卫 5 与 CPU :78-83 同语义：宽度不能由 `src_off_ + count_` 猜——切片不达源尾部时该式偏小，会静默丢掉尾部通道梯度。

### 8.2 push 映射表（读写侧互换）

shader 语义不变（`dst[b, dst_off+c] = src[b, src_off+c]`，区间外 dst 写 0，线程数 = `total`），反向把**梯度当 src、新输出当 dst**并互换偏移：

| push 槽 | shader 语义 | 反向注入值 |
|---|---|---|
| [0] | B | `grad.shape[0]` |
| [1] | shader C_src（读侧宽） | `grad.shape[1]`（= C_dst） |
| [2] | shader C_dst（写侧宽） | `cached_src_channels_` |
| [3] | HW | `shape[2] * shape[3]` |
| [4] | shader src_off（读偏移） | `dst_off_` |
| [5] | shader dst_off（写偏移） | `src_off_` |
| [6] | count | `count_` |
| [7] | total（写侧全量） | `B * cached_src_channels_ * HW` |

bindings：`[0] = grad_output`（作 shader src，const_cast 绑定与 copy_into_gpu 既有写法一致）、`[1] = 新输出`（作 shader dst）。dispatch 组数 = `total`。选核：四变体 + name `"channel_slice"`（与 forward 同名合法——shader 缓存键 = name + 变体轴）+ dtype 轴 = `grad_output.dtype()`；输出按 `grad_output.dtype()` 分配、`set_shape({B, cached_src_channels_, H, W})`，dispatch 成功后**不下载**直接返回。

### 8.3 与 CPU backward 的等价性论证

CPU backward（:100-108）：

```
out = zeros([B, C_src, H, W])，C_src = cached_src_channels_
∀c ∈ [0, count)：out[b, src_off_+c, :] = grad[b, dst_off_+c, :]
```

GPU 侧，对写侧线程 `idx`（分解为 `b, c_dst ∈ [0, C_src), s`）：

- `c_dst ∉ [src_off_, src_off_+count)` → shader 写 0 ≡ CPU 的零填充区间；
- `c_dst ∈ [src_off_, src_off_+count)`，令 `c = c_dst - src_off_ ∈ [0, count)`，shader 读
  `src_idx = b*C_dst*HW + (dst_off_ + c)*HW + s`（由映射 [1]=C_dst、[4]=dst_off_ 代入），
  即 `out[b, src_off_+c, s] = grad[b, dst_off_+c, s]` ≡ CPU 拷贝行。

逐分支一一对应：写侧覆盖范围 = `B * cached_src_channels_ * HW` = CPU 输出体积（守卫 7 保证读侧 `n = B * C_dst * HW` 恰为梯度体积，读不越界）；守卫 6a/6b 保证两侧区间均在各自通道维内。区间外（含 `[0, src_off_)` 与 `[src_off_+count, C_src)`）shader 显式写 0，与 CPU `std::fill` 零填充一致。∎

守卫 5（前向未执行）两侧同拒；守卫 3/4/6 为 CPU 路径校验的 GPU 等价物（CPU 按 `ndim` 校验，GPU 无 ndim 概念改查 shape.size()==4）。差异仅在校验措辞与错误前缀，数值语义零差异。

