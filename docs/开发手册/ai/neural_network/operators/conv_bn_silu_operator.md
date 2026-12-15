# conv_bn_silu_operator

> 模块文件：include/AI/neural_network/operators/conv_bn_silu_operator.h（声明）+ src/AI/neural_network/operators/conv_bn_silu_operator.cpp（实现）
> 职责：Conv+BN+SiLU 融合算子，训练态走子链分步前向保证梯度一致，推理态把 BN+SiLU 熔进卷积输出单 pass，带 GPU CBS 快路径。
> 交叉链接：[../README.md](../README.md)、[composite_operator.md](composite_operator.md)、[conv2d_operator.md](conv2d_operator.md)、[batch_norm_operator.md](batch_norm_operator.md)、[silu_operator.md](silu_operator.md)、[../gpu/shaders/cbs_shader.md](../gpu/shaders/cbs_shader.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

ConvBnSiLUOperator 是 YOLOv8 骨干的基本块，继承 `CompositeOperator` 与 `gpu::GpuOperator`。三个子算子 conv2d、batch_norm、silu 经 `create_sub` 构造并挂链，可训练参数（conv weight/bias + bn gamma/beta）由 `CompositeOperator::parameters()` 统一暴露。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 子链管理与参数聚合 | [composite_operator.md](composite_operator.md) | `add_sub_operator` + 递归收集 |
| 卷积数学 | [conv2d_operator.md](conv2d_operator.md) | 子算子 `"conv2d"` |
| 归一化统计与仿射 | [batch_norm_operator.md](batch_norm_operator.md) | 子算子 `"batch_norm"` |
| SiLU 激活 | [silu_operator.md](silu_operator.md) | 子算子 `"silu"` |
| 推理融合 GPU 核 | [../gpu/shaders/cbs_shader.md](../gpu/shaders/cbs_shader.md) | BN 权重预合成 + 单一 CBS shader |

设计要点：

1. 训练态 BN 需要动态 batch 统计，前向走标准子链 conv→bn→silu，子算子缓存自然就位，backward 继承逆序反向。
2. 推理态跳过独立 BN/SiLU 全量算子，`fuse_forward` 对卷积输出逐像素做归一化+仿射+SiLU。
3. 推理融合路径不产生子链反向缓存，`backward_gpu_tensor` 在推理态响亮失败，交调用方回退。
4. GPU 训练态前向逐子算子委托，各自复用自身 GPU 核。
5. 全程 `mylib::result`，不抛异常。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/operators/conv_bn_silu_operator.h"
```

头文件内部引入树：

```text
conv_bn_silu_operator.h
├── #include "AI/neural_network/operators/composite_operator.h"  → CompositeOperator
├── #include "AI/neural_network/core/tensor.h"                   → Tensor
├── #include "AI/neural_network/gpu/gpu_operator.h"              → gpu::GpuOperator / GpuTensor / ComputeInput / ComputeOutput
└── #include <memory> <string>
```

实现文件追加引入：

```text
conv_bn_silu_operator.cpp
├── #include "AI/neural_network/operators/conv_bn_silu_operator.h"
├── #include "AI/neural_network/operators/batch_norm_operator.h"
├── #include "AI/neural_network/operators/conv2d_operator.h"
├── #include "AI/neural_network/operators/silu_operator.h"
├── #include "AI/neural_network/core/aligned_allocator.h"
├── #include "AI/neural_network/registry/operator_registry.h"
├── #include "AI/neural_network/compute/compute_context.h"
├── #include "AI/neural_network/compute/gpu_path_telemetry.h"
├── #include "AI/neural_network/gpu/shaders/cbs_shader.h"
└── #include <any> <cmath> <map> <string>
```

链接目标为静态库 `mylib_ai_neural_network`。

## 3. 类型定义

本模块不定义独立类型。`setup` 配置键：

| 键 | 期望类型 | 缺省 | 说明 |
|---|---|---|---|
| `in_channels` | `size_t` / `double` / `float` | 0 | 输入通道数，0 报错 |
| `out_channels` | 同上 | 0 | 输出通道数，0 报错，同时作为 BN 的 num_features |
| `kernel_size` | 同上 | 0 | 卷积核边长，0 报错 |
| `stride` / `padding` | 同上 | conv2d 缺省 | 原样透传给 conv2d 子算子 |

conv 子算子拿到的 `conv_cfg.params` 是父配置 `params` 的整体拷贝，`bias_init` 等 conv2d 认识的键一并生效。BN 的 `eps` 键同样经该拷贝进入 conv 配置无碍，但 BN 子算子只收 `num_features`，需要自定义 eps 时走 [batch_norm_operator.md](batch_norm_operator.md) 的配置途径。

## 4. API 参考

### 4.1 setup

```cpp
mylib::result<void> setup(const OperatorConfig& config);
```

处理流程（与实现一致）：

1. 解析 `in_channels` / `out_channels` / `kernel_size`，任一为 0 返回 `invalid_argument`（"ConvBnSiLUOperator::setup: 缺少有效的 in_channels/out_channels/kernel_size"）。
2. 依次 `create_sub("conv2d", conv_cfg)`、`create_sub("batch_norm", bn_cfg)`、`create_sub("silu", silu_cfg)`，失败透传子算子错误码与消息。
3. 三个子算子按 conv → bn → silu 顺序 `add_sub_operator` 挂链，另存 `conv_sub_` / `bn_sub_` / `silu_sub_` 引用。

> ⚠️ `setup` 重建子链，重复调用丢弃已训练参数。训练/推理模式由 BN 子算子的 `set_training` 决定，`CompositeOperator::set_training` 会级联到三个子算子。

### 4.2 forward

```cpp
mylib::result<Tensor> forward(const Tensor& input) override;
```

失败分支：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| 未 setup | `invalid_argument` | ConvBnSiLUOperator::forward: 算子未 setup |
| 训练态子链失败 | 透传子算子错误 | 消息来自 CompositeOperator / 子算子 |
| 推理态 conv 失败 | 透传 conv 错误 | 消息来自 Conv2dOperator |
| fuse_forward 校验失败 | `invalid_argument` | 见下表 |

处理流程：

1. 以 `bn_sub_->training()` 判定模式。
2. 训练态直接 `CompositeOperator::forward(input)`，走 conv→bn→silu。
3. 推理态先 `conv_sub_->forward(input)`，再 `fuse_forward` 单 pass 融合。

`fuse_forward` 失败分支：

| 失败点 | 附带消息 |
|---|---|
| 卷积输出 rank 非 3/4 | ConvBnSiLUOperator::fuse_forward: 卷积输出须为 4D [N,C,H,W] 或 3D [C,H,W] |
| bn 子算子类型异常 | ConvBnSiLUOperator::fuse_forward: bn 子算子类型异常 |
| bn 参数不足 2 个 | ConvBnSiLUOperator::fuse_forward: bn 参数缺失 |
| running 统计长度与通道数不符 | ConvBnSiLUOperator::fuse_forward: bn 运行统计与通道数不一致 |

融合公式：`u = gamma * ((z - mean) / sqrt(var + eps)) + beta`，`y = silu(u)`，其中 mean/var 来自 BN 的 running 统计。3D 输入输出 squeeze 回 3D。

### 4.3 backward

```cpp
// 继承 CompositeOperator::backward
mylib::result<Tensor> backward(const Tensor& grad_output) override;
```

逆序执行 silu → bn → conv。只有训练态 forward 走子链时子算子缓存齐备，梯度一致。推理融合前向不填子链缓存，此时 CPU backward 会由子算子报缺缓存错误。

### 4.4 GPU 快路径

```cpp
bool supports_gpu() const override { return true; }
bool gpu_kernel_supported() const override { return true; }
mylib::result<gpu::ComputeOutput> forward_device(const gpu::ComputeInput& in) override;
mylib::result<gpu::GpuTensor> forward_gpu_impl(const gpu::GpuTensor& input) override;
mylib::result<gpu::GpuTensor> backward_gpu_tensor(const gpu::GpuTensor& grad_output) override;
void warm_prologue_params(LayoutKind layout) override;
void flush_param_grads_to_parameters() override;
void collect_pending_param_grads(std::vector<gpu::GpuTensor*>& out) override;
void finish_pending_param_grads(bool ok) override;
void clear_pending_param_grads() override;
bool sync_cpu_backward_cache_from_gpu() override;
```

**推理态折权缓存（T6）**：

```cpp
void invalidate_fold_cache();
bool fold_cache_valid() const;
std::uint64_t fold_cache_hits() const;
std::uint64_t fold_cache_misses() const;
```

缓存内容是折后 `W'/b'` 的 GPU 驻留张量（`share_buffer`，无 host 镜像）。环境变量 `MYLIB_CBS_FOLD_CACHE=0` 可关闭（仅 A/B 取数，回到每次重折 + 重传；缺省启用）。依据：`include/AI/neural_network/operators/conv_bn_silu_operator.h:72-88`、`src/AI/neural_network/operators/conv_bn_silu_operator.cpp:83-87`、`:510-517`。

`forward_device` 分模式：训练态走 `training_gpu_forward`，逐子算子委托 `forward_device`（conv2d→bn→silu 各自 GPU 核）；推理态走 `forward_gpu_impl`，把 BN gamma/beta 与 running 统计预合成后跑单一 [../gpu/shaders/cbs_shader.md](../gpu/shaders/cbs_shader.md) 的 CBS 核。任一环节失败经 `fallback_forward` 调 CPU `forward` 并记账，无 CPU 输入时返回 `internal_error`。

**折权缓存键（含上下文世代）**：键 = `compute_context::generation()`（**最先混入**）+ conv W/b 与 BN γ/β 的 `Parameter::version` + running mean/var 内容哈希 + eps + 结构（IC/OC/K/S/P）+ `in_dtype` + layout + 后端。**世代一变 ⇒ 键必变 ⇒ 必 miss ⇒ 重折 + 新设备上传**；同世代同键则 `memcmp==0` 命中，直接复用上次折叠并驻留的缓冲（语义与改前一致）。`invalidate_fold_cache()` 保留为**世代之外**的显式失效入口（绕过 version 直接改权、测试构造）。依据：`src/AI/neural_network/operators/conv_bn_silu_operator.cpp:418-458`、`:510-517`、`include/AI/neural_network/operators/conv_bn_silu_operator.h:80-85`。


GPU 路径典型失败点：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| 未 setup | `invalid_argument` | ConvBnSiLU GPU: 算子未 setup |
| GPU 上下文不可用 | `unavailable` | GPU 上下文不可用 |
| 子算子类型异常 | `invalid_argument` | ConvBnSiLU GPU: 子算子类型异常 |
| 无法推算输入空间尺寸 | `invalid_argument` | ConvBnSiLU GPU: 无法推算输入空间尺寸 |
| BN 参数缺失 | `invalid_argument` | ConvBnSiLU GPU: 参数缺失 |
| CBS 着色器 / 描述符 / 调度失败 | `internal_error` | 设置 CBS 着色器失败 / 创建 CBS 描述符集失败 / CBS GPU 调度失败: … |
| 训练态子链前向失败 | 透传 | ConvBnSiLU 训练态 conv/bn/silu 前向失败: … |
| 路径整体不可用 | `unavailable` | ConvBnSiLU GPU 路径不可用 |

`backward_gpu_tensor` 仅训练态可用，逆序委托 silu → bn → conv 各自的 `backward_gpu_tensor`，参数梯度由子算子写 GPU pending，批尾 flush 读回。失败分支：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| 未 setup | `invalid_argument` | ConvBnSiLU GPU 反向: 算子未 setup |
| 推理态调用 | `unavailable` | ConvBnSiLU GPU 反向: 推理态融合路径无训练反向（需训练态子链前向） |
| GPU 上下文不可用 | `unavailable` | GPU 上下文不可用 |
| grad_output 无有效 GPU 缓冲 | `invalid_argument` | ConvBnSiLU GPU 反向: grad_output 无有效 GPU 缓冲 |
| 子算子不支持 GPU | `unavailable` | ConvBnSiLU GPU 反向: stage 不支持 GPU |
| 子算子反向失败 | 透传 | ConvBnSiLU GPU 反向: stage 失败: … |
| 子算子返回非 GPU 张量 | `invalid_argument` | ConvBnSiLU GPU 反向: stage 返回非 GPU 张量（子算子内部降级） |

反向入口先把 `compute_device()` 下发到三个子算子（与前向同向），防止“前向干净回退、反向却照跑”。批尾接口递归作用于子算子，语义同 [batch_norm_operator.md](batch_norm_operator.md) §4.6。`sync_cpu_backward_cache_from_gpu` 递归同步：conv 重建 input/col，bn 取回统计，silu 重建 sigmoid。

## 5. 行为详解

### 5.1 错误码对照表

| 失败点 | 返回错误码 |
|---|---|
| setup / forward / fuse_forward 校验 | `invalid_argument` |
| GPU 上下文不可用、推理态 GPU 反向、子算子无 GPU 支持 | `unavailable` |
| CBS 着色器、描述符、调度失败 | `internal_error` |
| 子算子前反向失败 | 透传子算子错误码 |
| serialize / deserialize | `unsupported`（继承 CompositeOperator） |

### 5.2 训练态与推理态对照

| 项 | 训练态 | 推理态 |
|---|---|---|
| CPU 前向 | 子链 conv→bn→silu | conv + fuse_forward 单 pass |
| BN 统计 | batch 统计并更新 running | running 统计 |
| 中间张量 | conv/bn/silu 各自缓存 | 只有 conv 输出 |
| CPU 反向 | 继承逆序子链 | 子算子缺缓存，报错 |
| GPU 前向 | 逐子算子委托 | BN 预合成 + 单一 CBS 核 |
| GPU 精度轴 | 子算子各自按 dtype | **fp16 存储（路线 A）**：`pick_shader` 按输入 dtype 选 `k_conv_bn_silu_forward_fp16_{glsl,hlsl}`，name 后缀 `_fp16` 独立缓存键；无 native 源 ⇒ 只计 `fp16_nodes`、不记 `fp16_unsupported_nodes` |
| GPU 反向 | silu→bn→conv 逆序 | `unavailable` 响亮失败 |

### 5.3 模式判定

训练/推理由 BN 子算子的 `training()` 决定，不是本算子的独立状态。`set_training` 级联三个子算子后 `bn->training()` 即反映全局模式。只动 `bn_sub_` 时可能出现子链模式不一致，生产链统一用 `set_training`。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 训练与推理前向

```cpp
#include "AI/neural_network/operators/conv_bn_silu_operator.h"

using AI::neural_network::core::Tensor;

int main() {
    AI::neural_network::operators::ConvBnSiLUOperator block;

    // ① 3 进 16 出，3x3 s1 p1
    AI::neural_network::core::OperatorConfig cfg;
    cfg.params["in_channels"]  = static_cast<size_t>(3);
    cfg.params["out_channels"] = static_cast<size_t>(16);
    cfg.params["kernel_size"]  = static_cast<size_t>(3);
    cfg.params["stride"]       = static_cast<size_t>(1);
    cfg.params["padding"]      = static_cast<size_t>(1);
    if (!block.setup(cfg).success) return 1;

    std::mt19937 rng(0);
    block.init_params(rng);

    Tensor x({1, 3, 8, 8});
    std::fill(x.values().begin(), x.values().end(), 0.1f);

    // ② 训练态：子链前向
    block.set_training(true);
    auto tr = block.forward(x);

    // ③ 推理态：融合单 pass
    block.set_training(false);
    auto ir = block.forward(x);
    return (tr.success && ir.success) ? 0 : 1;
}
```

### 6.2 错误处理范式

```cpp
auto fr = block.forward(x);
if (!fr.success) {
    switch (fr.error) {
        case mylib::error_code::invalid_argument:
            // 未 setup 或形状/参数校验失败
            break;
        default:
            // 子算子错误，读 error_string()
            break;
    }
}
```

## 7. 常见问题

**推理态能 backward 吗？**

不能走 GPU 反向。融合前向不产生子链反向缓存，`backward_gpu_tensor` 返回 `unavailable`（"推理态融合路径无训练反向"）。训练请保持训练态前向。

**融合前向与子链前向数值一样吗？**

推理态下一致口径是 BN 推理公式加 SiLU，即 `silu(gamma*(z-mean)/sqrt(var+eps)+beta)`，与 [batch_norm_operator.md](batch_norm_operator.md) 推理态加 [silu_operator.md](silu_operator.md) 的组合同公式。训练态不做融合，用 batch 统计。

**setup 里的 stride/padding 传到哪了？**

整体进 conv 子算子。`conv_cfg.params` 是父配置 params 的拷贝，conv2d 认识的键（含 `bias_init`）都会生效。

**为什么训练态不融合？**

BN 训练态依赖当前 batch 的动态统计，融合要先算统计量才能合成权重，收益有限。方案选择训练态走子链保证缓存与梯度一致。

**GPU 前向失败会丢结果吗？**

不会。`fallback_forward` 调 CPU forward 并标记 CPU 结果，与 [conv2d_operator.md](conv2d_operator.md) 的回退语义一致。

**shutdown 再 initialize 后第一次前向为什么必慢一次？**

因为世代变了：折权缓存键含 `compute_context::generation()`，`shutdown()` 与成功 `initialize()` 各 +1 ⇒ 跨两个世代，上一世代驻留的 `W'/b'` 缓冲属于已销毁设备，必须重折并重新上传。这是**正确性设计**（杜绝命中悬空 buffer），不是缺陷；一次 `shutdown`→`initialize` 的增量恒为 2。依据：`include/AI/neural_network/compute/compute_context.h:150-168`、`src/AI/neural_network/operators/conv_bn_silu_operator.cpp:422-432`。
