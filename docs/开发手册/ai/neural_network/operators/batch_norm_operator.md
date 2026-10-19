# batch_norm_operator

> 模块文件：include/AI/neural_network/operators/batch_norm_operator.h（声明）+ src/AI/neural_network/operators/batch_norm_operator.cpp（实现）
> 职责：批归一化算子，按通道做归一化与仿射变换，训练态用 batch 统计并更新 running 统计，推理态用 running 统计，带 GPU 快路径。
> 交叉链接：[../README.md](../README.md)、[../core/operator.md](../core/operator.md)、[../basic/parameter.md](../basic/parameter.md)、[../gpu/gpu_operator.md](../gpu/gpu_operator.md)、[../gpu/shaders/batch_norm_shader.md](../gpu/shaders/batch_norm_shader.md)、[../registry/operator_registry.md](../registry/operator_registry.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

BatchNormOperator 沿通道维（dim 1）归一化，输入输出接受 `[N, C, ...]`，训练与推理由 `set_training` 切换。它是 T-P1/T-P2 系列 GPU 优化的承载算子，参数梯度支持批尾统一回读。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 归一化数学与反向 | 本模块 | CPU 循环与 GPU 着色器两条实现 |
| gamma/beta 参数容器 | [../basic/parameter.md](../basic/parameter.md) | `add_grad_inplace` 纯累积 |
| BN 着色器核 | [../gpu/shaders/batch_norm_shader.md](../gpu/shaders/batch_norm_shader.md) | `k_bn_stats_forward` / `k_bn_output` / `k_bn_backward` / `k_bn_inference_forward` |
| GPU 前向分发与回退 | [../gpu/gpu_operator.md](../gpu/gpu_operator.md) | `run_gpu_forward`，失败时本算子内回退 CPU |

设计要点：

1. 可训练参数只有 gamma 与 beta，`running_mean_` / `running_var_` 是推理统计存储，不进 `parameters()`。
2. 训练态 batch 方差为有偏估计（除以 `N*H*W`），running 统计按 `momentum_ = 0.1` 滑动平均：**CPU 路径在 `forward` 内即时更新；GPU 路径经 pending→grad epilogue（collect→multi 下载→finish）延迟更新**（批内零 GPU→CPU 同步，2026-10-18 修复前 GPU 训练从不更新——running 恒 0/1 是导出推理「全 100% 废框」病根之一，细节见 §5.6）。
3. 参数梯度纯累积，不除 batch 数。
4. 训练态 GPU 前向不填充 CPU 反向缓存，回退 CPU 反向时才惰性取回一次，细节见 §5.4。
5. 全程 `mylib::result`，不抛异常。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/operators/batch_norm_operator.h"
```

头文件内部引入树：

```text
batch_norm_operator.h
├── #include "AI/neural_network/core/operator.h"      → OperatorBase / OperatorConfig
├── #include "AI/neural_network/core/tensor.h"        → Tensor
├── #include "AI/neural_network/basic/parameter.h"    → Parameter
├── #include "AI/neural_network/gpu/gpu_operator.h"   → gpu::GpuOperator / GpuTensor / ComputeInput / ComputeOutput
├── #include <vector>
└── #include <random>
```

实现文件追加引入：

```text
batch_norm_operator.cpp
├── #include "AI/neural_network/operators/batch_norm_operator.h"
├── #include "AI/neural_network/registry/operator_registry.h"
├── #include "AI/neural_network/compute/compute_context.h"
├── #include "AI/neural_network/gpu/shaders/batch_norm_shader.h"
├── #include "AI/neural_network/gpu/shaders/fp16_select.h"
├── #include "AI/neural_network/compute/gpu_path_telemetry.h"
└── #include <cmath> <any> <random> <cstring> <string>
```

链接目标为静态库 `mylib_ai_neural_network`。GPU 路径依赖 RHI 后端（DX12 或 GL），CPU 路径无平台分支。

## 3. 类型定义

本模块不定义独立类型，公开类型只有 `BatchNormOperator`。`setup` 配置键：

| 键 | 期望类型 | 缺省 | 说明 |
|---|---|---|---|
| `num_features` | `size_t` / `double` / `float` | 0 | 通道数 C |
| `channels` / `out_channels` / `features` | 同上 | 0 | `num_features` 缺失时依次尝试的别名 |
| `eps` | `float` / `double` / `int` | 1e-5 | 数值稳定项，负值报错 |

`momentum` 不是配置项，恒为 0.1f，可用 `momentum()` 读取。`eps()` 返回当前稳定项。

运行统计与参数的默认状态：

| 存储 | 形状 | 初始值 | 是否可训练 |
|---|---|---|---|
| `gamma_` | `[C]` | 全 1 | 是 |
| `beta_` | `[C]` | 全 0 | 是 |
| `running_mean_` | `[C]` | 全 0 | 否 |
| `running_var_` | `[C]` | 全 1 | 否 |

## 4. API 参考

### 4.1 构造与 setup

```cpp
BatchNormOperator();
explicit BatchNormOperator(size_t num_features);
mylib::result<void> setup(const OperatorConfig& config);
```

带参构造直接调用 `allocate_params`，`setup` 按 §3 顺序解析通道数。失败分支：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| 四个通道键都缺失或为 0 | `invalid_argument` | BatchNormOperator::setup: 缺少有效的特征数 |
| `eps < 0` | `invalid_argument` | BatchNormOperator::setup: eps 必须为非负数 |

> ⚠️ `setup` 每次调用都重新分配 gamma/beta 并把 running 统计重置为 identity（mean=0, var=1），重复调用会丢掉已训练状态。

### 4.2 forward

```cpp
mylib::result<Tensor> forward(const Tensor& input) override;
```

输入至少 2D `[N, C, ...]`，3D `[C, H, W]` 视作 N=1。失败分支：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| 未 setup | `invalid_argument` | BatchNormOperator::forward: 算子未配置特征数 |
| 布局断言失败 | 透传 `check_layout` 错误 | 消息来自 `check_layout` |
| 输入不足 2D | `invalid_argument` | BatchNormOperator::forward: 输入须至少 2D [N,C,...] |
| 通道数不匹配 | `invalid_argument` | BatchNormOperator::forward: 通道数不匹配 (C=…, num_features=…, ndim=…) |

处理流程（与实现一致）：

1. 内部统一为 4D `[N, C, H, W]`，3D 输入在返回时 squeeze 回 3D。
2. 训练态逐通道算 batch 均值与有偏方差；推理态取 `running_mean_` / `running_var_`。
3. 归一化 `xhat = (x - mean) / sqrt(var + eps)`，输出 `y = gamma * xhat + beta`，同时缓存 `cached_xhat_` 与 `cached_inv_std_`。
4. 训练态滑动更新 running 统计：`running = 0.9 * running + 0.1 * batch`。**CPU 路径在本函数内即时完成；GPU 路径只置 `pending_running_stats_`，实际读回与 EMA 在每步 grad epilogue（collect→multi 下载→finish）执行**（非批录制场景立即 flush；批内禁止热路径同步，见 §5.6）。
5. 返回与输入同 rank 的输出。

### 4.3 backward

```cpp
mylib::result<Tensor> backward(const Tensor& grad_output) override;
```

梯度形状须与前向输出一致（3D 梯度可匹配 4D 缓存，走 unsqueeze 兼容）。失败分支：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| 梯度形状不匹配（非 3D↔4D 情形） | `invalid_argument` | BatchNormOperator::backward: 梯度形状不匹配 |

处理流程（与实现一致）：

1. `cached_xhat_` 为空时先 `ensure_cpu_backward_cache_from_gpu_stats()` 惰性取回 GPU 驻留统计。
2. 逐元素累加 `dbeta = Σg`、`dgamma = Σ(g·xhat)`。
3. 逐通道求 `dx = gamma * inv_std * (g - mean(g) - xhat * mean(g·xhat))`，其中两个 mean 都除以 `N*H*W`。
4. `add_grad_inplace` 累积 dgamma/dbeta 到参数，返回 `dx`。

> ⚠️ dgamma/dbeta 是纯累积，不除 batch 数。梯度清零与归一化属于训练器职责。

### 4.4 参数、序列化与模式

```cpp
const std::vector<Parameter*>& parameters() override;   // gamma、beta
std::string type() const override;                       // "batch_norm"
mylib::result<void> init_params(std::mt19937& rng) override;
mylib::result<std::string> serialize() const override;
mylib::result<void> deserialize(const std::string& data) override;
void set_training(bool training) override;
bool training() const;
```

`init_params` 未配置返回 `invalid_argument`（"BatchNormOperator::init_params: 算子未配置"），成功时 gamma=1、beta=0，忽略入参 rng。`serialize` 恒返回 `"{}"`，`deserialize` 恒成功且不解析入参。

### 4.5 running 统计接口

```cpp
const core::aligned_vector<float>& running_mean() const;
const core::aligned_vector<float>& running_var() const;
mylib::result<void> set_running(const core::aligned_vector<float>& mean,
                                const core::aligned_vector<float>& var);
float eps() const;
float momentum() const;
```

`set_running` 在任一长度不等于特征数时返回 `invalid_argument`（"BatchNormOperator::set_running: 统计长度与特征数不一致"），成功时整体覆盖。典型用法是训练链结束后拷贝 running 统计到推理链。

### 4.6 GPU 快路径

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
```

`forward_device` 先走 `gpu::GpuOperator::run_gpu_forward`，成功返回 GPU 结果；失败且 `in.has_cpu()` 时经 `diagnostics::note_gpu_fallback` 记账后调用 CPU `forward`，返回 CPU 结果；失败且无 CPU 输入返回 `internal_error`（"BN GPU 回退缺少 CPU 输入"）。

`forward_gpu_impl` 训练态跑 `k_bn_stats_forward` → `k_bn_output`，推理态直接 `k_bn_inference_forward`，着色器契约见 [../gpu/shaders/batch_norm_shader.md](../gpu/shaders/batch_norm_shader.md)。GPU 上下文不可用返回 `unavailable`（"GPU 上下文不可用"），缓冲分配或调度失败返回 `internal_error`。

`backward_gpu_tensor` 的 dX 不出 GPU，dgamma/dbeta 写入 `gpu_pending_dgamma_` / `gpu_pending_dbeta_` scratch。四个批尾接口的语义：

| 接口 | 行为 |
|---|---|
| `flush_param_grads_to_parameters` | 无 pending 直接返回；下载失败打警告并 `clear_pending_param_grads` 丢弃 |
| `collect_pending_param_grads` | 把两个 scratch 指针追加到 out，供全网一次 multi 下载 |
| `finish_pending_param_grads(ok)` | `ok=true` 且主机数据非空时 `add_grad_inplace` 累加后清 pending；`ok=false` 只清 pending |
| `clear_pending_param_grads` | 丢弃未 readback 的 pending，GPU 回退 CPU 前必调，防双重累加 |

`warm_prologue_params` 在批前调用 `ensure_params_on_gpu` 预热 gamma/beta 驻留。驻留按 `gamma_.version() ^ (beta_.version() * K)` 混合版本号判定，版本、尺寸、布局都没变时零重传，optimizer step 后版本变化才真传一次。gamma/beta 恒以 fp32 上传。

## 5. 行为详解

### 5.1 错误码对照表

| 失败点 | 返回错误码 | 说明 |
|---|---|---|
| setup 缺通道数 / eps 为负 | `invalid_argument` | 结构校验 |
| forward 未配置 / 布局错 / 形状错 | `invalid_argument` | 输入校验 |
| backward 形状不匹配 | `invalid_argument` | 3D↔4D 情形放行 |
| set_running 长度不匹配 | `invalid_argument` | 长度校验 |
| GPU 上下文不可用 | `unavailable` | forward_gpu_impl / backward_gpu_tensor / backward_gpu_impl |
| GPU 缓冲分配、上传、下载、着色器、调度失败 | `internal_error` | 消息含 `ctx.last_error()` 或调度器错误 |
| GPU 回退缺 CPU 输入 | `internal_error` | "BN GPU 回退缺少 CPU 输入" |
| GPU 反向前向统计缺失 | `unavailable` | 含 "缺少 GPU 前向 batch 统计，回退 CPU" |
| serialize / deserialize | 无失败路径 | 恒成功 |

### 5.2 归一化口径

| 项 | 训练态 | 推理态 |
|---|---|---|
| 均值/方差来源 | 当前 batch，有偏方差 | `running_mean_` / `running_var_` |
| running 更新 | 滑动平均 momentum=0.1（CPU 即时；GPU 经 epilogue 延迟，见 §5.6） | 不更新 |
| 缓存填充 | `cached_xhat_` + `cached_inv_std_` | 同样填充 |

`eps=0` 时恒等 BN（gamma=1, beta=0, mean=0, var=1）位级精确，转置对拍场景依赖这一点。

### 5.3 形状与布局

| 输入 | 内部处理 | 输出 |
|---|---|---|
| `[N, C, H, W]` | 直接 | `[N, C, H, W]` |
| `[C, H, W]` | unsqueeze 成 `[1, C, H, W]` | squeeze 回 `[C, H, W]` |
| rank < 2 | 报 `invalid_argument` | 无 |

forward 先过 `check_layout(input)` 运行期布局断言，失败透传其错误码与消息。

### 5.4 CPU 反向缓存的惰性取回

训练态 GPU 前向不写 `cached_xhat_` / `cached_inv_std_` / `cached_batch_mean_` / `cached_batch_var_`，原因见头文件 ⚠️ 契约注释：批量录制时预填充会迫使 GPU→CPU 同步，且跨 batch 复用会算出陈旧梯度。取回时机只有一次：

| 路径 | 触发点 | 结果 |
|---|---|---|
| `ensure_cpu_backward_cache_from_gpu_stats` | `backward` 发现缓存空 / `sync_cpu_backward_cache_from_gpu` 优先调用 | 从 `gpu_stats_mean_` / `gpu_stats_var_` / `gpu_xhat_` 下载并重建 |
| `sync_cpu_backward_cache_from_gpu` 安全回退 | 驻留统计取回失败 | 从 `gpu_input_cache_` 下载原始输入重建 |
| 两者都失败 | 无 GPU 输入缓存或未配置 | 返回 false，CPU 反向只能依赖 CPU 前向缓存 |

### 5.5 并发与内存

`training_`、running 统计、反向缓存、GPU 驻留缓冲都是实例成员，单实例不支持并发 forward/backward 交错。GPU 驻留缓冲含 `gpu_stats_mean_`、`gpu_stats_var_`、`gpu_xhat_`、`gpu_gamma_cache_`、`gpu_beta_cache_` 与两个 pending 梯度 scratch，生命周期随算子。

### 5.6 GPU 训练 running EMA 的延迟更新（2026-10-18）

修复前 GPU 训练分支只算 batch 统计驻留给反向，**从不写回 `running_mean_` / `running_var_`**——GPU 训练的模型 running 恒为构造初值 0/1，eval/导出即「全 100% 废框」。现行机制：

1. **置位**：GPU 训练分支成功末尾置 `pending_running_stats_`（并强制 `running_stats_host_ready_=false` 防粘滞）；eval 分支与失败路径不置。
2. **挂起/立即二分**：批录制中（`is_batching()`）只置位——批内禁止热路径 GPU→CPU 同步；非批录制（单算子直调/测试）立即 `flush_pending_running_stats()` 读回并 EMA。
3. **收尾**：搭既有梯度读回通道——`collect_pending_param_grads` 把 `gpu_stats_mean_/var_`（2×C fp32）与参数梯度一并入列 → `download_from_gpu_multi_ptrs` 同点合并下载 → `finish_pending_param_grads(ok)` 在 ok 且尺寸匹配时 `apply_running_ema()`（与 CPU :220-224 逐位同式 `(1-m)·r + m·batch`，恰一次）；失败丢弃本步统计（与梯度丢弃同型）。
4. **契约（P2-2 挂账）**：`ready` 只表示已入列，依赖调用方真正执行 collect→下载→finish 顺序；`clear_pending_param_grads` 特意**不清**统计 pending（反向起始的防御清理不得误杀本步前向已挂起的统计）。
5. 复合算子（ConvBnSiLU/C2f/SPPF/DetectHead）的 collect/finish/flush 经 `sub_operators()` 递归转发，修复自动全覆盖。
6. 已知暖机：小数据集下 running 以 momentum=0.1 洗掉 0/1 初值需数十轮，早期 eval 数字可能偏怪——BN 标准语义、随训练收敛。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 训练与推理切换

```cpp
#include "AI/neural_network/operators/batch_norm_operator.h"

using AI::neural_network::core::Tensor;

int main() {
    AI::neural_network::operators::BatchNormOperator bn;

    // ① 配置通道数 C=3，eps=1e-5
    AI::neural_network::core::OperatorConfig cfg;
    cfg.params["num_features"] = static_cast<size_t>(3);
    auto sr = bn.setup(cfg);
    if (!sr.success) return 1;

    std::mt19937 rng(0);
    if (!bn.init_params(rng).success) return 1;

    // ② 训练态前向：用 batch 统计并更新 running
    Tensor x({2, 3, 4, 4});
    std::fill(x.values().begin(), x.values().end(), 0.5f);
    bn.set_training(true);
    auto tr = bn.forward(x);

    // ③ 推理态前向：用 running 统计
    bn.set_training(false);
    auto ir = bn.forward(x);
    return (tr.success && ir.success) ? 0 : 1;
}
```

### 6.2 拷贝 running 统计到推理链

```cpp
auto mr = infer_bn.set_running(train_bn.running_mean(), train_bn.running_var());
if (!mr.success) {
    // mr.error == mylib::error_code::invalid_argument
    // 长度与 infer_bn 的特征数不一致
}
```

### 6.3 错误处理范式

```cpp
auto fr = bn.forward(x);
if (!fr.success) {
    switch (fr.error) {
        case mylib::error_code::invalid_argument:
            // 检查 rank、通道数与是否 setup
            break;
        case mylib::error_code::unavailable:
            // GPU 上下文不可用
            break;
        default:
            break;
    }
}
```

## 7. 常见问题

**setup 报“缺少有效的特征数”？**

`num_features` 及三个别名 `channels` / `out_channels` / `features` 都没传有效值。至少传一个正整数。

**momentum 能配置吗？**

不能。`momentum_` 固定 0.1f，`setup` 只解析 `num_features` 系列键与 `eps`。需要不同动量得改源码。

**为什么训练态 batch 方差是有偏的？**

实现把平方偏差和除以 `N*H*W`，不减 1。对拍 CPU 与 GPU 数值时按有偏口径核对。

**GPU 前向失败会丢结果吗？**

不会。`forward_device` 在 GPU 失败后只要 `in` 携带 CPU 数据就走 CPU forward，并经 `diagnostics::note_gpu_fallback` 记账。只有无 CPU 输入时才报 `internal_error`。

**GPU 训练时 CPU backward 拿到的是陈旧缓存吗？**

不会。训练态 GPU 前向不填 CPU 反向缓存，`backward` 入口惰性从 GPU 驻留统计重建一次，只对本轮输入成立。修复背景见头文件 ⚠️ 契约注释与 §5.4。

**参数梯度会重复累加吗？**

不会。dX 下载失败或回退 CPU 前都会 `clear_pending_param_grads` 丢弃 GPU scratch，`flush` / `finish` 成功累加后也立即清空 pending。

**serialize 能保存 running 统计吗？**

算子自身的 `serialize` 不能（恒返回 `"{}"`）。持久化走 `CheckpointIO::save_onnx`：以 `op_{i}_bn_{k}_running_mean/_var` initializer 写出（i=顶层算子索引、k=算子树内 BN 的 `collect_bn_in_tree` DFS 序），`load_onnx_into` 回填 `set_running`；旧名 `op_{i}_running_*` 只读兼容（细节见 [../versioning/checkpoint_io.md](../versioning/checkpoint_io.md)）。单测/链内搬运仍可用 `set_running` / `running_mean` / `running_var` 显式拷贝。
