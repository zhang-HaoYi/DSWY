# gpu_operator

> 模块文件：include/AI/neural_network/gpu/gpu_operator.h（全部实现内联在头文件中，无对应 .cpp）
> 职责：GPU 算子基类（内嵌分发层），提供设备一致性加最少传输的通用 GPU 输入准备模板 `run_gpu_forward`、双通道缓存、参数梯度批尾钩子与反向入口。
> 交叉链接：[../README.md](../README.md)、[gpu_tensor.md](./gpu_tensor.md)、[compute_io.md](./compute_io.md)、[../compute/compute_context.md](../compute/compute_context.md)、[../compute/compute_device.md](../compute/compute_device.md)、[../compute/gpu_path_telemetry.md](../compute/gpu_path_telemetry.md)、[../core/operator.md](../core/operator.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

GpuOperator 是具体 GPU 算子多继承时挂的基类（与 OperatorBase 并列），负责把"前层数据在哪"这个问题收成一个通用入口：前层在 GPU 就共享 buffer，前层在 CPU 就本层上传一次，然后调子类的核实现。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 算子抽象与参数定义 | OperatorBase | 见 [../core/operator.md](../core/operator.md)，GpuOperator 不注入该抽象层 |
| 输入准备与传输决策 | GpuOperator::run_gpu_forward | 本模块，共享或上传二选一 |
| GPU 核本体 | 具体算子 | override `forward_gpu_impl` / `backward_gpu_impl` |
| CPU 回退决定权 | 具体算子 forward_device | 各算子掌握自身 shape 知识，本基类只报告失败 |
| 实际上传/下载/分配 | compute_context | 见 [../compute/compute_context.md](../compute/compute_context.md) |

设计要点：

1. 不注入 OperatorBase 抽象层，仅作为可复用模板辅助，保持多层抽象纯净。
2. CPU 回退由具体算子的 `forward_device` 内决定。
3. 全程 `mylib::result` 返回，不抛异常。
4. 双通道缓存 `gpu_input_cache_` / `gpu_output_cache_` 供反向与读回复用，减少重传。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/gpu/gpu_operator.h"
```

头文件内部引入树：

```text
gpu_operator.h
├── #include "mylib/result.hpp"                              → mylib::result / mylib::error_code
├── #include "AI/neural_network/compute/compute_device.h"    → compute::compute_device
├── #include "AI/neural_network/compute/compute_context.h"   → compute_context 单例（分配/上传/精度状态）
├── #include "AI/neural_network/gpu/gpu_tensor.h"            → GpuTensor
└── #include "AI/neural_network/gpu/compute_io.h"            → ComputeInput / ComputeOutput
```

依赖说明：

| 依赖 | 方式 | 说明 |
|---|---|---|
| `mylib::result` | 头文件引入 | mylib 公共库的返回值包装，本分支全链路使用 |
| `compute::compute_context` | `instance()` 单例 | 用到 `available()`、`allocate_gpu_tensor`、`active_dtype()`、`upload_to_gpu`、`last_error()` |
| `diagnostics::upload_site_scope` | 间接引入 | 定义于 include/AI/neural_network/compute/gpu_path_telemetry.h，上传站点分桶记账，见 [../compute/gpu_path_telemetry.md](../compute/gpu_path_telemetry.md) |
| `Tensor` | 间接引入 | 经 compute_io.h，用到 `values()`、`size()`、`ndim()`、`shape()` |

本模块无编译单元，全部成员函数内联在类定义内。

## 3. 类型定义

### 3.1 GpuOperator 成员

类定义于 `AI::neural_network::gpu` 命名空间，带虚析构 `virtual ~GpuOperator() = default;`。

| 成员 | 可见性 | 类型 | 默认值 | 说明 |
|---|---|---|---|---|
| `device_` | protected | `compute::compute_device` | `CPU` | 目标设备，由执行结构体在构建时设置 |
| `gpu_input_cache_` | protected | `GpuTensor` | 空 | 本层 GPU 输入缓存，前层 GPU 输出共享而来 |
| `gpu_output_cache_` | protected | `GpuTensor` | 空 | 本层 GPU 输出缓存，dispatch 成功且不下载 |

> ⚠️ `gpu_input_cache_` 可能被旧通道反向的输入补传改写（silu 的 `backward_gpu_impl` 驻留缓存重传会写它）。不要把它当纯前向产物读取。

### 3.2 使用的错误码

返回值均为 `mylib::result<T>`，本模块出现的失败码：

| 错误码 | 触发点 | 附带信息 |
|---|---|---|
| `mylib::error_code::unavailable` | `!gpu_enabled()`；`forward_gpu_impl` 默认实现；`backward_gpu_impl` 默认实现；`backward_gpu_tensor` 默认实现 | "GPU 路径不可用" / "算子无 GPU 核实现" / "算子无 GPU backward 核实现" / "算子无 GPU 张量反向实现" |
| `mylib::error_code::internal_error` | `allocate_gpu_tensor` 失败；`upload_to_gpu` 失败 | `ctx.last_error()` |
| `mylib::error_code::invalid_argument` | 输入既无 GPU 缓冲也无 CPU 数据 | "无输入数据" |

`run_gpu_backward` 的 `!gpu_enabled()` 出口返回 "GPU backward 路径不可用"，码为 `unavailable`。

## 4. API 参考

### 4.1 设备与门控

#### `set_compute_device` / `compute_device`

```cpp
void set_compute_device(compute::compute_device d);
compute::compute_device compute_device() const;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `d` | `compute::compute_device` | 目标设备（CPU 或 RHI），由执行结构体在构建时设置 |

存取 `device_`。默认 `CPU`，不显式设置时 GPU 快路径不会启用。

#### `gpu_enabled`

```cpp
bool gpu_enabled() const;
```

返回 `device_ == RHI && gpu_kernel_supported() && compute::compute_context::instance().available()`。三个条件任一不满足即 false，`run_gpu_forward` / `run_gpu_backward` 据此整体走 CPU 回退。

### 4.2 前向主入口

#### `run_gpu_forward`

```cpp
mylib::result<GpuTensor> run_gpu_forward(const ComputeInput& in);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `in` | `const ComputeInput&` | 设备感知输入，见 [compute_io.md §3.2](./compute_io.md) |

| 返回 | 含义 |
|---|---|
| success | 持有 GPU 缓冲的输出 GpuTensor（不下载） |
| failure | GPU 路径不可用，调用方回退 CPU，错误码见 [§3.2](#32-使用的错误码) |

处理流程（与实现一致）：

1. 入口无条件 `gpu_output_cache_ = GpuTensor()`，失效旧输出缓存。
2. `!gpu_enabled()` 时返回 `unavailable`。
3. 准备输入 `gpu_in`，按来源二选一：
   - `in.has_gpu()`：`gpu_in = in.gpu.share_buffer()`，零传输。
   - `in.has_cpu()`：`allocate_gpu_tensor(gpu_in, in.cpu.size(), in.layout, ctx.active_dtype())`，失败返回 `internal_error`；`gpu_in.set_host(in.cpu.values(), in.layout)`；`in.cpu.ndim() > 0` 时把 shape 转成 `std::vector<size_t>` 传入 `set_shape`；在 `diagnostics::upload_site_scope site("run_gpu_fwd")` 作用域内 `upload_to_gpu(gpu_in)`，失败返回 `internal_error`。
   - 两者皆无：返回 `invalid_argument`，"无输入数据"。
4. `gpu_input_cache_ = gpu_in`，缓存输入供反向或回退读回。
5. `auto out = forward_gpu_impl(gpu_in)`，失败原样返回。
6. `gpu_output_cache_ = out.value()` 并返回 `out`。

### 4.3 参数驻留与梯度 Epilogue 钩子

这些钩子默认全部为 no-op 或空实现，由带参算子与复合算子 override。`use_gpu == false` 时训练器不调用，纯 CPU 路径零行为变化。

```cpp
virtual void warm_prologue_params(LayoutKind layout);
virtual void flush_param_grads_to_parameters();
virtual void collect_pending_param_grads(std::vector<GpuTensor*>& out);
virtual void finish_pending_param_grads(bool ok);
virtual void clear_pending_param_grads();
virtual bool sync_cpu_backward_cache_from_gpu();
```

| 钩子 | 调用时机 | 契约 |
|---|---|---|
| `warm_prologue_params` | begin_batch 之前 | 批前参数驻留预热。带 GPU 权重缓存的算子（Conv2d/Dense）override 调 `ensure_params_on_gpu`（version 未变则 0 字节）；复合算子（C2f/SPPF/CBS）override 递归预热带参子算子。失败不参与控制流，Compute 段内的 ensure 仍会再试 |
| `flush_param_grads_to_parameters` | end_batch_submit 之后 | 批尾统一下载参数梯度 scratch 并 `add_grad_inplace` 累加进 Parameter（纯累积，不除 batch）。无 pending 时 no-op |
| `collect_pending_param_grads` | N3 批量 readback 收集阶段 | 把本层（复合含子树）仍 pending 的 GPU 梯度张量指针追加进 `out`（稳定成员地址） |
| `finish_pending_param_grads` | multi 下载完成后 | `ok=true` 时累加进 Parameter 并清 pending；`ok=false` 时丢弃 pending，与逐算子 flush 失败路径一致 |
| `clear_pending_param_grads` | GPU 反向中途失败、回退纯 CPU backward 之前 | 丢弃本层（复合算子含子树）尚未 readback 的 GPU 参数梯度，避免部分 pending 再被 CPU 累加造成双重累加。默认 no-op |
| `sync_cpu_backward_cache_from_gpu` | DAG 训练器在 GPU backward 失败回退 CPU backward 前 | 若前向走了 GPU 且 `gpu_input_cache_` 持有 GPU buffer，取回一次填充 CPU 反向缓存。默认返回 true（无需同步）；返回 false 表示无法取回，CPU 回退不安全 |

> ⚠️ 参数梯度约定：GPU 反向把 dW/db（含 BN 的 gamma/beta 梯度）只写 GPU scratch 成 pending，批内禁止为参数梯度调 `download_from_gpu`，否则首次下载即 flush，把整段 backward 拆碎。读回统一走 Epilogue。

### 4.4 反向入口

#### `run_gpu_backward`

```cpp
mylib::result<Tensor> run_gpu_backward(const Tensor& grad_output);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `grad_output` | `const Tensor&` | CPU 侧梯度 |

与 `forward_device` 对称的 CPU 边界入口。`!gpu_enabled()` 时返回 `unavailable`（"GPU backward 路径不可用"），否则转 `backward_gpu_impl(grad_output)`，输出为 CPU Tensor。

#### `backward_gpu_tensor`

```cpp
virtual mylib::result<GpuTensor> backward_gpu_tensor(const GpuTensor& grad_output);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `grad_output` | `const GpuTensor&` | 已在 GPU 上的梯度 |

GPU 常驻入口，全程不出 GPU，返回 GPU 上的 dX。反向所需输入只能来自前向的 `gpu_input_cache_`（零重传），缺失时由子类返回 `unavailable` 交调用方回退 CPU。参数梯度不核内下载，只写 GPU scratch。

默认实现返回 `unavailable`（"算子无 GPU 张量反向实现"）。

> ⚠️ 本入口不经过 `gpu_enabled()` / `compute_device()` 门，与 `run_gpu_forward`、`run_gpu_backward` 不对称，只由各 override 自检 `ctx.available()`。漏给算子 `set_compute_device(RHI)` 时的症状是前向失败、反向却照跑，不是干净回退。不复用 `run_gpu_backward` 的原因是它绑定 CPU 张量边界，走它会强制一次上传加一次下载。

#### `backward_anchor_dtype`

```cpp
GpuDType backward_anchor_dtype() const;
```

反向链存储精度锚。`gpu_input_cache_` 持有 GPU buffer 时返回其 `dtype()`（保证与前向链一致），否则返回 `compute_context::instance().active_dtype()`。DAGTrainer 反向入口的 dy 预传与本算子 `backward_gpu_tensor` 必须取同一锚。autocast 关闭时两分支都返回 fp32。

### 4.5 缓存访问

```cpp
const GpuTensor& gpu_input_cache() const;
const GpuTensor& gpu_output_cache() const;
```

返回 protected 缓存的 const 引用，供 CPU 回退时读取本层 GPU 输入镜像（调用方掌握 shape 语义）。`gpu_output_cache_` 的有效性契约见 [§5.2](#52-gpu_output_cache_-契约)。

### 4.6 子类扩展点（protected）

```cpp
virtual bool gpu_kernel_supported() const;                                   // 默认 false
virtual mylib::result<GpuTensor> forward_gpu_impl(const GpuTensor& input);   // 默认 failure
virtual mylib::result<Tensor> backward_gpu_impl(const Tensor& grad_output);  // 默认 failure
```

| 扩展点 | 默认行为 | 子类职责 |
|---|---|---|
| `gpu_kernel_supported` | 返回 false | 声明本算子是否提供 GPU 核 |
| `forward_gpu_impl` | `unavailable`，"算子无 GPU 核实现" | 输入已持 GPU 缓冲，返回新 GPU 输出，不下载 |
| `backward_gpu_impl` | `unavailable`，"算子无 GPU backward 核实现" | CPU 边界的反向核，返回 CPU Tensor |

## 5. 行为详解

### 5.1 run_gpu_forward 失败出口

| 失败点 | 返回码 | 附带信息 | gpu_output_cache_ 状态 |
|---|---|---|---|
| `!gpu_enabled()` | unavailable | "GPU 路径不可用" | 已被入口失效，实际为空（契约上未定义） |
| allocate_gpu_tensor 失败 | internal_error | `ctx.last_error()` | 同上 |
| upload_to_gpu 失败 | internal_error | `ctx.last_error()` | 同上 |
| 无输入数据 | invalid_argument | "无输入数据" | 同上 |
| `forward_gpu_impl` 失败 | 原样透传 | 子类决定 | 同上 |

五个出口只在成功分支末尾写 `gpu_output_cache_`。入口无条件失效的价值就在这里：一处动作覆盖全部失败出口，不必逐出口打补丁。

### 5.2 gpu_output_cache_ 契约

| 场景 | 缓存内容 |
|---|---|
| 本函数入口 | 无条件重置为空 |
| 本函数成功返回 | 本轮前向产出的 GPU 输出 |
| 本函数失败返回 | 契约上未定义，消费方不得读（实现里实际恒为空张量） |
| 绕过本函数的前向 | 不受不变量保证 |

不受保证的路径（源码注释列出）：

| 路径 | 实测行为 |
|---|---|
| `MaxPoolOperator::forward()`（纯 CPU 前向，SPPF 的 CPU 链直接调它） | 已实测可留下上一轮的 y |
| `C2fOperator::forward_device` 的 `!want_gpu` 早退 | 从不调用 `run_gpu_forward`，实例 y 恒空（不受保证，非"必留陈旧 y"） |
| `ConvBnSiLUOperator` 训练态子链委托 | 从不调用 `run_gpu_forward`，本缓存不由本函数写入 |

> ⚠️ 不要据"y 非空"假定"本轮产出"处处成立。该不变量只覆盖经 `run_gpu_forward` 的路径。

成功路径覆写缓存对本轮成功调用零副作用。旧 y 缓冲的释放时点从"下一次成功赋值"提前到"本次入口"，批处理链对该 buffer 的保活由 compute_shader 的 `bound_storage_buffer_owners_` 强引用负责，与本缓存无关。

### 5.3 输入准备的传输代价

| 输入来源 | 动作 | 传输次数 |
|---|---|---|
| `in.has_gpu()` | `share_buffer()` 共享 buffer、element_count、layout、shape、dtype | 0 |
| `in.has_cpu()` | allocate（按 `ctx.active_dtype()`）+ set_host + upload | 上传 1 次 |
| 两者皆无 | 直接失败 | 0 |

CPU 入口的存储精度随全局精度状态：autocast 关闭时恒 fp32 逐位不变，开启时为 packed fp16，转换在 upload 内部完成。shape 在 `in.cpu.ndim() > 0` 时才传递，供 BN 等需要 B/C/H/W 的算子使用。上传站点在 `diagnostics::upload_site_scope("run_gpu_fwd")` 作用域内，供 batch_io_up 审计分桶。

### 5.4 双反向入口对比

| 维度 | `run_gpu_backward` | `backward_gpu_tensor` |
|---|---|---|
| grad_output | CPU Tensor | GPU GpuTensor |
| 返回 | CPU Tensor | GPU GpuTensor（dX 不出 GPU） |
| 设备门 | 经 `gpu_enabled()` | 不经，自检 `ctx.available()` |
| 反向输入来源 | 子类自行处理 | 只能来自 `gpu_input_cache_` |
| 参数梯度 | 由子类处理 | 只写 GPU scratch，Epilogue 读回 |
| 默认实现 | `unavailable` | `unavailable` |

### 5.5 参数梯度失败语义

| 事件 | 行为 |
|---|---|
| 某层 GPU 反向失败 | 不设 pending，该层走纯 CPU 累加；其它已驻留层的 pending 不受影响 |
| 回退前清理 | `clear_pending_param_grads` 只清本层子树，防止部分子算子 pending 再被 CPU 累加 |
| N3 批量 readback | `collect_pending_param_grads` 收集指针后由调用方一次 multi 下载，fence 数从 3N 降为 3（DX12），再 `finish_pending_param_grads` 收尾 |
| `finish_pending_param_grads(false)` | 丢弃 pending，与逐算子 flush 失败路径"本步该层梯度丢弃"一致 |

### 5.6 精度锚规则

| 前向状态 | `backward_anchor_dtype()` 返回 |
|---|---|
| `gpu_input_cache_` 持有 GPU buffer | `gpu_input_cache_.dtype()` |
| 无驻留（前向走 CPU 或尚无缓存） | `compute_context::instance().active_dtype()` |

反向的 dy/dx/权重缓存必须同一存储精度，着色器变体按单轴选择。autocast 关闭时两分支均 fp32，与既有行为逐位一致。

## 6. 完整示例

示例未在本环境编译，属源码推导。

```cpp
#include "mylib/result.hpp"
#include "AI/neural_network/gpu/gpu_operator.h"

using namespace AI::neural_network;
using AI::neural_network::gpu::ComputeInput;
using AI::neural_network::gpu::GpuOperator;
using AI::neural_network::gpu::GpuTensor;

// ① 具体算子多继承：OperatorBase 侧略，这里只展示 GpuOperator 挂法
class ReluLikeOp : public GpuOperator {
protected:
    bool gpu_kernel_supported() const override { return true; }

    mylib::result<GpuTensor> forward_gpu_impl(const GpuTensor& in) override {
        // 实际算子在此创建输出缓冲、绑 shader 并 dispatch
        GpuTensor out = in.share_buffer();
        return mylib::result<GpuTensor>::success(out);
    }
};

mylib::result<GpuTensor> run(ReluLikeOp& op, const Tensor& cpu_in) {
    // ② 构建期设置目标设备，决定 gpu_enabled()
    op.set_compute_device(compute::compute_device::RHI);

    // ③ 设备感知输入 + 通用分发
    ComputeInput in = ComputeInput::from_cpu(cpu_in, LayoutKind::image);
    auto out = op.run_gpu_forward(in);
    if (!out.ok()) {
        // ④ 失败即 CPU 回退，由具体算子的 forward_device 决定
        return out;
    }
    return out;
}
```

## 7. 常见问题

**为什么 `gpu_output_cache_` 要在入口失效而不是逐个失败出口清理？**

`run_gpu_forward` 有五个失败出口，逐出口补写既容易漏，也无法覆盖绕过本函数的调用方。入口一处失效用一个动作覆盖全部出口，成功路径再覆写，见 [§5.1](#51-run_gpu_forward-失败出口)。

**`backward_gpu_tensor` 为什么不受 `set_compute_device` 控制？**

源码注释明确本入口不经过 `gpu_enabled()` 门，只由各 override 自检 `ctx.available()`。漏设 RHI 设备时前向会干净回退，反向却照跑。调用方与实现需按此不对称行为排错，见 [§5.4](#54-双反向入口对比)。

**参数梯度能在反向核里直接下载吗？**

不能。GPU 反向只把 dW/db 写 GPU scratch 成 pending，批内下载会把整段 backward 拆碎。读回统一在批尾 Epilogue 完成，见 [§4.3](#43-参数驻留与梯度-epilogue-钩子)。

**回退 CPU backward 前要注意什么？**

先调 `clear_pending_param_grads` 丢弃未读回的 GPU 参数梯度，再按需调 `sync_cpu_backward_cache_from_gpu` 取回 CPU 反向缓存。后者返回 false 说明无法取回，CPU 回退不安全，见 [§5.5](#55-参数梯度失败语义)。
