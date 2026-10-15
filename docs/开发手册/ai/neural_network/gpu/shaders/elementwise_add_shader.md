# elementwise_add_shader

> 模块文件：声明 `include/AI/neural_network/gpu/shaders/elementwise_add_shader.h`（header-only，着色器源码常量，无对应 `.cpp`）
> 职责：逐元素相加 GPU 核（GLSL + HLSL + fp16 packed 双变体），`out[i] = a[i] + b[i]`，非有限结果置 0。
> 交叉链接：[README.md](../../README.md) ｜ 相邻模块：[../../operators/c2f_operator.md](../../operators/c2f_operator.md)、[../../operators/elementwise_add_operator.md](../../operators/elementwise_add_operator.md)、[fp16_select.md](./fp16_select.md)

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. 行为详解](#4-行为详解)
- [5. 完整示例](#5-完整示例)
- [6. 常见问题](#6-常见问题)

## 1. 模块定位

一个加法原语服务两个场景：C2f bottleneck 的 shortcut 前向（残差相加），以及 C2f 反向的梯度累加（`grad_f[i+1] += g_res`、`+= g_out`）。

| 与相邻模块的关系 | 说明 |
|---|---|
| [../../operators/c2f_operator.md](../../operators/c2f_operator.md) | 前向残差与反向梯度累加的调用方 |
| [../../operators/elementwise_add_operator.md](../../operators/elementwise_add_operator.md) | 独立逐元素加算子的 GPU 核来源 |
| [fp16_select.md](./fp16_select.md) | 四份源的三轴选择收口 |

设计要点：

1. 非有限结果（NaN / ±inf）置 0，把 NaN 传播阻断下沉到累加点，零额外 kernel、零额外传输。
2. fp16 变体在 float 域做加法，写端 16 位半字原子写，舍入只落一次 half。
3. GLSL 与 HLSL 版逐行同语义。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/gpu/shaders/elementwise_add_shader.h"
```

| 依赖项 | 类型 | 用途 |
|---|---|---|
| 无 |  | 头文件只含命名空间与字面量常量 |
| 无链接依赖 |  | `inline const char*` |

## 3. 类型定义

命名空间 `AI::neural_network::gpu::shaders`。

| 常量 | 语言 / 精度 | 说明 |
|---|---|---|
| `k_elementwise_add_glsl` | GLSL 430 / fp32 | `local_size_x = 256` |
| `k_elementwise_add_hlsl` | HLSL / fp32 | `numthreads(256, 1, 1)` |
| `k_elementwise_add_fp16_glsl` | GLSL 430 / fp16 packed | 读 unpack、写 half 原子 |
| `k_elementwise_add_fp16_hlsl` | HLSL / fp16 packed | `f16tof32` 读、`f32tof16` 写 |

### 3.1 资源绑定与常量约定

| 槽位 | 内容 |
|---|---|
| binding 0 / u0 | 输入 `a[]`（fp16 变体为 packed uint 数组） |
| binding 1 / u1 | 输入 `b[]` |
| binding 2 / u2 | 输出 `out[]` |
| `push_constant_1_0` | `n`，元素总数（线程数与边界上界） |

GLSL uniform 与 HLSL cbuffer 变量名统一为 `push_constant_1_N` 且全为 int；HLSL 只有一个常量时仍声明 4 个 int（16 字节对齐，其余为占位）。

## 4. 行为详解

### 4.1 内核流程（fp32 版，GLSL/HLSL 同语义）

1. `i = 全局线程 x`，`i >= n` 返回。
2. `v = a[i] + b[i]`。
3. `out[i] = (isnan(v) || isinf(v)) ? 0 : v`。

### 4.2 fp16 packed 变体

| 环节 | 行为 |
|---|---|
| 读 | 按 word 取半字（偶数元素低半字、奇数元素高半字）unpack 成 float |
| 加 | 在 float 域完成 |
| 写 | pack 成 half 后对所在 word 做原子 And/Or 写半字（GLSL `atomicAnd/atomicOr`，HLSL `InterlockedAnd/InterlockedOr`） |
| sanitize | 与 fp32 版同语义，half 溢出出的 inf 同样被拦 |

### 4.3 sanitize 边界（重要）

本核的 sanitize 只作用于“累加点上的和”，与 CPU 版 `sanitize_grad` 不等价：

| 路径 | 是否被本核拦住 |
|---|---|
| 经 add 累加的 NaN（`grad_f[i+1] += ...`） | 是 |
| C2f cv1 反向链的输出本身 | 否 |
| 只经 `_channel_slice`、不参与 add 的 `grad_f[0]` | 否 |

> ⚠️ 对 `grad_input` 的最终 sanitize（含非 add 路径）必须在 C2f 层次显式再做一次（CPU 侧对应 `c2f_operator.cpp` 的 `sanitize_grad(g_cv1)` 行为）。前向残差相加同样 sanitize，是刻意选择：前向 NaN 只可能来自已损坏的上游，静默置 0 比整轮训练归零更可诊断。

## 5. 完整示例

```cpp
#include <iostream>
#include <cstring>
#include "AI/neural_network/gpu/shaders/elementwise_add_shader.h"

int main() {
    using namespace AI::neural_network::gpu::shaders;

    // ① fp32 GLSL 源含 sanitize 表达式
    std::cout << (std::strstr(k_elementwise_add_glsl, "isnan") ? "sanitize" : "no") << "\n";

    // ② fp16 GLSL 源含半字原子写
    std::cout << (std::strstr(k_elementwise_add_fp16_glsl, "atomicOr") ? "atomic" : "no") << "\n";

    // ③ HLSL 变体是 DX12 原生（不经 GLSL 翻译）
    std::cout << (std::strstr(k_elementwise_add_hlsl, "Interlocked") ? "dx12" : "-") << "\n";
    return 0;
}
```

预期输出：

```text
sanitize
atomic
dx12
```

> 示例未在本环境编译，属源码推导。四个常量经 [fp16_select.md](./fp16_select.md) 的 `pick_shader` 选择后下发。

## 6. 常见问题

**加法为什么要 sanitize？**
反向梯度一旦经累加点传播，NaN 会污染整条链，并被后续 shader 的非有限算术放大成 inf。放在累加点上不需要额外 kernel 或传输。

**fp16 写为什么用原子操作？**
两个相邻元素共享一个 32 位 word，普通写会互相覆盖。按半字做 And/Or 原子写保住另一半。
