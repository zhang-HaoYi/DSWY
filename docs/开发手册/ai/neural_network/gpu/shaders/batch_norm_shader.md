# batch_norm_shader 开发手册

> 模块文件：include/AI/neural_network/gpu/shaders/batch_norm_shader.h（header-only，内核以 `inline const char*` 字符串常量内联在头文件中，无对应 .cpp）
> 职责：提供批归一化的 GPU 计算着色器，覆盖训练态统计与输出重建、反向梯度、推理态单 pass 归一化四个内核族，各配 GLSL/HLSL 与 fp32/fp16 变体。
> 交叉链接：[../../README.md](../../README.md)（分支总览）、[../../core/fp16.md](../../core/fp16.md)（fp16 packed 约定）、[./fp16_select.md](./fp16_select.md)（内核变体选择）。

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

本模块提供 16 个内核常量，分 4 个内核族：

| 内核族 | 计算 | 线程粒度 |
|---|---|---|
| `k_bn_stats_forward_*` | 训练态算 mean/var/std_dev/normalized | 每通道一线程 |
| `k_bn_output_*` | 重建输出 y = gamma * normalized + beta | 每元素一线程 |
| `k_bn_backward_*` | 算 grad_input/grad_gamma/grad_beta | 每通道一线程 |
| `k_bn_inference_forward_*` | 推理态用 running 统计单 pass 归一化 | 每元素一线程 |

宿主侧 `src/AI/neural_network/operators/batch_norm_operator.cpp` 把训练前向拆成 stats 与 output 两次 dispatch，推理前向与反向各一次。

| 边界对象 | 本模块负责 | 对方负责 |
|---|---|---|
| `batch_norm_operator.cpp` | 提供四族内核与索引公式 | 分配中间缓冲、传 eps 位模式、填常量、dispatch、错误包装 |
| CPU BatchNorm | 保持统计口径与梯度公式一致 | 参考实现与回退路径 |
| fp16 存储层 | 激活系 pack、统计/参数系 plain fp32 的读写 | dtype 选择与两阶段变体一致 |
| [./fp16_select.md](./fp16_select.md) | 暴露 16 个常量供 `pick_shader` 选取 | 三轴选择（后端 × 存储精度） |

设计要点：

1. epsilon 不走浮点 uniform，而是把 float 的 uint32 位模式塞进 int 槽位，GLSL 用 `intBitsToFloat`、HLSL 用 `asfloat` 还原，fp32 与 fp16 版逐位同构。
2. 反向内核的 binding[0] 放的是前向缓存的归一化 x_hat，不是原始输入。mean/var 只参与 inv_std 计算。
3. fp16 变体执行 P3 存储分工：输入/输出/normalized 这类激活系缓冲 packed half，mean/var/gamma/beta/running/dgamma/dbeta 这类统计与参数缓冲 plain fp32，见 [§5.3](#53-p3-存储分工)。
4. var+eps、sqrt、inv_std 全程 fp32 域，归约累加器全程 float，避免 half 域的 denormal 与累加误差。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/gpu/shaders/batch_norm_shader.h"
```

头文件内部引入树：

```text
batch_norm_shader.h
└── #include <string>  → 标准库（内核常量为 `inline const char*`）
```

| 项 | 说明 |
|---|---|
| 命名空间 | `AI::neural_network::gpu::shaders` |
| 编译要求 | C++17（`inline` 变量） |
| 链接目标 | 无。纯常量头 |
| 运行时依赖 | 内核由 compute/rhi 层编译执行，见 [../../compute/compute_context.md](../../compute/compute_context.md) |
| 平台头 | 无 |

## 3. 类型定义

### 3.1 内核常量

| 内核族 | fp32 GLSL | fp32 HLSL | fp16 GLSL | fp16 HLSL |
|---|---|---|---|---|
| stats | `k_bn_stats_forward_glsl` | `k_bn_stats_forward_hlsl` | `k_bn_stats_forward_fp16_glsl` | `k_bn_stats_forward_fp16_hlsl` |
| output | `k_bn_output_glsl` | `k_bn_output_hlsl` | `k_bn_output_fp16_glsl` | `k_bn_output_fp16_hlsl` |
| backward | `k_bn_backward_glsl` | `k_bn_backward_hlsl` | `k_bn_backward_fp16_glsl` | `k_bn_backward_fp16_hlsl` |
| inference | `k_bn_inference_forward_glsl` | `k_bn_inference_forward_hlsl` | `k_bn_inference_forward_fp16_glsl` | `k_bn_inference_forward_fp16_hlsl` |

### 3.2 push_constants 槽位

epsilon 一律以 float 的 uint32 位模式传入对应槽位。

| 槽位 | stats | output | backward | inference |
|---|---|---|---|---|
| [0] | C | C | C | C |
| [1] | element_count | element_count | element_count | element_count |
| [2] | spatial_size | spatial_size | epsilon_bits | spatial_size |
| [3] | batch_size | 无 | spatial_size | epsilon_bits |
| [4] | epsilon_bits | 无 | 无 | 无 |

HLSL 侧 cbuffer 名称按族区分：`BNStatsForwardParams`、`BNOutputParams`、`BNBackwardParams`、`BNInferenceForwardParams`，尾部有对齐占位。

| 名称 | 含义 | 取值约束 |
|---|---|---|
| C | 通道数 | > 0 |
| element_count | B*C*H*W | > 0 |
| spatial_size | H*W | > 0 |
| batch_size | B，仅 stats 使用 | > 0 |
| epsilon_bits | float eps 的位模式 | 常见 1e-5 |

### 3.3 缓冲绑定

| 内核族 | [0] | [1] | [2] | [3] | [4] | [5] | [6] | [7] |
|---|---|---|---|---|---|---|---|---|
| stats | input | mean | var | std_dev | normalized | 无 | 无 | 无 |
| output | normalized | gamma | beta | output | 无 | 无 | 无 | 无 |
| backward | x_hat（前向缓存的归一化输入） | grad_out | gamma | mean | var | grad_in | grad_gamma | grad_beta |
| inference | input | gamma | beta | running_mean | running_var | output | 无 | 无 |

> ⚠️ 反向的 [0] 是归一化后的 x_hat。把原始输入绑进去会得到错误梯度，内核无法检测，正确缓存方式见 [§5.2](#52-反向语义)。

### 3.4 线程模型

| 内核族 | 每线程负责 | dispatch 长度 | 循环 |
|---|---|---|---|
| stats | 一个通道的统计与该通道归一化 | C | 三段各扫 N*S 个元素 |
| output | 一个输出元素 | element_count | 无 |
| backward | 一个通道的三个梯度 | C | 三段各扫 N*S 个元素 |
| inference | 一个输出元素 | element_count | 无 |

工作组大小统一 256（GLSL `local_size_x = 256`，HLSL `[numthreads(256, 1, 1)]`）。

## 4. API 参考

### 4.1 k_bn_stats_forward（4 个变体）

```cpp
inline const char* k_bn_stats_forward_glsl = R"( ... )";
inline const char* k_bn_stats_forward_hlsl = R"( ... )";
inline const char* k_bn_stats_forward_fp16_glsl = R"( ... )";
inline const char* k_bn_stats_forward_fp16_hlsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 输出 | mean[C]、var[C]、std_dev[C]、normalized[B,C,H,W] |
| mean | 该通道 N*S 个元素的均值 |
| var | 平方差均值（总体方差，除以 N*S） |
| std_dev | `sqrt(var + eps)` |
| normalized | `(X - mean) * (1/std_dev)` |

处理流程（与实现一致）：

1. 越界守护：`f >= C` 的线程 return。
2. 解出 S、N，`count = N*S`，还原 eps。
3. 扫全通道元素求 sum，写 `mean[f]`。
4. 第二遍扫求 `sum_sq = Σ(X-m)²`，写 `var[f]` 与 `std_dev[f] = sqrt(v+eps)`。
5. 第三遍扫写 `normalized[idx] = (X-m) * inv_std`。

### 4.2 k_bn_output（4 个变体）

```cpp
inline const char* k_bn_output_glsl = R"( ... )";
inline const char* k_bn_output_hlsl = R"( ... )";
inline const char* k_bn_output_fp16_glsl = R"( ... )";
inline const char* k_bn_output_fp16_hlsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 公式 | `y[idx] = gamma[f] * normalized[idx] + beta[f]`，`f = (idx / S) % C` |
| 守护 | `idx >= element_count` 的线程 return |

处理流程：越界守护后从线性下标解出通道号 f，乘加写出一个元素。

### 4.3 k_bn_backward（4 个变体）

```cpp
inline const char* k_bn_backward_glsl = R"( ... )";
inline const char* k_bn_backward_hlsl = R"( ... )";
inline const char* k_bn_backward_fp16_glsl = R"( ... )";
inline const char* k_bn_backward_fp16_hlsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 输入 | binding[0] 为 x_hat，mean/var 仅算 inv_std = 1/sqrt(var+eps) |
| grad_gamma | `Σ(dY * x_hat)` |
| grad_beta | `Σ(dY)` |
| grad_input | `dX = scale * (N*S*dY - ΣdY - x_hat*Σ(dY*x_hat))`，`scale = gamma*inv_std/(N*S)` |
| batch 推导 | `N = element_count / (C * S)`，不单独传 batch |

处理流程：

1. 越界守护：`f >= C` 的线程 return。
2. 取 `v = var[f]`、`g = gamma[f]`，算 `inv_std = 1/sqrt(v+eps)`。
3. 第一遍扫：累加 dg、db，写 `dgamma[f]`、`dbeta[f]`。
4. 第二遍扫：累加 sum_dy、sum_dy_xhat。
5. 第三遍扫：按公式写 `dX[idx]`。

### 4.4 k_bn_inference_forward（4 个变体）

```cpp
inline const char* k_bn_inference_forward_glsl = R"( ... )";
inline const char* k_bn_inference_forward_hlsl = R"( ... )";
inline const char* k_bn_inference_forward_fp16_glsl = R"( ... )";
inline const char* k_bn_inference_forward_fp16_hlsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 公式 | `norm = (X - running_mean[c]) / sqrt(running_var[c] + eps)`，`Y = gamma[c]*norm + beta[c]` |
| 通道解算 | `c = (idx / S) % C` |
| 守护 | `idx >= element_count` 的线程 return |
| 单 pass | 不算批统计，直接用 running 统计 |

## 5. 行为详解

### 5.1 布局与索引

张量按 NCHW batch-major 展平，通道 f 的元素分布在各 batch 的 `f*S + s` 偏移。

| 计算 | 索引 |
|---|---|
| 通道 f 的元素 | `idx = b*C*S + f*S + s` |
| 由 idx 求通道 | `c = (idx / S) % C` |
| batch 推导 | `N = element_count / (C * S)` |

### 5.2 反向语义

| 项 | 说明 |
|---|---|
| binding[0] | 前向驻留的归一化 x_hat，不是原始输入 |
| mean 的用途 | 不参与梯度公式，绑定保留槽位 |
| var 的用途 | 只算 inv_std |
| 三段扫描 | dg/db 一段，sum_dy/sum_dy_xhat 一段，dX 一段 |

梯度公式与 CPU 参考实现同构，batch 维与空间维合并为 N*S 一起归约。

### 5.3 P3 存储分工

| 缓冲类别 | fp16 变体中的存储 | 成员 |
|---|---|---|
| 激活系 | packed half | input、output、normalized、x_hat、grad_out、grad_in |
| 统计系 | plain fp32 | mean、var、std_dev |
| 参数系 | plain fp32 | gamma、beta、running_mean、running_var、grad_gamma、grad_beta |

| 硬约束 | 原因 |
|---|---|
| var+eps、sqrt、inv_std 全程 fp32 | eps=1e-5 落在 half 的 denormal 区，遇 FTZ 会被清零，sqrt(var) 失真 |
| 归约累加器恒 float | half 累加误差会污染统计与梯度 |
| eps 以位模式传 int 槽位 | fp32 与 fp16 版逐位同构 |
| `cfg.name` 带 `_fp16` 后缀 | `set_shader` 缓存键按 name 优先，共名会错命中 |
| OFF 轨不选中 fp16 变体 | 选择点按张量 dtype 分支隔离 |

fp16 写端沿用 16 位半字原子 And+Or 定式，字内排布见 [../../core/fp16.md](../../core/fp16.md)。

> ⚠️ HLSL 的 `f32tof16` 在本机实测为 RTZ（1ulp 误差），按用户裁决不补偿。fp16 ON 轨的测试包络计入 +2^-11，依据见 `test_gpu_batch_norm_fp16`。

### 5.4 守护分支

| 失败点 | 条件 | 行为 |
|---|---|---|
| stats/backward 越界 | `f >= C` | 线程 return |
| output/inference 越界 | `idx >= element_count` | 线程 return |

内核不校验 element_count 是否等于 B*C*S，也不校验 C、S 的合法性。宿主 `batch_norm_operator.cpp` 在参数为空时报 `invalid_argument` "输入或参数为空"，GPU 上下文缺失报 "GPU 上下文不可用"。

### 5.5 平台差异

| 项 | GLSL | HLSL |
|---|---|---|
| 入口 | `main`，`gl_GlobalInvocationID.x` | `[numthreads(256,1,1)]`，`SV_DispatchThreadID.x` |
| eps 还原 | `intBitsToFloat` | `asfloat` |
| cbuffer | 无 | 按族命名的 cbuffer，尾部对齐占位 |
| half 函数 | `unpackHalf2x16` / `packHalf2x16` | `f16tof32` / `f32tof16` |
| 数值 | 两后端算式逐 token 对应 | 同左，half 写出端 RTZ 见 [§5.3](#53-p3-存储分工) |

## 6. 完整示例

训练前向的 stats 阶段照 `src/AI/neural_network/operators/batch_norm_operator.cpp` 的真实代码写。示例未在本环境编译，属源码推导。

```cpp
#include "AI/neural_network/gpu/shaders/batch_norm_shader.h"
#include "AI/neural_network/gpu/shaders/fp16_select.h"

namespace sh = AI::neural_network::gpu::shaders;

// ① eps 的 float 位模式
uint32_t eps_bits;
float eps = 1e-5f;
std::memcpy(&eps_bits, &eps, sizeof(eps));

// ② Stage 1: stats（每通道一线程）
const auto pick1 = sh::pick_shader(
    sh::k_bn_stats_forward_glsl, sh::k_bn_stats_forward_fp16_glsl,
    sh::k_bn_stats_forward_hlsl, sh::k_bn_stats_forward_fp16_hlsl,
    "bn_stats_forward", is_dx12, input.dtype());
rhi::compute_shader_config cfg1;
cfg1.shader_source = pick1.source;
cfg1.name = pick1.name;
cfg1.entry_point = "main";
cfg1.local_size_x = 256;
cfg1.push_constants = { C, EC, HxW, B, eps_bits };
disp->set_shader(cfg1);
disp->create_and_bind_descriptor_set(bindings5);
disp->bind_buffer(0, &input.buffer(), rhi::descriptor_type::storage_buffer);
disp->bind_buffer(1, &gpu_mean.buffer(), rhi::descriptor_type::storage_buffer);
disp->bind_buffer(2, &gpu_var.buffer(), rhi::descriptor_type::storage_buffer);
disp->bind_buffer(3, &gpu_std_dev.buffer(), rhi::descriptor_type::storage_buffer);
disp->bind_buffer(4, &gpu_normalized.buffer(), rhi::descriptor_type::storage_buffer);
auto dr1 = disp->dispatch_global(C, 1, 1);

// ③ Stage 2: output（每元素一线程），push 常量换成 [C, EC, HxW]
//    绑定：[0]=normalized，[1]=gamma，[2]=beta，[3]=out
auto dr2 = disp->dispatch_global(EC, 1, 1);
```

反向一次 dispatch（长度 C，8 个绑定槽位），推理前向一次 dispatch（长度 EC，6 个绑定槽位），常量见 [§3.2](#32-push_constants-槽位)。

宿主侧失败包装："设置 BN stats 着色器失败"、"创建 BN stats 描述符集失败"、"BN stats GPU 调度失败: "（stats 阶段）与 "设置 BN output 着色器失败"、"创建 BN output 描述符集失败"、"BN output GPU 调度失败: "（output 阶段），均为 `internal_error`。推理路径对应 "设置 BN inference 着色器失败" 等。

预期输出：无控制台输出。输出缓冲为 gamma*normalized+beta 的结果，中间缓冲 mean/var/std_dev 为每通道统计量。

## 7. 常见问题

**Q：反向的 binding[0] 到底绑什么？**

前向缓存的归一化 x_hat。梯度公式里的 x 都是 x_hat，绑原始输入会得到错误的 dX 与 dgamma，见 [§5.2](#52-反向语义)。

**Q：epsilon 为什么按位模式传？**

uniform 必须是 int 类型，把 float 的位模式塞进 int 槽位可以逐位还原。fp32 与 fp16 变体用同一个槽位、同一份位模式，结果逐位同构，见 [§3.2](#32-push_constants-槽位)。

**Q：fp16 变体里 mean/var 能用 half 存吗？**

不能。统计与参数缓冲按 P3 约定保持 plain fp32，只有激活系缓冲 pack。eps=1e-5 在 half 域是 denormal，var+eps 与 sqrt 必须留在 fp32 域，见 [§5.3](#53-p3-存储分工)。

## T14：空间并行快路的 packed half 变体

新增 4 个 DX12 HLSL（name 不含 `_fp16_native`，纯 packed half 读写 + float 计算，fxc cs_5_1 即可）：
`k_bn_stats_partial_fp16_hlsl`、`k_bn_normalize_fp16_hlsl`、`k_bn_bwd_partial_fp16_hlsl`、
`k_bn_bwd_dx_fp16_hlsl`。它们与对应 fp32 快路逐项同构：仅把激活系缓冲（X/xhat/dy/dx）换成
packed half 读写；组内树形归约、mean/var/inv_std、dgamma/dbeta 与 eps 口径保持 fp32（C4）。
`k_bn_stats_finalize`/`k_bn_bwd_finalize` 不随激活精度变化，复用 fp32 版。

**T14 修复轮核对**：这 4 个变体是 **fp16 存储 + fp32 计算/归约**（激活读写 packed half，
组内归约、mean/var/inv_std、dgamma/dbeta 与 eps 全在 float 域），与「native half 计算」不是一回事；
name 不含 `_fp16_native` 与其实现一致，文档不将其称作 native half。没有 half 乘/加数值快路
（BN 统计/参数必须保持 fp32，C4/E4）。命名/门控无须改动。

门控：`batch_norm_operator` 仅在 `dtype==fp16 && DX12 && fp16_native_route(true)` 且
`MYLIB_V3_BN_FAST != "0"` 且每通道元素数 `T=EC/C >= 4096` 时走空间并行 fp16 变体；
fp32 行为不变。**路线 A（LEGACY）保持 T5 前的旧单通道两遍方差路径**（`k_bn_stats_forward_fp16_hlsl`
与 `k_bn_backward_fp16_hlsl`），因此 T13 路线 A 数值轨迹不变；空间并行版的
`var = E[x²] − E[x]²` 与旧版两遍方差只在 fp32 浮点结合序上有差异（fp32 快路自 T5 起即如此）。
回退：`MYLIB_V3_BN_FAST=0`，或 `RHI_FP16_LEGACY_FP32=1` / `MYLIB_V3_FP16_NATIVE=0`。

**Q：stats 内核为什么一个线程扫三遍数据？**

一个通道的 mean、var、normalized 有数据依赖，归约顺序固定后由单线程串行完成，避免跨线程同步。代价是每通道三次线性扫描，dispatch 长度是 C。
