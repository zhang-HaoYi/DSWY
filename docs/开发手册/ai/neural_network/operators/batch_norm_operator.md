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
- [8. 批维栈化下的口径](#8-批维栈化下的口径)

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
3. 归一化 `xhat = (x - mean) / sqrt(var + eps)`，输出 `y = gamma * xhat + beta`，同时缓存 `cached_xhat_` 与 `cached_inv_std_`。推理态的归一化+仿射循环自 **T6（2026-11-22）** 起为「通道→样本→空间」连续遍历（每元素算式与顺序逐字不变），病根/改法/位级证据见 **§5.7**。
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
2. **单趟**遍历累加 `dbeta = Σg`、`dgamma = Σ(g·xhat)`（每元素只碰一次、无过滤、无整数除余；T7 起，
   改前这一段本来就是单趟 O(E)，只是每元素带 `(idx/spatial)%C` 两次整数除/取模；真正的
   「外层按通道 × 内层整张量重扫」的 O(C·E) 只在 dx 段，见 §5.8）。
3. 逐通道、逐样本→空间连续块求 `dx = gamma * inv_std * (g - mean(g) - xhat * mean(g·xhat))`，其中两个 mean 都除以 `N*H*W`（同样是单趟、每元素只写一次）。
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

### 5.7 推理归一化循环重写（T6，2026-11-22）

**病根**（只影响**推理**路径的归一化+仿射循环，`training_ == false` 分支）：原实现按通道遍历，但内层是**整块全元素扫描 + 过滤**——

```text
for c in [0, C):                       // 每通道扫一遍整块
    for idx in [0, N*C*H*W):
        if ((idx / spatial) % C != c) continue;   // 每个元素两次整数除/取模
        ... xhat = (x - mc) * inv_std; y = gc * xhat + bc; ...
```

⇒ 走满 **O(N·C²·H·W)** 次判断、每元素两次整数除/取模；office@640 上 BN 单次前向 **49.215 ms**、占 c2f 墙钟 **91.77%**，是当时整帧最大热点。

**改法（每元素算式与顺序逐字不变）**：

- 遍历顺序改为「**通道 → 样本 → 空间**」连续遍历（`base = (n*C + c) * spatial`，`idx = base .. base+spatial`），**无过滤、无除法/取模**，每元素只碰一次；
- 每个元素的算术与原来**逐字相同**：仍是 `xhat = (x − mean_c) * inv_std_c` → `y = gamma_c * xhat + beta_c`（**刻意不预计算 `scale/shift`**，否则会改变舍入点、破位级）；
- **训练态归约未动**：`batch_mean` / `batch_var` 两趟归约、running EMA 路径、GPU 路径全部零改动。

**FMA 收缩防护（关键约束，改这段前必读）**：新循环与旧循环的元素算式逐字相同，但编译器仍可能在收缩开启时把 `xhat` 的乘加并成 FMA。为使**推理输出逐位不变**，循环体被隔离为**文件级 `static` 函数** `bn_normalize_affine_loop(...)`，并在其定义前后用 `#pragma float_control(push)` / `(precise, on)` / `(pop)` 包住——只关这一段，训练态归约的编译模式保持原样，构建无 C4177。

> ⚠ **`float_control(precise, on)` 在 MSVC 上只接受文件作用域**：写在函数体内或命名空间内都报 **C4177 并被忽略**（本项目已实测）。因此：**若将来有人把这个 `static` 函数内联回成员函数，防护会静默失效**，只剩一条 C4177 告警 ⇒ 改这一段时必须检查构建告警、不要"顺手内联"。

**性能（office@640、`MYLIB_C2F_PROFILE=1`、3 帧；`old/t6_bn_logs/REPORT.md` §3）**：

| 项 | 改前 | 改后 |
|---|---|---|
| BN 每帧（c2f 内 8 次） | **1771.729 ms** | **17.746 ms**（−99.0%，≈100×） |
| BN 单次 | 49.215 ms | **0.493 ms** |
| BN 占 c2f 墙钟 | **91.77%** | **13.01%** |
| BN 有效带宽（3 遍×4 B） | 0.054 GB/s | **2.5966 GB/s**（≈48×） |
| c2f 每帧 | 1930.6 ms | **136.368 ms** |
| office@640 单帧帧时（bench latency 5 帧，V3-manual） | 2309.5 ms（T5 历史基线，BN 修复前）/ 2499.887 ms（改前同参含探针开销） | **276.224 / 274.262 ms**（BN 修复后）→ **中位 202.8 ms**（185.0–238.4，`AB2` §2，`inline_intraop=true` 臂）；融合 arm 的 CPU 比值中位 ≈ **1.03**（`old/t6_fusion_arm/REPORT.md` §4）⇒ **融合对 CPU 无已确认收益**，只登记量级 |

**位级证据（2115 条哈希、0 差异）**：**env 门控的常驻哈希探针**（`MYLIB_BN_HASH=1`，缺省零开销）对**每次 CPU 前向的输出缓冲**打印 FNV-1a64（`[bn-hash] in=[N,C,H,W] h=…`），未设 env 时静态 false ⇒ 零输出、零额外遍历（实测未设时行数 **0**）。

- 640 与 160 两档各 **2115 条 `[bn-hash]` 行**，改前 vs 改后 **排序多重集逐行 0 差异**；
- 为什么用多重集：**行序本身不确定**——同一改后二进制连跑两次逐行差 **307/2115**（多线程交错决定顺序），故「逐行位置比对」不可行；任何单个元素的位变化都会改变该行哈希 ⇒ 多重集不等。
- **强度与遗留**：强度依赖「每个前向输出都进哈希 + 2115 行覆盖 V1/V2/V3 全臂 + FNV 无碰撞」；**训练态未做位级基线**（本轮只证推理路径，训练归约代码与编译作用域均未变）。`plan_hash` 两档逐字不变（`5952f002b21f1ab6` / `bb0067336ec62d80`）——**T9（融合缺省开）后仍逐字不变**：bench 侧 `opts.enable_fusion = fusion_arm` 是显式赋值、且该两档的注册表不含融合规则，缺省翻转对它们零影响（T9 实跑复核）。

**残余风险**：①FMA 防护依赖文件作用域（见上）；②哈希证明是多重集口径，不是逐行；③训练态位级未验；④c2f 探针自身带 `steady_clock` 观测开销（改前/改后同口径，可比）。

### 5.8 反向单趟重写（T7，2026-12-13）

**病根**（只影响 CPU `backward`，且**只有 dx 段**是 C×E）：改前两段形态不同 ——

- 统计段（累加 `dbeta`/`dgamma`）改前**已是单趟 O(E)**：`for idx in [0, N*C*H*W)` 一次走完，
  只是每元素多做两次整数除/取模 `(idx / spatial) % C` 来决定通道；
- dx 段是「外层按通道 × 内层整张量重扫 + 同款过滤」的 **O(C·E)**，C 遍访存与 C 倍整数除余，
  这才是成本由 C·E 而非 E 决定的来源：

```text
for c in [0, C):                                   // C 遍整张量（仅 dx 段如此）
    for idx in [0, N*C*H*W):
        if ((idx / spatial) % C != c) continue;    // 每元素两次整数除/取模
        ...
```

⇒ 访存与判断量是 **O(C·E)**（E = N·C·H·W）：E 固定时随 C 线性放大，且每元素两次整数除余。

**为什么它是训练第一热点**：真网口径（weeds-and-crop-detection-v20v1iyolov8、train 前 128 张、640、batch 4、yolov8n）下独立 BN 节点反向只有 49.98 s（896 行），但 c2f 内部每节点还挂 4–6 个 BN、sppf 有 2 个；按 7 个独立 BN 节点反解出的成本模型（k = 0.673 ns/(C·E) 迭代，0.650–0.731，相对极差 12%）外推内部项 ⇒ **BN 反向合计约 251 s，占 epoch 约 59%**。同一模型的独立判据：5 个 C·E 完全相同而 E 差 4 倍的节点实测耗时相同（68.16–76.70 ms）⇒ 成本由 C·E 而非 E 决定。

**改法（数学与逐元素算式一字未改，只改循环结构）**：

- 统计段：外层「样本 → 通道 → 空间」连续走位（`base = (n * C + c) * spatial`），每元素只碰一次，无过滤、无整数除余；
- 逐元素段：通道外层、样本→空间内层连续块写 dx，同样无整除；
- **位级不变量**：`dbeta`/`dgamma` 是唯一带累加的路径。改前固定通道 c 的元素按全局 idx 递增顺序到达；改后同一通道仍按全局 idx 递增顺序到达（样本外层、通道次层、空间内层是 idx 的分段连续推进），且每元素仍直接累加到该通道的累加链上（局部量承接上一段的值，x64 上 fp32 无扩展精度 ⇒ 等价于逐步写回累加器）⇒ **每个通道内部的浮点求和顺序逐次相同 ⇒ dbeta/dgamma 逐位不变**。`dx` 每元素只写一次、无归约 ⇒ 遍历序不影响结果。
- **边界假设**：张量为连续布局 ⇒ `g_4d.size() == N * C * spatial`（2D 时 spatial 取 1、3D 已 unsqueeze 成 4D）⇒「每样本 C 段 × 每段 spatial 元素」恰好整轮覆盖，末尾不存在不整除余段。
- **未动**：不新增 `float_control` 段（不借机改 FMA 收缩模式）、GPU 反向、训练态前向的均值/方差归约、running EMA。

**性能（真网 profile，改前= T6 质量轮 CSV、改后= T7 CSV，同一聚合脚本 `build/t7_bn/aggregate_profile.py` 同口径）**：

| 项 | 改前 | 改后 | 变化 |
|---|---:|---:|---:|
| 阶段 backward 合计 | 365603.226 ms（占五阶段 **86.21%**） | 98005.480 ms（**64.37%**） | −73.19% |
| backward batch_norm（896 行独立节点） | 49980.089 ms，均 55.781 ms | 1365.288 ms，均 1.524 ms | **−97.27%** |
| backward c2f（1024 行，含内部 BN） | 230199.789 ms | 41259.595 ms | −82.08% |
| backward sppf（128 行，含 2 个内部 BN） | 12306.463 ms | 1079.712 ms | −91.23% |
| batch_norm 算子键合计 | 53573.993 ms | 4924.204 ms | −90.81% |
| epoch（同协议） | 424.265 s | 152.411 s | −64.08% |
| train_loss | 36.2248 | 36.2248 | 打印 6 位一致（见下方证据强度） |

**归因复算**：独立 BN 节点 −48.62 s + c2f 内部 −188.94 s + sppf 内部 −11.23 s = **约 248.7 s**，与此前模型外推的 251 s 差 1%（c2f 单项 188.94 vs 预测 189.7；sppf 11.23 vs 11.3）⇒ 加性检验闭合。

**位级证据（推导级 + 6 位一致，不是逐字节哈希）**：真网 train_loss 打印 6 位与改前一致（36.2248）；v3 CPU 三次读数 loss 三次恒 36.2248；v1 CPU（共享算子受益方）loss 恒 36.0795（与改前同值）。这两条只证明「6 位有效数字内没变」，强度到不了逐位：loss 打印默认 6 位有效数字，且合成小网指纹不含 BN。逐位结论来自**求和序推导**——改前统计段是全局 idx 递增的单趟累加，改后同一通道仍按全局 idx 递增到达（样本外层、通道次层、空间内层是 idx 的分段连续推进），累加顺序逐次相同 ⇒ dbeta/dgamma 的浮点归约顺序不变；dx 每元素只写一次、无归约 ⇒ 遍历序无关。严格的逐字节证据仍缺（BN 反向没有独立的哈希探针），本项按「推导级 + 6 位一致」登记。镜像开/关两 exe 指纹仍为 13099571715898345582（= 改前基线；该小网不含 BN，属链接级证据）。

**取证命令**（T6 口径，关闭构型）：

    build\tests\Release\neural_network\bench_train_baseline.exe v3cpu 3
    build\tests\Release\neural_network\bench_train_baseline.exe v1cpu 1
    build\tests\Release\neural_network\test_v3_train_profile.exe --real-dataset build\t7_bn\realnet
    python build\t7_bn\aggregate_profile.py build/t7_bn/realnet build/t7_bn/realnet_run.log

**同 idiom 的其余位置（本模块内，本轮未动）**：

| 位置 | 形态 | 是否 CPU 热路径 | 处置 |
|---|---|---|---|
| `forward` 训练态均值/方差两趟（约 :258-267） | O(E) 带 `(idx/spatial)%C`（**不是** C× 冗余，只需 2 遍） | 是，但 BN 前向节点仅 3558.917 ms（全部节点 2.47%） | 后续候选，收益小 |
| `sync_cpu_backward_cache_from_gpu` 末尾重建 `cached_xhat_`（约 :1318-1347） | 同款 O(C·E) 过滤（第三处） | **否**：唯一调用点是 `dag_trainer.cpp:1901-1908` 的 `use_gpu && supports_gpu()` 真回退分支（GPU 多输出反向未完成时），CPU 训练不进入；v3 训练执行体不调它 | 登记 T8（GPU 回退路径同款清理） |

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

---

## 8. 批维栈化下的口径（A1，2026-12-13）

v3 训练在 A1 之后改成批维栈化前向（一次 `[N,C,H,W]`）。本算子的口径如下，**没有任何代码改动**：

**统计口径仍然是「每次前向的批维统计」。** 算子的 `forward` 对输入的 dim0 做跨样本归约
（`per_chan = N * spatial`），这是 v1 训练与推理共用的既有语义，A1 没有改它、也不该改它
（v1 冻结面 C1）。

**v3 训练要求 BN 逐样本统计，靠调用侧达成，不靠算子模式分支。** 批维栈化的执行体
（`v3::run::TrainSession`）把 `batch_norm` 排除在「原生批执行支持集」之外，改走通用切片回退：
把 `[N,C,H,W]` 按 dim0 切成 N 份 `[1,C,H,W]`、逐份调用本算子、再把 N 份输出栈回。
于是每次前向看到的 N 恒为 1，统计天然逐样本，`running_update_count_` 的增量与逐样本前向
完全一致。证据以 `test_v3_trainer` 的 F4 用例直接断言为准（`bn_updates == 4` 在 4 样本 /
batch 4 一批与 4 样本 / batch 1 四批两档都成立，详见 [v3/train.md](../v3/train.md) §13.14.6）。
`MYLIB_BN_HASH=1` 探针在 `test_v3_train_batch` 上打印的 46 条 `[bn-hash]` 行全部来自两个
算子级矩阵用例 `forward_matrix_by_op_key_and_n`（23 条）与 `backward_matrix_by_op_key_and_n`
（23 条），`trainer_batch_equals_per_sample` 贡献 0 条；它们不是「同一小网同一次 8 样本训练」
的产物，不能当作 trainer 真实训练口径的证据。

**为什么不给本算子加「按样本统计」模式分支。** 三条理由：

1. 通用回退已达成完全相同的语义（逐样本统计 + 每次前向恰一次 EMA），无需第二条数值路径。
2. 本算子是 v1 训练与 v1/v2/v3 推理共用算子，任何新分支都要在 v1 的整批语义上重新取证，
   对数值零收益却增加冻结面风险。
3. 这是用户 2026-12-13 的明确裁决。

**数值证据（若强行让本算子原生批执行会错多少）。** `test_v3_train_batch` 的参数化矩阵
（N=n 一次调用 vs N=1 连续 n 次调用，逐元素 memcmp 不同的个数）：

| n | 2 | 3 | 4 | 8 |
|---|---|---|---|---|
| 输出 bitdiff | 512 | 768 | 1024 | 2048 |
| max_abs | 0.0287 | 0.0467 | 0.0781 | 0.1191 |

差异全部来自「N=n 的批统计 ≠ n 份单样本统计」。这就是本算子必须回退的数值依据，也是
「支持集只由对拍证明」这条纪律的具体落地。

**`running_update_count()` 的用途不变**：纯观测，不参与任何数值。批化回退的**反向**期会按
样本重放前向以重建算子反向缓存，重放会再跑一次 EMA；执行体在回放窗口前后对该节点子树的
BN 做统计与计数快照/还原，故净增 0 次（为此新增了 `restore_running_update_count`，只写观测
字段，不改任何数值路径，v1 与推理从不调用）。

---

## 9. T8-4 训练态统计循环与归一化向量化（2026-12-16）

用户裁定：T8-4 针对 CPU 算子内计算热点，共享算子可改（一套算子），v1 行为不变、回归全绿、
v1 性能不得回退、v3 CPU 必须提速。同时用户纠正（2026-12-16）：向量化必须复用库的 CPU 能力
自动分派（`core::CPUDispatch`），不得在算子内硬编码一轮 AVX2。本轮只落了两处改动，其中
归一化循环的 AVX2 内联是**过渡形态**，由后续 T8-6 改为复用自动分派（见 §9.3）。

### 9.1 训练态统计量循环重写（通道 → 样本 → 空间）

`training_` 分支的 `batch_mean` / `batch_var` 统计循环改前逐元素做
`(idx / spatial) % C` 整数除/取模过滤；改后按通道独立累加、连续遍历：

- 均值循环：`c` 外层、`n` 次层、`s` 内层，每个通道一个局部 `acc`，最后除 `per_chan` 写回；
- 方差循环：同遍历序，`d = x - mc; acc += d * d`，最后除 `per_chan` 写回；
- 位级不变量：固定通道内元素到达顺序仍是全局 `idx` 递增（`n` 外层、`s` 内层），与改前
  逐通道求和顺序一致；浮点求和次数与顺序不变 ⇒ `batch_mean` / `batch_var` 位级不变，
  `running_mean` / `running_var` 的 EMA 结果也不变。

### 9.2 归一化 + 仿射循环（`bn_normalize_affine_loop`）的 AVX2 8 宽内联

`spatial >= 8` 时以 `_mm256_loadu_ps` 读输入，按与标量完全相同的算式与运算级数
（先 `sub` 再 `mul` 求 xhat，再 `mul` 后 `add` 求 y；显式使用 `_mm256_mul_ps` /
`_mm256_add_ps`，不调用 FMA）逐 8 元素处理，尾部与不足 8 的元素走原标量循环。
`xhat` 与 `y` 每元素只写一次，运算顺序与标量一致，f32 位级应与标量相同（本机 `MYLIB_BN_HASH`
前后 57 条哈希 0 差异；见 §9.4）。

### 9.3 向 T8-6 的过渡说明（已在 T8-6 改正）

T8-4 的 AVX2 内联只靠编译期门控（`_MSC_VER` / `__AVX2__`），运行时没有 `CPUDispatch`
能力检查：`/arch:AVX2` 只是编译期基线，不代表运行期 CPU 一定支持 AVX2，也无法在有 AVX-512
的机器上自动切到 16 宽。这是用户明确否定的形态。T8-6 已把归一化内核移入
`core/cpu_dispatch.cpp` 的 `bn_normalize_affine`，按 `CPUDispatch` 的 `has_avx512()` /
`has_avx2()` 在运行期选择 16 宽 / 8 宽 / 标量，并完成三路位级对拍；本算子内不再含裸
`_mm256_*` 与 `<immintrin.h>`。实现与证据见 §10。

### 9.4 验证方式与结果（2026-12-16 T8-4 续做）

- **单元测试**（`tests/ai/neural_network/test_bn_op.cpp` 新增 2 例）：
  `training_4d_forward_parity`（N=2, C=4, H=3, W=5，spatial=15 覆盖 8 宽块 + 7 尾部；
  独立标量参照，前向输出 `1e-5` 绝对容差、running EMA `1e-6`、`running_update_count()==1`）；
  `training_4d_backward_multi_step`（N=2, C=3, H=4, W=5，连续 3 步训练，校验每步
  dx/dgamma/dbeta 与 running EMA 累计；dx `1e-4`、dgamma/dbeta `2e-4`、EMA `2e-5` 绝对容差）。
- **位级哈希**：`MYLIB_BN_HASH=1` 在数据集 123 单图 CPU 开态下，old/new 二进制各 57 条
  `[bn-hash]` 0 差异（build/t8_4/logs/old_bnhash.log、new_bnhash.log），两者 train_loss 均
  28.8791、nan=0。
- **两 profile 指纹**：test_v3_train_profile 与 _off 直跑 output fnv1a64=13099571715898345582、
  train_loss=23.6758、forward_rows=15（build/t8_4/logs/root_profile_on.log / root_profile_off.log）。
- **数据集 123 单图 CPU 探针 old/new 交替 6 对**（build/t8_4/evidence2/probe2_summary.csv，
  20:04:32-20:05:13，load 采样 4-18%）：epoch_s 中位 old 1.31611 s、new 1.32680 s
  （+0.81%）；逐对 stage 总耗时比值中位 0.9918（约 -0.8%）。**总 epoch 无法证明实质提速**；
  c2f 前向节点中位改善（n06 50.26→41.58 ms、n10 50.89→38.67 ms、n14 29.54→25.53 ms、
  n25 35.05→31.69 ms、n30 20.61→17.68 ms、n35 18.74→17.37 ms），但 n36/detect_head 前向
  中位 113.43→132.28 ms（逐对波动 98-158 ms，未归因）、反向节点波动 ±10% 抵消了前向收益。
  结论以实测为准：BN 统计循环与归一化向量化对 c2f 前向其一部分，但 1 epoch 总耗时差异在
  噪声内，T8-4 单轮不足以宣称「实质提速」。
- **128 协议四臂 old/new**：见 `v3/train.md` §13.15.12（同窗结果以该节为准）。
- **锚定**：11 目标 + test_v3_train_gpu 全过；v1 回归见 train.md §13.15.12。

---

## 10. T8-6：归一化内核改为复用 CPUDispatch 自动分派（2026-12-17）

### 10.1 实现

- `bn_normalize_affine_loop` 从本文件删除；`forward()` 的归一化 + 仿射改为调用
  `core::bn_normalize_affine`（声明与文档见
  `docs/开发手册/ai/neural_network/core/cpu_dispatch.md` §4.6/§5.4）。
- 内核位于 `src/AI/neural_network/core/cpu_dispatch.cpp`，运行时按
  `CPUDispatch::has_avx512()` / `has_avx2()` 路由：AVX-512F 16 宽 → AVX2 8 宽 → 标量；
  `CPUDispatch` 未初始化或不支持时回退标量。三条路径同算式同阶（`(x-mean)*inv_std`
  后 `gamma*xhat+beta`；mul/sub 分离、不使用 FMA；MSVC `float_control precise` 在文件
  作用域包住内核），逐元素位级一致，尾部走标量。
- 本文件不再包含 `<immintrin.h>` 与任何 `_mm256_*`；通道 → 样本 → 空间遍历与
  `inv_std = 1/sqrt(var+eps)` 的逐通道标量计算随内核迁移。训练态统计量循环（§9.1）
  仍是刻意标量（求和顺序位级不变），不在本轮向量化。
- 审计结论（v3 全量源码 SIMD 命中 0；GEMM 经 CPUDispatch 路由；`core/fp16.h` 的 F16C
  仅编译期门控已登记；v3 独立进程未初始化 CPUDispatch 的缺口）见
  `core/cpu_dispatch.md` §5.5。

### 10.2 验证（同窗口 old = T8-4 收口二进制，new = T8-6 后二进制）

- `test_bn_op` 新增 3 例：`simd_dispatch_resolves_by_cpu_capability`（选路：有
  AVX-512 → AVX512、否则 AVX2 或 SCALAR）、`simd_kernel_paths_bitwise_identical`
  （spatial ∈ {1,7,8,9,15,16,17,37,64} 与负零/次正规/大幅值特殊值，SCALAR/AUTO/AVX2/AVX-512
  的 xhat、y、inv_std 逐位 memcmp==0）、`simd_kernel_guards_deterministic`（空维度/空
  指针静默返回）。`test_bn_op` 11/11 Passed（本机 AMD Ryzen 9 9955HX，AVX2/AVX-512 均 true）。
- 锚定 11/11（`build/t8_6/logs/anchor_ctest.log`；`test_v3_trainer` 该次 12/13 为既有
  `first_forward_uses_initialized_weights_on_rhi` flake，直跑 13/13），`test_v3_train_gpu`
  Passed；两 profile 指纹均 `fnv1a64=13099571715898345582`、`train_loss=23.6758`
  （当前 `MYLIB_DEBUG_LAYER=OFF`，profile 产物按 off 态）。
- v1 回归：`test_checkpoint`、`test_yolov8_e2e`、`test_model_manager`、`test_bn_op`、
  `test_conv2d_op`、`test_gemm`、`test_op_parity_fusion` 全过；`test_dag_trainer` 10/11
  （既有 `run_injects_assigner_only_when_explicit` 红，未新增）。
- 128 协议 old/new 同窗（2026-12-17 21:00-21:30，`MYLIB_V3_TRAIN_BATCH=0`，
  `bench_train_baseline.exe <arm> 1`，每次运行内有负载采样、运行中每 15 s 检查构建进程；
  日志 `build/t8_6/logs2/t86_{old,new}_{arm}.log`，台账 `t86_runner.log`）：

| 臂 | old epoch_s（中位/范围） | new epoch_s（中位/范围） | 变化 | loss old→new | 备注 |
|---|---:|---:|---:|---|---|
| v1cpu | 82.00（79.37-82.25，3 对） | 82.88（80.83-84.61，3 对） | +1.07%（范围重叠，噪声内） | 36.0795→36.0795 | 另 1 次 old 196.01 离群作废 |
| v1dx12 | 51.65（clean 1 对） | 51.68（clean 1 对） | +0.05% | 36.3156→36.3156 | 设备日志 ctx/adapter/dxi 齐全；首对被并行构建污染作废 |
| v3cpu | 170.24（clean 1 对） | 164.60（clean 1 对） | -3.3% | 36.2248→36.2248 | 另 1 对 old 223.79 疑受同窗负载污染，登记作废 |
| v3dx12 | 未取 | 未取 | - | - | 本轮可选，未做，交最终质量轮 |

- 说明：T8-6 的改动是把 BN 归一化从硬编码 AVX2 8 宽改为运行时 AVX-512 16 宽（v1 路径
  CPUDispatch 已初始化）；v1cpu 三对 new 略慢 1-3% 但两组范围重叠，无法归因到本改动
  （new 二进制还包含并行会话 12-17 提交的 detect_dataset/ndjson/debug 改动，old 二进制
  早于它们），v1dx12 基本相等。最终质量轮需以更多重复和干净窗口复核。
- 数据集 123 探针 old/new 未取：`train_profile_probe` 源码要求 `MYLIB_V3_PROFILE=1`，
  当前 build 缓存 `MYLIB_DEBUG_LAYER=OFF`，按 C3 只能全局 `-DMYLIB_DEBUG_LAYER=ON`
  重编整棵依赖树；为不重编译整树、不污染并行会话构建，本轮未开关全局缓存，登记为
  未完成取证项。替代证据：三路位级内核测试 + 128 协议 loss 与旧值逐字相同 + 两 profile
  指纹不变。

---

## 11. T8-7：v3 训练进程实际走 AVX-512 内核（2026-12-17）

T8-6 审计发现 v3 训练进程未调用 `CPUDispatch::init()`，因此本页 §10 的
`bn_normalize_affine` 在 v3 训练里实际回退标量（仅 v1 经 `RuntimeScheduler::init`
走 AVX-512）。T8-7 在 `v3::train::Trainer::init` 与 `v3::run::TrainSession::init`
入口调用 `CPUDispatch::instance().init()`（任何张量分配之前；幂等），使 v3 训练
（含直连 `TrainSession` 的测试/bench/探针）的 BN 归一化真正走运行时自动分派。

- 本机（AMD Ryzen 9 9955HX，AVX2/AVX-512 均 true）v3 训练日志出现
  `<CPUDispatch> 最佳 GEMM 实现: AVX-512, 对齐: 64 字节`（T8-7 bench
  `build/t8_7/logs/run6_new_v3cpu.log`；`test_train_session` 新用例
  `initializes_cpu_dispatch_for_v3_training` 日志 `initialized=0->1 impl=AVX-512`）。
- `test_bn_op` 维持 11/11（三路位级对拍 memcmp==0）；v3 训练 loss 因 GEMM 由 NAIVE
  改走 AVX-512 而重新标定（128 协议 v3cpu 36.2248→36.747），BN 内核本身的位级契约
  不变；完整前后读数与指纹见
  `docs/开发手册/ai/neural_network/v3/train.md` §13.15.14。
- v3 推理执行器未初始化 `CPUDispatch`（C8 不改），其 BN 归一化仍走标量，仅登记。
