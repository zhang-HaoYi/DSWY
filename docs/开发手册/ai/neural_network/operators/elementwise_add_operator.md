# elementwise_add_operator

> 模块文件：include/AI/neural_network/operators/elementwise_add_operator.h（声明）+ src/AI/neural_network/operators/elementwise_add_operator.cpp（实现）
> 职责：逐元素相加内部算子，`out = sanitize(a + b)`，非有限结果置 0，供 C2f 的 shortcut 前向与反向梯度累加使用，另有不出 GPU 的静态加法助手。
> 交叉链接：[../README.md](../README.md)、[../core/operator.md](../core/operator.md)、[c2f_operator.md](c2f_operator.md)、[channel_slice_operator.md](channel_slice_operator.md)、[../gpu/shaders/elementwise_add_shader.md](../gpu/shaders/elementwise_add_shader.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)
- [8. 反向 GPU 多输出通道](#8-反向-gpu-多输出通道)

## 1. 模块定位

ElementwiseAddOperator 是多输入叶子原语，注册类型串 `"_elementwise_add"`。多输入契约是恰好 2 个输入、元素数一致。CPU 与 GPU 两条实现的 sanitize 语义逐元素一致。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 逐元素加与 sanitize | 本模块 | CPU 循环与 GPU shader |
| GPU 加法核 | [../gpu/shaders/elementwise_add_shader.md](../gpu/shaders/elementwise_add_shader.md) | `k_elementwise_add_*`，自带非有限值防护 |
| shortcut 编排 | [c2f_operator.md](c2f_operator.md) | `f_{i+2} = t + f_{i+1}` 与梯度累加 |
| 反向梯度累加 | DAGTrainer | 经静态 `add_gpu` 复用，无需算子实例 |

设计要点：

1. 单输入 `forward` 退化为逐元素 sanitize，保持 `OperatorBase` 契约可用。
2. 单输入 `forward_device` 显式硬失败，防路由失误静默产出形状对值错的结果。
3. `backward_multi` 给两条支路各一份独立梯度副本，避免下游就地累加互相污染。
4. NaN 防护只覆盖 add 累加点，grad_input 的最终 sanitize 由 [c2f_operator.md](c2f_operator.md) 显式补齐。
5. 无超参，`serialize` / `deserialize` 恒为空对象 `"{}"`。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/operators/elementwise_add_operator.h"
```

头文件内部引入树：

```text
elementwise_add_operator.h
├── #include "AI/neural_network/core/operator.h"      → OperatorBase
├── #include "AI/neural_network/core/tensor.h"        → Tensor
├── #include "AI/neural_network/basic/parameter.h"    → Parameter
├── #include "AI/neural_network/gpu/compute_io.h"     → rhi::compute_shader_config
├── #include "AI/neural_network/gpu/gpu_tensor.h"     → gpu::GpuTensor
├── #include "AI/neural_network/gpu/gpu_operator.h"   → gpu::GpuOperator / ComputeInput / ComputeOutput
└── #include <vector> <random>
```

实现文件追加引入：

```text
elementwise_add_operator.cpp
├── #include "AI/neural_network/operators/elementwise_add_operator.h"
├── #include "AI/neural_network/compute/compute_context.h"
├── #include "AI/neural_network/compute/gpu_path_telemetry.h"
├── #include "AI/neural_network/gpu/shaders/elementwise_add_shader.h"
├── #include "AI/neural_network/gpu/shaders/fp16_select.h"
└── #include <algorithm> <cmath>
```

链接目标为静态库 `mylib_ai_neural_network`。GLSL 与 DX12 原生 HLSL 双后端，着色器管线名 `elementwise_add`，入口 `main`，`local_size_x = 256`，push 常量只有一个元素数。

## 3. 类型定义

本模块不定义独立类型。内部只有一个空参数列表 `parameters_`。CPU 侧 sanitize 规则：

| 输入值 | 输出 |
|---|---|
| NaN | 0 |
| ±inf | 0 |
| 有限值 | 原值 |

GPU shader 逐行同一规则，两端对拍数值一致。

## 4. API 参考

### 4.1 forward / forward_multi

```cpp
mylib::result<Tensor> forward(const Tensor& input) override;
mylib::result<Tensor> forward_multi(const std::vector<Tensor>& inputs) override;
```

`forward` 单输入语义：逐元素 sanitize 后返回同形状新张量，无失败路径。`forward_multi` 失败分支：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| 输入数不等于 2 | `invalid_argument` | ElementwiseAdd: 需要恰好 2 个输入 |
| 两输入元素数不一致 | `invalid_argument` | ElementwiseAdd: 两输入元素数不一致 |

成功时 `out[i] = sanitize(a[i] + b[i])`，形状取第一个输入。

### 4.2 backward / backward_multi

```cpp
mylib::result<Tensor> backward(const Tensor& grad_output) override;
mylib::result<std::vector<Tensor>> backward_multi(const Tensor& grad_output) override;
```

`y = a + b` 对任一支路的偏导都是 1，所以 `backward` 直接成功返回梯度本身，`backward_multi` 返回两个独立副本。无失败路径。

> ⚠️ `backward_multi` 的两份梯度是独立张量，不是同一份的两次引用。下游会就地累加梯度，共享副本会互相污染。

### 4.3 forward_device / forward_multi_device

```cpp
mylib::result<gpu::ComputeOutput> forward_device(const gpu::ComputeInput& in) override;
mylib::result<gpu::ComputeOutput>
forward_multi_device(const std::vector<gpu::ComputeInput>& inputs) override;
```

`forward_device` 恒失败：`invalid_argument`，消息 "ElementwiseAdd: 本算子需恰好 2 个输入，单输入设备入口不可用，请走 forward_multi_device"。错误码选 `invalid_argument`（契约违反），`unavailable` 留给 GPU 上下文不可用。

`forward_multi_device` 的设备一致性契约是“前层与后层同设备”，不因输入在 CPU 就整体回退：

| 分支 | 判定 | 输入处理 | 输出 |
|---|---|---|---|
| GPU | `compute_device()==RHI` 且上下文可用 | GPU 输入共享缓冲零传输，CPU 输入本层上传一次 | GPU 数据 |
| CPU | 其余情形 | CPU 输入直用，GPU-only 输入本层下载一次 | CPU 数据 |

失败分支：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| 输入数不等于 2 | `invalid_argument` | ElementwiseAdd: 需要恰好 2 个输入 |
| 输入既无 CPU 也无 GPU 数据 | `invalid_argument` | ElementwiseAdd: 输入既无 GPU 缓冲也无 CPU 数据 / 既无 CPU 数据也无 GPU 缓冲 |
| GPU 输入下载失败（CPU 分支） | `internal_error` | ElementwiseAdd CPU 回退: GPU 输入下载失败 |
| 上传分配/上传失败 | `internal_error` | `ctx.last_error()` |
| add_gpu 失败 | 透传 | 消息来自 add_gpu |

GPU 分支的自传 dtype 取已在 GPU 的那个输入的 dtype（保证双操作数一致），两侧皆 CPU 时随 `ctx.active_dtype()`。含 GPU 输入的 CPU 回退记 `diagnostics::note_gpu_fallback`，CPU 输入上传记 `diagnostics::upload_site_scope("elem_add_from_cpu")`。

> ⚠️ 这与 [concat_operator.md](concat_operator.md) 的“非全 GPU 则整体回退 CPU”刻意不同。本原语上传一次的开销小于整层 CPU 计算，见 .cpp 内注释。

### 4.4 add_gpu 静态助手

```cpp
static mylib::result<gpu::GpuTensor> add_gpu(const gpu::GpuTensor& a,
                                             const gpu::GpuTensor& b);
```

GPU 缓冲进、GPU 缓冲出，全程不出 GPU，供 DAGTrainer 反向梯度累加复用。失败分支：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| GPU 上下文不可用 | `unavailable` | ElementwiseAdd: GPU 上下文不可用 |
| 输入缺 GPU 缓冲 | `invalid_argument` | ElementwiseAdd: 输入缺少 GPU 缓冲 |
| 元素数为 0 或不一致 | `invalid_argument` | ElementwiseAdd: 元素数不匹配 |
| 双操作数 dtype 不一致 | `invalid_argument` | ElementwiseAdd: 双操作数存储精度不一致，回退 CPU |
| 输出分配失败 | `internal_error` | `ctx.last_error()` |
| 着色器设置失败 | `internal_error` | ElementwiseAdd 着色器设置失败 |
| 调度失败 | `internal_error` | ElementwiseAdd 调度失败: + 调度器错误消息 |

形状随 a 传播（逐元素加不改变形状），调用方据此解析 B/C/H/W。dtype 守卫的原因是着色器变体按单轴选择，混合精度会按错误布局静默读数。

### 4.5 无参接口

```cpp
const std::vector<Parameter*>& parameters() override;   // 恒空
std::string type() const override;                       // "_elementwise_add"
mylib::result<void> init_params(std::mt19937&) override; // 恒成功
mylib::result<std::string> serialize() const override;   // 恒 "{}"
mylib::result<void> deserialize(const std::string&) override; // 恒成功
```

## 5. 行为详解

### 5.1 错误码对照表

| 失败点 | 返回错误码 |
|---|---|
| forward_multi / forward_multi_device 输入契约 | `invalid_argument` |
| forward_device 单输入 | `invalid_argument`（硬失败） |
| add_gpu 上下文不可用 | `unavailable` |
| GPU 分配、着色器、调度失败 | `internal_error` |
| forward / backward / backward_multi | 无失败路径 |

### 5.2 NaN 防护覆盖范围

| 路径 | 防护点 | 是否覆盖 |
|---|---|---|
| add 累加（shortcut 反向） | 本原语 sanitize | 是 |
| grad_f[0]（只经 channel_slice） | 无 | 否，需 C2f 链尾补齐 |
| cv1 反向链输出 | 无 | 否，需 C2f 链尾补齐 |

GPU 侧 add 累加点早置零，C2f 的 `sanitize_grad_gpu` 在链尾再补一次，两条防线职责不同，见 [c2f_operator.md](c2f_operator.md) §5.3。

### 5.3 状态与复用

无状态，无缓存，可多处复用同一实例。`add_gpu` 是纯函数式助手，不需要实例。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 两输入相加

```cpp
#include "AI/neural_network/operators/elementwise_add_operator.h"

using AI::neural_network::core::Tensor;

int main() {
    AI::neural_network::operators::ElementwiseAddOperator add;

    // ① 两个同形状张量
    Tensor a({2, 4});
    Tensor b({2, 4});
    std::fill(a.values().begin(), a.values().end(), 1.5f);
    std::fill(b.values().begin(), b.values().end(), 2.5f);

    // ② 前向：逐元素 4.0
    auto fr = add.forward_multi({a, b});

    // ③ 反向：两条支路各拿一份梯度副本
    if (fr.success) {
        Tensor g(fr.value().shape());
        std::fill(g.values().begin(), g.values().end(), 1.0f);
        auto br = add.backward_multi(g);
        // br.value[0] 与 br.value[1] 各自独立，内容都是 g
        return br.success ? 0 : 1;
    }
    return 1;
}
```

### 6.2 NaN 防护

```cpp
Tensor a({2});
Tensor b({2});
a.values()[0] = std::numeric_limits<float>::quiet_NaN();
b.values()[0] = 1.0f;
auto fr = add.forward_multi({a, b});
// fr.value.values()[0] == 0.0f，NaN 被 sanitize
```

### 6.3 单输入设备入口硬失败

```cpp
AI::neural_network::gpu::ComputeInput in;
auto r = add.forward_device(in);
// r.success == false
// r.error == mylib::error_code::invalid_argument
// 应改用 forward_multi_device
```

## 7. 常见问题

**forward_device 为什么恒失败？**

本算子是多输入算子，单输入设备入口无从推断另一个加数。基类默认实现会静默退化成 sanitize(a)，形状对值错。设备侧入口请用 `forward_multi_device`。

**两输入形状可以不同吗？**

只要元素数一致即可相加，形状取第一个输入。生产用法（C2f shortcut）两输入同形。

**CPU 与 GPU 的 NaN 处理一致吗？**

一致。sanitize 规则相同（NaN/±inf 置 0），CPU 循环与 shader 逐元素同结果，对拍不红。这与 C2f 层面的 NaN 时机分歧是两回事，见 [c2f_operator.md](c2f_operator.md) §5.3。

**为什么不照 concat 的“非全 GPU 就回退”策略？**

本原语是叶子原语，缺 GPU 数据的输入上传一次的开销远小于整层 CPU 计算。若一律回退，前层一次 CPU 回退会吃掉 C2f 子链的 GPU 覆盖率。

**backward_multi 的两份梯度会互相影响吗？**

不会。实现各拷一份独立张量。共享同一份时下游的就地累加会互相污染，这正是分开拷贝的原因。

> 上述结论针对 **CPU 路径**。GPU 路径的多输出反向刻意改为共享缓冲返回，见 §8。

## 8. 反向 GPU 多输出通道

### 8.1 接口契约

覆写 `GpuOperator::backward_gpu_multi_tensor`（基类 `gpu_operator.h` 默认返回 `unavailable`，调用方失败即回退 CPU `backward_multi`）：

```cpp
mylib::result<std::vector<gpu::GpuTensor>> backward_gpu_multi_tensor(
    const gpu::GpuTensor& grad_output) override;
```

输入单份 GPU 梯度，输出恰好 2 份 `GpuTensor`（与前向输入数一致），均持 GPU 缓冲、不下载。`y = a + b` 对任一支路的偏导为 1，故两支路梯度都是 `grad_output` 本身。

### 8.2 守卫清单

守卫消息前缀统一 `"ElementwiseAdd backward"`：

| 序 | 失败点 | 返回错误码 | 消息 |
|---|---|---|---|
| 1 | GPU 上下文不可用（`!ctx.available()`） | `unavailable` | ElementwiseAdd backward: GPU 上下文不可用 |
| 2 | `!grad_output.has_gpu_buffer()` 或 `element_count()==0` | `invalid_argument` | ElementwiseAdd backward: grad_output 未持 GPU 缓冲或元素数为 0 |

无前向缓存依赖（backward 不读输入、只复制梯度），故无 Concat 式的「前向缓存缺失」守卫，也不需要 `sync_cpu_backward_cache_from_gpu` 覆写。

### 8.3 零拷贝（共享缓冲）论证

成功路径返回两份 `grad_output.share_buffer()`——`buffer_`（`shared_ptr`）/`element_count_`/`layout_`/`shape_`/`dtype_` 全随源传播、不拷 host 数据，**零分配、零 dispatch**。

共享不会互污的依据：GPU 侧梯度累加全部走本模块静态助手 `add_gpu(prev, part)`（函数式——分配全新 `out` 缓冲、两输入只读绑定）；`dag_trainer.cpp` bwd_gpu_multi 块的首次写入 `store_gpu_authoritative` 之后，对该上游梯度的后续累加同样分配新缓冲、只读旧值。且已 grep 全 `AI/neural_network` 分支核实**不存在任何原地写梯度缓冲的路径**：

- 各算子 backward dispatch 中 `grad_output.buffer()` 恒以只读输入 binding 绑定（binding 0/1），输出恒为独立缓冲；
- C2f 的 `sanitize_grad_gpu` 是 `add_gpu(g, zero)` 函数式（全零加数 `gpu_sanitize_zero_` 只作输入绑定）；
- `Parameter::add_grad_inplace` 只作用于 CPU `std::vector<float>`（参数梯度，与层间梯度缓冲无关）；
- 最大范数裁剪发生在 `optimizer.step()` 的 CPU 参数梯度上（`compute_clip_scale_`），不在 GPU 层间梯度缓冲上。

### 8.4 与 CPU 深拷贝的差异与等价性

| 维度 | CPU `backward_multi` | GPU `backward_gpu_multi_tensor` |
|---|---|---|
| 两份梯度 | 独立深拷贝张量 | 共享同一底层 buffer（`share_buffer` ×2） |
| 拷贝/调度开销 | 2 次张量拷贝 | 零 |
| 深拷贝的理由 | CPU 侧存在**就地累加**路径，共享会互相覆盖 | GPU 侧无原地写路径（见 §8.3），无需拷贝 |

等价性：下游对每份 part 的全部消费——`add_gpu` 只读加数、`store_gpu_authoritative` 共享保活、`download` 回读——均为只读，故共享返回与两份独立拷贝产出的上游梯度数值逐位一致。

### 8.5 trainer 接线（R4，零改动）

`dag_trainer.cpp` 的 `bwd_gpu_multi` 独占计时块（约 :1486-1622）：

1. ① 梯度已在 GPU → `share_buffer` 零传输；② 仅多输入（`deps.size()>1`）且 GPU 无 → 关批自上传；③ 两侧皆无 → 落 CPU `backward_multi`；
2. 调 `gop->backward_gpu_multi_tensor(g_grad)`（:1536），记 `note_gpu_resident_backward((type()+"_multi"), ok)`；
3. 成功则逐份写回上游：已有 GPU 梯度 → `add_gpu(prev.gpu, part)` 累加（:1552）；仅 CPU 权威 → 下载上传后 `add_gpu`（:1579）；两侧皆无 → `store_gpu_authoritative` 首次写入（:1595）；任一份失败只丢该份贡献、不回退 CPU（防双重累加）；
4. 失败 → `clear_pending_param_grads()` 后落到下方 CPU `backward_multi`（GPU 侧未写出任何上游，无双重累加）。
