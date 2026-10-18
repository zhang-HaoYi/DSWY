# DenseOperator · 全连接算子

> 模块：`AI/neural_network/operators`  
> 头文件：`include/AI/neural_network/operators/dense_operator.h`  
> 实现：`src/AI/neural_network/operators/dense_operator.cpp`  
> 交叉链接：[../README.md](../README.md)、[../core/operator.md](../core/operator.md)、[../basic/parameter.md](../basic/parameter.md)、[../gpu/shaders/dense_shader.md](../gpu/shaders/dense_shader.md)、[../registry/operator_registry.md](../registry/operator_registry.md)、[conv2d_operator.md](conv2d_operator.md)

## 职责

有状态可训练全连接层：`y = input * W^T + b`。

- 内建 `weight_`（形状 `[out_features, in_features]`）与 `bias_`（形状 `[out_features]`）两个 `Parameter`
- 结构参数（`in_features` / `out_features`）经带参构造或 `setup(OperatorConfig)` 提供
- 前向按 `[batch, in_features]` 处理；1D 输入视作单样本 `[1, in_features]`
- 全程 `mylib::result`，不抛异常
- 注册类型串 `"dense"`；矩阵乘与梯度数学为三层循环实现，无 gemm 依赖

设计要点：

1. 权重不由 config 传入，构造或 `setup` 时分配，`init_params` 用 He 初始化（`std = sqrt(2 / in_features)`，偏置归零）。
2. 前向缓存输入（统一扩展为 `[batch, in]`），反向算 dw/db/dx。
3. 权重 GPU 驻留按 `Parameter::version` 判脏，未变零重传。
4. 参数梯度纯累积，不除 batch。
5. 全程 `mylib::result`，不抛异常。

## 引入方式与依赖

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

## setup 配置键

`setup` 解析两个键，任一为 0 返回 `invalid_argument`（"DenseOperator::setup: 缺少有效的 in_features/out_features"）。成功时 `allocate_params` 分配权重与偏置（默认填零）并重建 `parameters_`。

| 键 | 期望类型 | 缺省 | 说明 |
|---|---|---|---|
| `in_features` | `size_t` / `double` / `float` | 0 | 输入特征数，0 报错 |
| `out_features` | 同上 | 0 | 输出特征数，0 报错 |

结构访问器 `in_features()` / `out_features()` 为 protected，`setup` 后由子类或友元读取。

> ⚠️ `setup` 与带参构造都重新分配参数张量，重复调用丢弃已训练权重。

## 反向通道

Dense 提供三条反向路径，按训练器调度优先级从高到低：

| 通道 | 入口 | 输入要求 | dX 位置 | dW/db |
|------|------|----------|---------|-------|
| GPU 常驻反向 | `backward_gpu_tensor` | dy 已在 GPU（零传输） | 留在 GPU 返回 | GPU scratch pending，批尾 Epilogue flush |
| 旧 GPU 通道（薄包装） | `backward_gpu_impl`（经 `run_gpu_backward`） | CPU Tensor dy | 下载到 CPU Tensor | 同上（经内部调用常驻核） |
| 纯 CPU 反向 | `backward` | CPU Tensor dy | CPU Tensor | 直接 `add_grad_inplace` |

### `backward_gpu_tensor`（GPU 常驻反向，R2）

核心实现，结构对齐 `Conv2dOperator::backward_gpu_tensor` 的常驻模式，守卫集按 Dense 语义裁剪：

1. **五守卫链**（按守卫分别带 `Dense backward`/`Dense backward GPU` 前缀，守卫 1 无前缀）：
   - 守卫 1：`ctx.available()` — GPU 上下文可用 → `unavailable`
   - 守卫 2：`grad_output.has_gpu_buffer() && n > 0` — dy 持有有效 GPU 缓冲 → `invalid_argument`
   - 守卫 3：`gpu_input_cache_.has_gpu_buffer()` — 前向 GPU 输入缓存存在（缺失 → unavailable 回退 CPU）→ `unavailable`
   - 守卫 4：尺寸一致性 — `batch * in_features == 输入缓存元素数` 且 `batch * out_features == dy 元素数` → `invalid_argument`
   - 守卫 5：dtype 一致性 — dy 与 `gpu_input_cache_` 存储精度一致（不一致 → unavailable 回退）→ `unavailable`
2. **权重来源**：`ensure_params_on_gpu(LayoutKind::image, grad_output.dtype())` — 复用前向版本缓存，version 未变零重传（对齐 Conv2d H4 模式；优于旧通道「每反向重传 weight」）
3. **三步 dispatch**（核代码与旧通道逐元素同型）：
   - Step 1 `grad_input`：`dY * W` → `[batch, in]`，绑定 `dy/w/dx`
   - Step 2 `grad_weights`：`dY^T * X` → `[out, in]`，绑定 `dy/x/dw`（dW 恒 **fp32**，P2 铁律）
   - Step 3 `grad_bias`：`sum_batch(dY)` → `[out]`，绑定 `dy/db`（db 恒 **fp32**）
4. **pending 写入**：三步全部成功后，`gpu_dw/gpu_db` move 进 `gpu_pending_dw_/gpu_pending_db_`，`has_pending_param_grads_ = true`。失败路径不设 pending。
5. **dX 不下载**：直接返回 GPU 缓冲，带形状 `[batch, in_features]`。

`backward_gpu_tensor` 的 dX 不出 GPU，dW/db 写 `gpu_pending_dw_` / `gpu_pending_db_` scratch，批尾由 `flush_param_grads_to_parameters` 或 `collect_pending_param_grads` + `finish_pending_param_grads` 读回累加，失败或回退前 `clear_pending_param_grads` 丢弃。

### `backward_gpu_impl`（薄包装）

R2 重构：原 213 行双份核代码（:500-712）压缩为约 45 行边界转换薄包装。

```
分配 dy（锚 backward_anchor_dtype）→ 上传 → 调 backward_gpu_tensor → 下载 dX → 返回
```

- 核代码唯一实现于 `backward_gpu_tensor`
- 失败清理：`backward_gpu_tensor` 失败路径不设 pending（无需重复 clear）；dX 下载失败时 `clear_pending_param_grads()` 防调用方回退 CPU 后双重累加

### 与 Conv2d 模板的差异点

| 维度 | Conv2d | Dense |
|------|--------|-------|
| 输入缓存守卫 | 无硬守卫，内部 fallback 上传 `cached_input_` | 硬守卫（缺失 → unavailable），对齐 silu |
| 尺寸守卫 | 形状交叉校验（4D/3D 分支） | 元素数一致性（batch 推导 + 双乘积校验） |
| 权重来源 | `ensure_params_on_gpu` | `ensure_params_on_gpu`（同） |
| dW/db dtype | fp32 | fp32（同） |
| dX 形状 | `[B,IC,H,W]`（与 dy 形状不同） | `[batch, in_features]`（与 dy 形状不同） |
| pick_shader 后端轴 | `ctx.backend()==dx12` 选真 HLSL | 恒 `dx12=false`（GLSL 恒选，DX12 走翻译） |
| 薄包装 x 补传 | 无 | 无（对齐任务 R2 规格；纯 CPU 前向 → 纯 CPU 反向） |

### pending 生命周期

```
backward_gpu_tensor 成功
  └─ gpu_pending_dw_/db_ 就绪, has_pending=true
       │
       ├─ 批尾 Epilogue: flush_param_grads_to_parameters()
       │    └─ download → finish_pending_param_grads(true) → add_grad_inplace → clear
       │
       ├─ N3 全网 multi 下载: collect_pending → (调用方 multi download) → finish_pending(ok)
       │
       ├─ 调用方回退 CPU 前: clear_pending_param_grads()（DAGTrainer :1347/:1450）
       │
       └─ 薄包装 dX 下载失败: clear_pending_param_grads()（防双重累加）
```

## `sync_cpu_backward_cache_from_gpu`

已有实现（:450-474）。Dense 的 CPU 反向依赖 `cached_input_` 计算 dW：

1. `cached_input_` 已有值 → 直接返回 true（from_cpu 免费填充 / 本层 CPU 前向填充）
2. `gpu_input_cache_` 持有 GPU buffer → `share_buffer` + `download_from_gpu` 下载一次
3. 重建 `[batch, in]` 形状的 `cached_input_`，从 host 数据拷贝

无需 silu 的 `build_cpu_backward_cache_()` 步——Dense 的 CPU 反向直接读 `cached_input_`，无派生缓存。

## GPU 权重驻留

`ensure_params_on_gpu(layout, dtype)`：

- 版本号（`weight_.version() ^ bias_.version()*golden`）、尺寸、布局、存储精度均未变 → 零重传
- 变化则重传 weight+bias，记录 `note_weight_reupload`
- 消费方：`forward_gpu_impl`、`warm_prologue_params`（Prologue 预热）、`backward_gpu_tensor`（R2 新增）
- dtype 跟链路精度，fp16 轨缓存 packed half。版本判脏逻辑同 [conv2d_operator.md](conv2d_operator.md) §4.5。外部直接改权重后必须 `invalidate_gpu_param_cache()`。

## API 行为（forward / backward）

### forward

输入 1D `[in]` 或 2D `[batch, in]`，输出 `[batch, out]`。失败分支：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| 未 setup | `invalid_argument` | DenseOperator::forward: 算子未配置 in_features/out_features |
| 布局断言失败 | 透传 `check_layout` 错误 | 消息来自 `check_layout` |
| rank 非 1/2 | `invalid_argument` | DenseOperator::forward: 输入维度须为 1D 或 2D |
| 特征数不匹配 | `invalid_argument` | DenseOperator::forward: 输入特征数不匹配 |

处理流程：

1. 解析 batch 与特征数，1D 视作 batch=1。
2. 输入缓存进 `cached_input_`（1D 先扩展成 `[1, in]`）。
3. 逐输出特征累加 `acc = bias + Σ x[k] * W[j][k]`，写入 `[batch, out]`。

### backward（CPU）

梯度形状须为 `[batch, out_features]`，其中 batch 取自 `cached_input_`。失败分支：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| 梯度形状不匹配 | `invalid_argument` | DenseOperator::backward: 梯度形状不匹配 |

处理流程：

1. 逐样本逐输出特征累加 `db[j] += g`、`dw[j][k] += g * x[k]`、`dx[k] += g * W[j][k]`。
2. `add_grad_inplace` 累积 dw/db 到参数，返回 `[batch, in]` 的 dx。

> ⚠️ 未 forward 先 backward 时 `cached_input_` 为空，batch 推断为 1，梯度形状校验通常直接报“梯度形状不匹配”，错误消息不区分“缺缓存”与“形状错”。

### GPU 快路径典型失败点

`forward_device` 先走 `gpu::GpuOperator::run_gpu_forward`，失败且 `in.has_cpu()` 时经 `diagnostics::note_gpu_fallback` 记账后调 CPU `forward`，无 CPU 输入返回 `internal_error`（"Dense GPU 回退缺少 CPU 输入"）。GPU 核为 [../gpu/shaders/dense_shader.md](../gpu/shaders/dense_shader.md) 的 `k_dense_forward_*`。

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| GPU 上下文不可用 | `unavailable` | GPU 上下文不可用 |
| 权重驻留分配/上传失败 | `internal_error` | `ctx.last_error()` |
| 着色器 / 描述符 / 调度失败 | `internal_error` | 设置 Dense 着色器失败 / 创建 Dense 描述符集失败 / Dense GPU 调度失败: … |
| `backward_gpu_tensor` 守卫 1/3/5（上下文 / 输入缓存 / dtype） | `unavailable` | 按守卫分别带 `Dense backward`/`Dense backward GPU` 前缀（守卫 1 无前缀） |
| `backward_gpu_tensor` 守卫 2/4（dy 缓冲 / 尺寸一致性） | `invalid_argument` | 同上前缀约定 |
| `backward_gpu_tensor` 分配 / 着色器 / 调度失败 | `internal_error` | `ctx.last_error()` 或调度消息 |
| 薄包装上传、分配、下载失败 | `internal_error` | backward GPU 上传失败 / 权重分配失败 / grad_input 分配失败 / 下载 grad_input 失败 等 |

`init_params` 未配置返回 `invalid_argument`（"DenseOperator::init_params: 算子未配置"）。`serialize` 恒 `"{}"`，`deserialize` 恒成功。

## 关键成员

| 成员 | 用途 |
|------|------|
| `weight_` / `bias_` | 可训练参数 |
| `cached_input_` | CPU 反向缓存（from_cpu 免费填充 / from_gpu 清空待 sync） |
| `gpu_weight_cache_` / `gpu_bias_cache_` | GPU 权重驻留缓存 |
| `gpu_params_version_` / `gpu_params_valid_` | 驻留有效性判定 |
| `gpu_pending_dw_` / `gpu_pending_db_` | T-P1B 参数梯度 GPU scratch |
| `has_pending_param_grads_` | pending 标志 |

## 公开接口摘要

```cpp
// 前向
mylib::result<Tensor> forward(const Tensor& input);
// CPU 反向
mylib::result<Tensor> backward(const Tensor& grad_output);
// GPU 设备感知前向
mylib::result<gpu::ComputeOutput> forward_device(const gpu::ComputeInput& in);
// GPU 常驻反向（dX 不出 GPU；R2）
mylib::result<gpu::GpuTensor> backward_gpu_tensor(const gpu::GpuTensor& grad_output);
// 批前预热 / 批尾 flush / N3 collect+finish / 丢弃 pending
void warm_prologue_params(LayoutKind layout);
void flush_param_grads_to_parameters();
void collect_pending_param_grads(std::vector<gpu::GpuTensor*>& out);
void finish_pending_param_grads(bool ok);
void clear_pending_param_grads();
// CPU 反向缓存按需取回
bool sync_cpu_backward_cache_from_gpu();
// 置脏 GPU 权重缓存
void invalidate_gpu_param_cache();
```

## 行为详解

### 5.1 错误码对照表

| 失败点 | 返回错误码 |
|---|---|
| setup / forward / backward 形状校验、init_params 未配置 | `invalid_argument` |
| GPU 上下文不可用 | `unavailable`（backward_gpu_tensor 守卫 1） |
| backward_gpu_tensor 守卫 2（dy 无效缓冲）/ 守卫 4（尺寸不一致） | `invalid_argument` |
| backward_gpu_tensor 守卫 3（缺 GPU 输入缓存）/ 守卫 5（dtype 不一致） | `unavailable` |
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

dw/db 纯累积，不除 batch。多次 backward 之间不 `zero_grad` 会叠梯度。dx 逐样本累加 `g * W` 行贡献，形状 `[batch, in]`。GPU 常驻路径下 dW/db 恒 fp32，批尾 flush 时经 `add_grad_inplace` 落到参数。

### 5.4 并发与内存

结构参数与缓存都是实例成员，单实例不支持并发 forward/backward 交错。GPU 驻留含 `gpu_weight_cache_`、`gpu_bias_cache_` 与两个 pending 梯度 scratch。

## 完整示例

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
        case mylib::error_code::unavailable:
            // GPU 路径：上下文不可用 / 缺 GPU 输入缓存 / dtype 不一致 → 训练器回退 CPU
            break;
        default:
            // internal_error：GPU 分配、着色器、调度失败
            break;
    }
}
```

GPU 常驻反向（`backward_gpu_tensor`）失败分支与上述对应：

| 守卫 / 阶段 | 错误码 | 训练器典型处理 |
|---|---|---|
| 守卫 1 上下文不可用 | `unavailable`（无消息前缀） | 整层回退 CPU 反向 |
| 守卫 2 dy 无有效 GPU 缓冲 | `invalid_argument` | 回退 CPU（薄包装路径保证 dy 已上传） |
| 守卫 3 缺 `gpu_input_cache_` | `unavailable` | 回退 CPU（纯 CPU 前向后的预期路径） |
| 守卫 4 尺寸不一致 | `invalid_argument` | 回退 CPU；若持续出现属上游形状 bug |
| 守卫 5 dtype 不一致 | `unavailable` | 回退 CPU |
| 分配 / 着色器 / 调度 | `internal_error` | 回退 CPU 并告警（属环境/驱动故障） |

## 常见问题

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
