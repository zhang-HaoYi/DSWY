# dense_operator

> 模块文件：include/AI/neural_network/operators/dense_operator.h（声明）+ src/AI/neural_network/operators/dense_operator.cpp（实现）
> 职责：全连接算子，`y = x * W^T + b`，带 weight/bias 两个可训练参数与 GPU dense shader 快路径。
> 交叉链接：[../README.md](../README.md)、[../core/operator.md](../core/operator.md)、[../basic/parameter.md](../basic/parameter.md)、[../gpu/shaders/dense_shader.md](../gpu/shaders/dense_shader.md)、[../registry/operator_registry.md](../registry/operator_registry.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

DenseOperator 按 `[batch, in_features]` 处理，1D 输入视作单样本。权重 `[out_features, in_features]`、偏置 `[out_features]`，注册类型串 `"dense"`。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 矩阵乘与梯度数学 | 本模块 | 三层循环实现，无 gemm 依赖 |
| 权重容器与梯度累积 | [../basic/parameter.md](../basic/parameter.md) | `add_grad_inplace` 纯累积 |
| GPU 全连接核 | [../gpu/shaders/dense_shader.md](../gpu/shaders/dense_shader.md) | `k_dense_forward/backward_*` |

设计要点：

1. 权重不再由 config 传入，构造或 `setup` 时分配，`init_params` 用 He 初始化。
2. 前向缓存输入（统一扩展为 `[batch, in]`），反向算 dw/db/dx。
3. 权重 GPU 驻留按 `Parameter::version` 判脏，未变零重传。
4. 参数梯度纯累积，不除 batch。
5. 全程 `mylib::result`，不抛异常。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/operators/dense_operator.h"
```

头文件内部引入树：

```text
dense_operator.h
├── #include "AI/neural_network/core/operator.h"      → OperatorBase / OperatorConfig
├── #include "AI/neural_network/core/tensor.h"        → Tensor
├── #include "AI/neural_network/basic/parameter.h"    → Parameter
├── #include "AI/neural_network/gpu/gpu_operator.h"   → gpu::GpuOperator / GpuTensor / ComputeInput / ComputeOutput
└── #include <vector> <random>
```

实现文件追加引入：

```text
dense_operator.cpp
├── #include "AI/neural_network/operators/dense_operator.h"
├── #include "AI/neural_network/registry/operator_registry.h"
├── #include "AI/neural_network/compute/compute_context.h"
├── #include "AI/neural_network/compute/gpu_path_telemetry.h"
├── #include "AI/neural_network/gpu/shaders/dense_shader.h"
├── #include "AI/neural_network/gpu/shaders/fp16_select.h"
└── #include <cmath> <any> <random>
```

链接目标为静态库 `mylib_ai_neural_network`。

## 3. 类型定义

本模块不定义独立类型。`setup` 配置键：

| 键 | 期望类型 | 缺省 | 说明 |
|---|---|---|---|
| `in_features` | `size_t` / `double` / `float` | 0 | 输入特征数，0 报错 |
| `out_features` | 同上 | 0 | 输出特征数，0 报错 |

结构访问器 `in_features()` / `out_features()` 为 protected，`setup` 后由子类或友元读取。

## 4. API 参考

### 4.1 构造与 setup

```cpp
DenseOperator();
DenseOperator(size_t in_features, size_t out_features);
mylib::result<void> setup(const OperatorConfig& config);
```

`setup` 解析两个键，任一为 0 返回 `invalid_argument`（"DenseOperator::setup: 缺少有效的 in_features/out_features"）。成功时 `allocate_params` 分配权重与偏置（默认填零）并重建 `parameters_`。

> ⚠️ `setup` 与带参构造都重新分配参数张量，重复调用丢弃已训练权重。

### 4.2 forward

```cpp
mylib::result<Tensor> forward(const Tensor& input) override;
```

输入 1D `[in]` 或 2D `[batch, in]`，输出 `[batch, out]`。失败分支：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| 未 setup | `invalid_argument` | DenseOperator::forward: 算子未配置 in_features/out_features |
| 布局断言失败 | 透传 `check_layout` 错误 | 消息来自 `check_layout` |
| rank 非 1/2 | `invalid_argument` | DenseOperator::forward: 输入维度须为 1D 或 2D |
| 特征数不匹配 | `invalid_argument` | DenseOperator::forward: 输入特征数不匹配 |

处理流程（与实现一致）：

1. 解析 batch 与特征数，1D 视作 batch=1。
2. 输入缓存进 `cached_input_`（1D 先扩展成 `[1, in]`）。
3. 逐输出特征累加 `acc = bias + Σ x[k] * W[j][k]`，写入 `[batch, out]`。

### 4.3 backward

```cpp
mylib::result<Tensor> backward(const Tensor& grad_output) override;
```

梯度形状须为 `[batch, out_features]`，其中 batch 取自 `cached_input_`。失败分支：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| 梯度形状不匹配 | `invalid_argument` | DenseOperator::backward: 梯度形状不匹配 |

处理流程（与实现一致）：

1. 逐样本逐输出特征累加 `db[j] += g`、`dw[j][k] += g * x[k]`、`dx[k] += g * W[j][k]`。
2. `add_grad_inplace` 累积 dw/db 到参数，返回 `[batch, in]` 的 dx。

> ⚠️ 未 forward 先 backward 时 `cached_input_` 为空，batch 推断为 1，梯度形状校验通常直接报“梯度形状不匹配”，错误消息不区分“缺缓存”与“形状错”。

### 4.4 parameters / init_params / 序列化

```cpp
const std::vector<Parameter*>& parameters() override;   // weight、bias
std::string type() const override;                       // "dense"
mylib::result<void> init_params(std::mt19937& rng) override;
mylib::result<std::string> serialize() const override;   // 恒 "{}"
mylib::result<void> deserialize(const std::string&) override; // 恒成功
```

`init_params` 未配置返回 `invalid_argument`（"DenseOperator::init_params: 算子未配置"）。权重 He 初始化 `std = sqrt(2 / in_features)`，偏置归零，随机源取入参 rng。

### 4.5 GPU 快路径

```cpp
bool supports_gpu() const override { return true; }
mylib::result<gpu::ComputeOutput> forward_device(const gpu::ComputeInput& in) override;
mylib::result<gpu::GpuTensor> backward_gpu_tensor(const gpu::GpuTensor& grad_output) override;
void warm_prologue_params(LayoutKind layout) override;
void flush_param_grads_to_parameters() override;
void collect_pending_param_grads(std::vector<gpu::GpuTensor*>& out) override;
void finish_pending_param_grads(bool ok) override;
void clear_pending_param_grads() override;
bool sync_cpu_backward_cache_from_gpu() override;
void invalidate_gpu_param_cache();
```

`forward_device` 先走 `gpu::GpuOperator::run_gpu_forward`，失败且 `in.has_cpu()` 时经 `diagnostics::note_gpu_fallback` 记账后调 CPU `forward`，无 CPU 输入返回 `internal_error`（"Dense GPU 回退缺少 CPU 输入"）。GPU 核为 [../gpu/shaders/dense_shader.md](../gpu/shaders/dense_shader.md) 的 `k_dense_forward_*`。

GPU 路径典型失败点：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| GPU 上下文不可用 | `unavailable` | GPU 上下文不可用 |
| 权重驻留分配/上传失败 | `internal_error` | `ctx.last_error()` |
| 着色器 / 描述符 / 调度失败 | `internal_error` | 设置 Dense 着色器失败 / 创建 Dense 描述符集失败 / Dense GPU 调度失败: … |
| backward 上传、分配、下载失败 | `internal_error` | backward GPU 上传失败 / 权重分配失败 / grad_input 分配失败 / 下载 grad_input 失败 等 |
| backward 缺反向缓存 | `unavailable` | 消息来自 `backward_gpu_impl` 的缓存检查 |

`backward_gpu_tensor` 的 dX 不出 GPU，dW/db 写 `gpu_pending_dw_` / `gpu_pending_db_` scratch，批尾由 `flush_param_grads_to_parameters` 或 `collect_pending_param_grads` + `finish_pending_param_grads` 读回累加，失败或回退前 `clear_pending_param_grads` 丢弃。

`ensure_params_on_gpu(layout, dtype)` 版本判脏逻辑同 [conv2d_operator.md](conv2d_operator.md) §4.5：版本、尺寸、精度未变零重传。dtype 跟链路精度，fp16 轨缓存 packed half。外部直接改权重后必须 `invalidate_gpu_param_cache()`。

`sync_cpu_backward_cache_from_gpu` 从 GPU 输入缓存下载重建 `cached_input_`，供回退 CPU backward。

## 5. 行为详解

### 5.1 错误码对照表

| 失败点 | 返回错误码 |
|---|---|
| setup / forward / backward 形状校验 | `invalid_argument` |
| GPU 上下文不可用、backward 缺缓存 | `unavailable` |
| GPU 分配、上传、着色器、描述符、调度失败 | `internal_error` |
| GPU 回退缺 CPU 输入 | `internal_error` |
| serialize / deserialize | 无失败路径 |

### 5.2 形状约定

| 项 | 约定 |
|---|---|
| 权重 | `[out_features, in_features]` |
| 偏置 | `[out_features]` |
| 输入 | 1D `[in]` 或 2D `[batch, in]` |
| 输出 | `[batch, out]` |
| 反向缓存 | `cached_input_` 统一 `[batch, in]` |

1D 输入的前向输出是 2D `[1, out]`，不 squeeze 回 1D，与 conv/BN 的 3D 兼容策略不同。

### 5.3 梯度语义

dw/db 纯累积，不除 batch。多次 backward 之间不 `zero_grad` 会叠梯度。dx 逐样本累加 `g * W` 行贡献，形状 `[batch, in]`。

### 5.4 并发与内存

结构参数与缓存都是实例成员，单实例不支持并发 forward/backward 交错。GPU 驻留含 `gpu_weight_cache_`、`gpu_bias_cache_` 与两个 pending 梯度 scratch。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 典型前反向

```cpp
#include "AI/neural_network/operators/dense_operator.h"

using AI::neural_network::core::Tensor;

int main() {
    // ① 128 进 10 出
    AI::neural_network::operators::DenseOperator fc(128, 10);
    std::mt19937 rng(0);
    if (!fc.init_params(rng).success) return 1;

    // ② 前向：[4, 128] → [4, 10]
    Tensor x({4, 128});
    std::fill(x.values().begin(), x.values().end(), 0.1f);
    auto fr = fc.forward(x);
    if (!fr.success) return 1;

    // ③ 反向：梯度 [4, 10]
    Tensor g(fr.value().shape());
    std::fill(g.values().begin(), g.values().end(), 1.0f);
    auto br = fc.backward(g);
    return br.success ? 0 : 1;
}
```

### 6.2 单样本 1D 输入

```cpp
Tensor x({128});
auto fr = fc.forward(x);
// fr.value 形状 [1, 10]，不 squeeze 回 1D
```

### 6.3 错误处理范式

```cpp
auto br = fc.backward(g);
if (!br.success) {
    switch (br.error) {
        case mylib::error_code::invalid_argument:
            // 梯度不是 [batch, 10]，或没 forward 过
            break;
        default:
            break;
    }
}
```

## 7. 常见问题

**为什么 backward 报“梯度形状不匹配”？**

梯度必须是 `[batch, out_features]`。没 forward 过时 `cached_input_` 为空，batch 推断为 1，形状校验直接失败。先成功 forward 一次。

**1D 输入的输出是 1D 吗？**

不是。1D 输入视作单样本，输出统一 `[1, out]`。需要 1D 结果时自己 squeeze。

**权重初始化是 He 还是 Xavier？**

He：`std = sqrt(2 / in_features)`，偏置归零。头文件注释写“He/Xavier 随机”，实现只有 He 一种。

**权重改了 GPU 上还是旧值？**

同 [conv2d_operator.md](conv2d_operator.md)：驻留按 `Parameter::version` 判脏，绕过 `dec_inplace` 直接改数据后要调 `invalidate_gpu_param_cache()`。

**参数梯度会除以 batch 吗？**

不会。dw/db 纯累积，归一化由训练器处理。
