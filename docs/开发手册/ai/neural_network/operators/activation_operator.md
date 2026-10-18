# activation_operator

> 模块文件：include/AI/neural_network/operators/activation_operator.h（声明）+ src/AI/neural_network/operators/activation_operator.cpp（实现）
> 职责：逐元素激活算子，支持 ReLU、Sigmoid、Tanh、LeakyReLU 的前向与反向，带 GPU 快路径。
> 交叉链接：[../README.md](../README.md)、[../core/operator.md](../core/operator.md)、[../gpu/gpu_operator.md](../gpu/gpu_operator.md)、[../gpu/shaders/elementwise_shader.md](../gpu/shaders/elementwise_shader.md)、[../registry/operator_registry.md](../registry/operator_registry.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

ActivationOperator 对输入张量逐元素施加激活函数，无参数。它是首批 GPU 快路径样板算子之一，`forward_device` 走 `GpuOperator::run_gpu_forward` 通用分发，失败时在本算子内回退 CPU。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 激活前反向数学 | 本模块 | CPU 循环与 GPU 着色器两条实现 |
| 输入准备与传输 | [../gpu/gpu_operator.md](../gpu/gpu_operator.md) | `run_gpu_forward` 共享或上传 |
| 激活着色器核 | [../gpu/shaders/elementwise_shader.md](../gpu/shaders/elementwise_shader.md) | `k_elementwise_activation_*` 与 `k_elementwise_activation_backward_*` |
| 算子注册与构造 | [../registry/operator_registry.md](../registry/operator_registry.md) | 类型串 `"activation"` |

设计要点：

1. 无参数算子，`parameters()` 返回空列表，`init_params` 直接成功。
2. 前向缓存输入供反向求导，缓存回收于下一次前向。
3. ReLU 为普通无上界 ReLU，前反向导数一致。
4. 全程 `mylib::result`，不抛异常。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/operators/activation_operator.h"
```

头文件内部引入树：

```text
activation_operator.h
├── #include "AI/neural_network/core/operator.h"      → OperatorBase / OperatorConfig
├── #include "AI/neural_network/core/tensor.h"        → Tensor
└── #include "AI/neural_network/gpu/gpu_operator.h"   → gpu::GpuOperator / gpu::ComputeInput / gpu::ComputeOutput
```

实现文件追加引入：

```text
activation_operator.cpp
├── #include "AI/neural_network/operators/activation_operator.h"
├── #include "AI/neural_network/registry/operator_registry.h"
├── #include "AI/neural_network/compute/compute_context.h"
├── #include "AI/neural_network/compute/gpu_path_telemetry.h"
├── #include "AI/neural_network/gpu/shaders/elementwise_shader.h"
├── #include "AI/neural_network/gpu/shaders/fp16_select.h"
└── #include <cmath>
```

链接目标为静态库 mylib_ai_neural_network。CPU 侧数学依赖 `<cmath>` 的 `std::exp` / `std::tanh`。

## 3. 类型定义

### 3.1 ActivationType

激活函数类型枚举。取值顺序与着色器 push 常量 act 编码一致。

| 枚举值 | act 编码 | 前向公式 | 反向公式 |
|---|---|---|---|
| `RELU` | 0 | `x > 0 ? x : 0` | `xi > 0 ? g : 0` |
| `SIGMOID` | 1 | `1 / (1 + exp(-x))` | `g * s * (1 - s)`，s 为 sigmoid(xi) |
| `TANH` | 2 | `tanh(x)` | `g * (1 - t * t)`，t 为 tanh(xi) |
| `LEAKY_RELU` | 3 | `x > 0 ? x : 0.01f * x` | `xi > 0 ? g : 0.01f * g` |

### 3.2 ActivationOperator 私有成员

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `activation_type_` | `ActivationType` | 构造参数指定 | 激活类型 |
| `negative_slope_` | `float` | `0.01f` | LeakyReLU 负斜率配置项，见 [§5.5](#55-negative_slope_-未接入计算) |
| `parameters_` | `std::vector<Parameter*>` | 空 | 空参数列表 |
| `cached_input_` | `Tensor` | 空 | 前向输入缓存，供反向求导 |

## 4. API 参考

### 4.1 构造与基本查询

```cpp
explicit ActivationOperator(ActivationType type);
ActivationType activation_type() const;
std::string type() const;                              // 返回 "activation"
const std::vector<Parameter*>& parameters() override;  // 返回空列表
mylib::result<void> init_params(std::mt19937& rng) override;  // 直接 success
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `type` | `ActivationType` | 激活类型，写入 `activation_type_` |

### 4.2 setup

```cpp
mylib::result<void> setup(const OperatorConfig& config);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `config` | `const OperatorConfig&` | 算子配置，`params` 中查找键 `"negative_slope"` |

流程（与实现一致）：在 `config.params` 找 `"negative_slope"`，依次尝试 `std::any_cast` 为 `float`、`double`、`int`，命中即转 float 写入 `negative_slope_`，cast 抛异常时捕获并忽略。恒返回 `success`。

### 4.3 forward

```cpp
mylib::result<Tensor> forward(const Tensor& input) override;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `input` | `const Tensor&` | 输入张量，形状任意 |

返回 success 携带与输入同形状的输出张量。无失败分支。

流程：先 `cached_input_ = input` 整体缓存，然后按元素数循环，按 [§3.1](#31-activationtype) 公式逐元素写入输出。

### 4.4 backward

```cpp
mylib::result<Tensor> backward(const Tensor& grad_output) override;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `grad_output` | `const Tensor&` | 上游梯度，元素数应与缓存输入一致 |

返回 success 携带与 `grad_output` 同形状的 `dx`。无失败分支。

流程：取 `cached_input_.data()` 为 `x`，逐元素按 [§3.1](#31-activationtype) 反向公式计算。`x` 为空指针时 `xi` 按 0 处理（见 [§5.4](#54-缓存缺失时的反向行为)）。

> ⚠️ 输出直接覆写，不做梯度累加。多次 backward 需由调用方自行累加。

### 4.5 forward_device

```cpp
mylib::result<gpu::ComputeOutput> forward_device(const gpu::ComputeInput& in) override;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `in` | `const gpu::ComputeInput&` | 设备感知输入，见 [../gpu/compute_io.md](../gpu/compute_io.md) |

处理流程（与实现一致）：

1. `gpu::GpuOperator::run_gpu_forward(in)`。成功则包成 `ComputeOutput::gpu_result(gout.value(), in.layout)` 返回，结果不下载。
2. 失败回退 CPU：要求 `in.has_cpu()`，否则返回 `internal_error`（"激活 GPU 回退缺少 CPU 输入"）。
3. 调 `forward(in.cpu)`，失败原样透传错误码与消息。
4. 成功包成 `ComputeOutput::cpu_result(r.value(), in.layout)` 返回。

| 失败点 | 返回 | 附带日志或信息 |
|---|---|---|
| `run_gpu_forward` 失败且无 CPU 输入 | internal_error | "激活 GPU 回退缺少 CPU 输入" |
| CPU `forward` 失败 | 原样透传 | 无（CPU forward 恒成功） |

### 4.6 序列化

```cpp
mylib::result<std::string> serialize() const override;
mylib::result<void> deserialize(const std::string& data) override;
```

`serialize` 恒返回字符串 `"{}"`。`deserialize` 忽略入参，恒返回 success。

> ⚠️ 序列化不携带 `activation_type_` 与 `negative_slope_`，反序列化也不恢复任何状态。算子类型需由构造与注册链路另行保存。

### 4.7 GPU 接口（含 GpuOperator 核接口）

```cpp
// 公有（声明区与 Silu 头文件对齐；dX 不出 GPU）
bool sync_cpu_backward_cache_from_gpu() override;
mylib::result<gpu::GpuTensor> backward_gpu_tensor(const gpu::GpuTensor& grad_output) override;

// protected 核接口
bool gpu_kernel_supported() const override;                                   // 返回 true
mylib::result<gpu::GpuTensor> forward_gpu_impl(const gpu::GpuTensor& input) override;
mylib::result<Tensor> backward_gpu_impl(const Tensor& grad_output) override;
```

#### sync_cpu_backward_cache_from_gpu（回退 CPU 前取回输入镜像）

`dag_trainer` 在双 GPU 通道（`backward_gpu_tensor` 与 `backward_gpu_impl`）皆失败、准备回退 CPU backward 前调用本接口。基类默认返回 `true`（= 无需同步）；Activation 的 CPU backward 四种激活导数全部依赖 `cached_input_`，而 GPU 前向成功时 CPU `forward` 从未跑过 ⇒ `cached_input_` 恒空 ⇒ 不取回则 CPU 以 `xi=0` 静默算错梯度（见 [§5.4](#54-缓存缺失时的反向行为)）。因此本算子覆写之，镜像 `SiluOperator::sync_cpu_backward_cache_from_gpu` 的流程（唯一差异：无需 `build_cpu_backward_cache_` 步，Activation 反向按需现场求导）：

1. `cached_input_.size() > 0`（CPU 前向已填充）→ 早退 `true`，无需下载。
2. `!gpu_input_cache_.has_gpu_buffer()`（无 GPU 输入源可取回）→ 返回 `false`。
3. `share_buffer()` + `download_from_gpu`（仅回退路径这一次下载）→ 失败返回 `false`。
4. 按驻留 shape（无 shape 则退化为元素数）重建 `cached_input_`，拷贝 min(镜像, 下载) 个元素 → 返回 `true`。

#### forward_gpu_impl

| 阶段 | 动作 | 失败返回 |
|---|---|---|
| 上下文检查 | `ctx.available()` | unavailable，"GPU 上下文不可用" |
| 分配输出 | `allocate_gpu_tensor(out, input.element_count(), input.layout(), input.dtype())` | internal_error，`ctx.last_error()` |
| 选核 | `pick_shader(..., "elementwise_activation", is_dx12, input.dtype())` | 无 |
| 配置 | `entry_point="main"`，`local_size_x=256`，push 常量 `{n, (uint32_t)activation_type_}` | 无 |
| 绑定 | binding 0 = 输入 x，binding 1 = 输出 y，均为 storage_buffer | 无 |
| set_shader | `disp->set_shader(cfg)` | internal_error，"设置激活着色器失败" |
| 描述符集 | `create_and_bind_descriptor_set(bindings)` | internal_error，"创建激活描述符集失败" |
| 调度 | `dispatch_global(n, 1, 1)` | internal_error，"激活 GPU 调度失败: " + `dr.error_message` |

成功返回持有 GPU 缓冲的输出，不下载。输出 dtype 随输入 dtype，混合链自洽。

#### backward_gpu_tensor（GPU 张量反向，dX 不出 GPU）

结构对齐 `SiluOperator::backward_gpu_tensor`：守卫链 → 分配 → dispatch → 不下载返回。反向所需的输入零重传地取自前向的 `gpu_input_cache_`。守卫与错误（顺序与实现一致）：

| 顺序 | 失败点 | 返回 |
|---|---|---|
| 1 | GPU 上下文不可用 | `unavailable`（"Activation backward: GPU 上下文不可用"） |
| 2 | `grad_output` 无 GPU 缓冲或元素数为 0 | `invalid_argument` |
| 3 | 缺少前向 GPU 输入缓存 `gpu_input_cache_` | `unavailable` |
| 4 | 输入缓存元素数与梯度不一致 | `invalid_argument` |
| 5 | dy 与输入缓存 dtype 不一致（混合精度链） | `unavailable`（消息注明回退 CPU） |
| — | dX 分配失败 / set_shader 或描述符集失败 / 调度失败 | `internal_error` |

流程要点：`gpu_x = gpu_input_cache_.share_buffer()`（零重传）；`gpu_dx` 按 `grad_output.dtype()` 分配（`LayoutKind::image`），有 shape 时传播；选核 `pick_shader(..., "activation_backward", is_dx12, grad_output.dtype())`，push 常量 `{n, (uint32_t)activation_type_}`（与 Silu 的唯一结构差异：额外携带 act）；绑定 0 = x、1 = dy（const 共享）、2 = dx；dispatch 成功后 **dX 不下载**，直接 `success(move(gpu_dx))`。

#### backward_gpu_impl（CPU 梯度通道薄包装）

重构为「上传 dy → 调 `backward_gpu_tensor` → 下载 dX」的薄包装，对齐 `SiluOperator::backward_gpu_impl` 模式；核代码唯一实现于 `backward_gpu_tensor`，两条通道共用同一反向着色器与 push 常量。处理流程：

1. 入口打印诊断日志 `print(MES::_inf, "<Activation> [DIAG] entering backward_gpu_impl")`。
2. `ctx.available()` 检查，失败返回 unavailable。
3. 以 `backward_anchor_dtype()` 为存储精度分配 `gpu_dy`（失败 internal_error，`ctx.last_error()`），`set_host(grad_output.values(), ...)`，`ndim>0` 时 set_shape，在 `diagnostics::upload_site_scope site("act_bwd_dy")` 内上传（遥测站点对齐 Silu 的 `"silu_bwd_dy"` 惯例），失败返回 internal_error（"Activation backward GPU 上传失败"）。
4. 驻留复用判定（与 silu 先例同构）：`gpu_input_cache_` 持有 buffer 且（无 CPU 镜像 `cached_input_` 或元素数一致）→ 复用驻留；否则若 `cached_input_` 非空则重新上传为 fresh 驻留（无 scope，对齐 Silu 输入补传惯例，失败 internal_error，"Activation backward GPU 输入上传失败"）——把陈旧驻留当成本次输入会静默产出错梯度。
5. 调 `backward_gpu_tensor(gpu_dy)`，失败原样透传错误码与消息。
6. `share_buffer()` 后 `download_from_gpu`，失败 internal_error（"Activation backward GPU 下载 grad_input 失败"）。
7. 把 host 数据拷入与 `grad_output` 同形状（无形状则按元素数）的 Tensor 返回。

> ⚠️ 相对重构前的行为收窄（与 Silu 同语义）：`cached_input_` 与驻留缓存皆缺失时不再把空镜像上传后静默计算，而是由张量反向守卫失败响亮透传、交由调用方回退 CPU backward（CPU 侧对空缓存的 xi=0 行为见 [§5.4](#54-缓存缺失时的反向行为)）。

## 5. 行为详解

### 5.1 GPU dispatch 参数一览

| 项 | forward_gpu_impl | backward_gpu_tensor | backward_gpu_impl（薄包装） |
|---|---|---|---|
| 着色器名 | `elementwise_activation` | `activation_backward` | 同 `backward_gpu_tensor`（委托） |
| push 常量 | `[n, act]` | `[n, act]` | 同左 |
| local_size_x | 256 | 256 | 同左 |
| dispatch | `(n, 1, 1)` | `(n, 1, 1)` | 同左 |
| binding 0 | 输入 x | 驻留输入 x（`gpu_input_cache_` 共享） | 同左 |
| binding 1 | 输出 y | 上游梯度 dy（GPU 共享） | 同左 |
| binding 2 | 无 | 输出 dx | 同左 |
| 精度轴 | 随输入 `input.dtype()` | dX 随 `grad_output.dtype()`（守卫 5 保证与驻留一致） | dy 随 `backward_anchor_dtype()` |

着色器四变体（glsl/hlsl × fp32/fp16）的核语义见 [../gpu/shaders/elementwise_shader.md](../gpu/shaders/elementwise_shader.md)。act 编码与 ActivationType 枚举顺序一致，其它取值在着色器里兜底为 LeakyReLU。

### 5.2 GPU 与 CPU 数值一致性边界

| 细节 | CPU | GPU |
|---|---|---|
| ReLU 判定 | `x > 0` | 着色器同判 `> 0` |
| LeakyReLU 斜率 | 硬编码 0.01f | 着色器按 0.01 常量 |
| fp16 模式 | CPU 恒 float 计算 | 存储精度随链路，累加与中间值口径见着色器手册 |

### 5.3 失败码汇总

| 失败点 | 返回码 | 消息 |
|---|---|---|
| GPU 上下文不可用（前向） | unavailable | "GPU 上下文不可用" |
| 输出缓冲分配失败 | internal_error | `ctx.last_error()` |
| set_shader 失败 | internal_error | "设置激活着色器失败" |
| 描述符集创建失败 | internal_error | "创建激活描述符集失败" |
| dispatch 失败 | internal_error | "激活 GPU 调度失败: " + 错误消息 |
| 回退缺 CPU 输入 | internal_error | "激活 GPU 回退缺少 CPU 输入" |
| GPU 上下文不可用（张量反向） | unavailable | "Activation backward: GPU 上下文不可用" |
| 张量反向 grad_output 无缓冲/空 | invalid_argument | "Activation backward: grad_output 无有效 GPU 缓冲" |
| 张量反向缺输入驻留 | unavailable | "Activation backward GPU: 缺少前向 GPU 输入缓存" |
| 张量反向元素数不一致 | invalid_argument | "Activation backward GPU: 前向输入缓存元素数与梯度不一致" |
| 张量反向 dtype 不一致 | unavailable | "Activation backward GPU: dy 与前向输入缓存存储精度不一致，回退 CPU" |
| 张量反向 dX 分配失败 | internal_error | `ctx.last_error()` |
| 张量反向着色器/描述符集失败 | internal_error | "Activation backward 着色器设置失败" |
| 张量反向调度失败 | internal_error | "Activation backward 调度失败: " + 错误消息 |
| 旧通道 dy 上传失败 | internal_error | "Activation backward GPU 上传失败" |
| 旧通道输入补传失败 | internal_error | "Activation backward GPU 输入上传失败" |
| 旧通道 dX 下载失败 | internal_error | "Activation backward GPU 下载 grad_input 失败" |

### 5.4 缓存缺失时的反向行为

CPU `backward` 取 `cached_input_.data()`，指针为空时每元素 `xi` 按 0 计算。未先 forward 就调 backward 时的输出：

| 激活类型 | xi=0 时的 dx |
|---|---|
| RELU | 0（0 处导数取 0） |
| SIGMOID | `g × 0.25` |
| TANH | `g` |
| LEAKY_RELU | `0.01f × g` |

> ⚠️ 该路径不报错，静默给出上表数值。训练链路应保证前向在反向之前执行。

#### 触发面：GPU 前向后双通道失败回退

除「未 forward 直接 backward」外，还有一条更隐蔽的触发链（Quality Gate R1 修复目标）：

1. `forward_device` 走 GPU 成功 ⇒ 只填充 `gpu_input_cache_`，CPU `forward` 从未跑 ⇒ `cached_input_` **恒空**。
2. 反向时 `backward_gpu_tensor` 与 `backward_gpu_impl` 两条 GPU 通道**皆失败**（如上下文失效、缓存被驱逐、dtype/元素数失配等）。
3. `dag_trainer` 回退 CPU `backward` 前调用 `sync_cpu_backward_cache_from_gpu()`。基类默认 `true`（= 无需同步）；若本算子不覆写，CPU 侧将以 `xi=0` **静默算错梯度**（上表数值，无任何报错）。

修复后：本算子覆写 `sync_cpu_backward_cache_from_gpu`（见 [§4.7](#47-gpu-接口含-gpuoperator-核接口)），在回退前从 `gpu_input_cache_` 下载取回输入镜像填充 `cached_input_`，CPU backward 得以按真实输入求导；取回失败（无驻留 buffer 或下载失败）返回 `false`，调用方按契约处理。

### 5.5 negative_slope_ 未接入计算

`setup` 把 `negative_slope` 写入成员 `negative_slope_`，但 forward、backward 与 GPU push 常量均未消费该字段，LeakyReLU 斜率在两侧都是硬编码 0.01。

| 环节 | 实际斜率 | 是否读 negative_slope_ |
|---|---|---|
| CPU forward | 0.01f | 否 |
| CPU backward | 0.01f | 否 |
| GPU forward / backward | 0.01（着色器常量） | 否 |

配置 `negative_slope` 不会改变输出。此项列入待确认清单，本手册按代码现状描述。

## 6. 完整示例

示例未在本环境编译，属源码推导。

```cpp
#include <cstdio>
#include <random>
#include <vector>
#include "AI/neural_network/operators/activation_operator.h"

using namespace AI::neural_network;
using namespace AI::neural_network::operators;

int main() {
    // ① 构造 ReLU 算子
    ActivationOperator op(ActivationType::RELU);

    // ② 前向（缓存输入）
    Tensor x({3}, {-1.0f, 0.0f, 2.0f});
    auto y = op.forward(x);
    std::printf("y = %g %g %g\n",
                y.value().data()[0], y.value().data()[1], y.value().data()[2]);

    // ③ 反向（用前向缓存求导）
    Tensor dy({3}, {1.0f, 1.0f, 1.0f});
    auto dx = op.backward(dy);
    std::printf("dx = %g %g %g\n",
                dx.value().data()[0], dx.value().data()[1], dx.value().data()[2]);

    // ④ 参数与序列化
    std::printf("params=%zu type=%s ser=%s\n",
                op.parameters().size(), op.type().c_str(),
                op.serialize().value().c_str());
    return 0;
}
```

预期输出：

```text
y = 0 0 2
dx = 0 0 1
params=0 type=activation ser={}
```

## 7. 常见问题

**LeakyReLU 的负斜率能配置吗？**

当前不能生效。`setup` 会存下 `negative_slope`，但计算路径读不到它，两侧斜率固定 0.01，见 [§5.5](#55-negative_slope_-未接入计算)。

**反向输出会累加到已有梯度吗？**

不会。`backward` 直接覆写新分配的 `dx`，梯度累加由外层训练器负责。

**GPU 路径失败会丢结果吗？**

不会。`forward_device` 在 GPU 失败后只要 `in` 携带 CPU 数据就走 CPU forward。前层只在 GPU 且调度失败时会因缺少 CPU 输入报 `internal_error`，见 [§4.5](#45-forward_device)。

**serialize / deserialize 能保存激活类型吗？**

不能。序列化恒为 `"{}"`，反序列化不恢复任何状态，激活类型只存在于构造参数与 `activation_type_`，见 [§4.6](#46-序列化)。
