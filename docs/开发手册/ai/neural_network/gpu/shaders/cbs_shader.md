# cbs_shader

> 模块文件：声明 `include/AI/neural_network/gpu/shaders/cbs_shader.h`（header-only，着色器源码常量，无对应 `.cpp`）
> 职责：Conv+BN+SiLU 融合算子推理态单 pass GPU 核（GLSL + DX12 原生 HLSL），权重预合成后一次卷积遍历直接输出 SiLU。
> 交叉链接：[README.md](../../README.md) ｜ 相邻模块：[../../operators/conv_bn_silu_operator.md](../../operators/conv_bn_silu_operator.md)、[conv2d_shader.md](./conv2d_shader.md)

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. 行为详解](#4-行为详解)
- [5. 完整示例](#5-完整示例)
- [6. 常见问题](#6-常见问题)

## 1. 模块定位

推理态融合算子把 BN 变换预折进权重（`W' = γ·inv_std·W`、`b' = γ·inv_std·(b−μ)+β`），本核在一次遍历里完成卷积与 SiLU，消除独立 BN/SiLU 断点。训练态不走本核，由融合算子委托子链（conv2d→bn→silu 各自的 GPU 核）。

| 与相邻模块的关系 | 说明 |
|---|---|
| [../../operators/conv_bn_silu_operator.md](../../operators/conv_bn_silu_operator.md) | 调用方，负责权重预合成与参数打包 |
| [conv2d_shader.md](./conv2d_shader.md) | 前向内积结构参照 |

设计要点：

1. 每线程一个输出像素，调度 `glDispatchCompute(OW, OH, B*OC)`（由算子侧下发）。
2. 只覆盖推理态；无配套 backward。
3. GLSL 与 HLSL 逐字对应，DX12 走原生 HLSL（按 `compute_context::backend()==directx12` 选择）。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/gpu/shaders/cbs_shader.h"
```

| 依赖项 | 类型 | 用途 |
|---|---|---|
| `<string>` | 标准库 | 头文件引入 |
| 无链接依赖 |  | `inline const char*` 字面量 |

## 3. 类型定义

命名空间 `AI::neural_network::gpu::shaders`。

| 常量 | 语言 | 线程组 |
|---|---|---|
| `k_conv_bn_silu_forward_glsl` | GLSL 430 | `local_size_x = 16, local_size_y = 16` |
| `k_conv_bn_silu_forward_hlsl` | HLSL（DX12 原生） | `numthreads(16, 16, 1)` |
| `k_conv_bn_silu_forward_fp16_glsl` | GLSL 430（路线 A，packed half） | `local_size_x = 16, local_size_y = 16` |
| `k_conv_bn_silu_forward_fp16_hlsl` | HLSL（DX12 原生，路线 A） | `numthreads(16, 16, 1)` |

四个常量由 `gpu::shaders::pick_shader(fp32_glsl, fp16_glsl, fp32_hlsl, fp16_hlsl, "conv_bn_silu_forward", is_dx12, in_dtype)` 按**输入 dtype** 选择；fp16 变体的 `cfg.name` 带 `_fp16` 后缀（着色器池化键，共名会错命中 fp32 管线缓存）。依据：`include/AI/neural_network/gpu/shaders/cbs_shader.h:154-159`、`:241-244`、`src/AI/neural_network/operators/conv_bn_silu_operator.cpp:530-541`。

### 3.1 资源绑定与常量约定

| 槽位 | 内容 |
|---|---|
| binding 0 / u0 | `W'`，形状 `(OC, IC, K, K)`，BN 预折后权重 |
| binding 1 / u1 | 输入 `(N, IC, IH, IW)` |
| binding 2 / u2 | `bias'`，长度 OC，预折后偏置 |
| binding 3 / u3 | 输出 `(N, OC, OH, OW)` |

push 常量（全 int，命名 `push_constant_1_N`）：

| 槽位 | 含义 |
|---|---|
| `push_constant_1_0` | OC |
| `push_constant_1_1` | IC |
| `push_constant_1_2` | K（方形卷积核） |
| `push_constant_1_3` / `1_4` | OH / OW |
| `push_constant_1_5` / `1_6` | IH / IW |
| `push_constant_1_7` / `1_8` | S（stride）/ P（padding） |
| `push_constant_1_12` | N（batch） |

> ⚠️ HLSL cbuffer 必须补齐 `push_constant_1_9` 到 `1_11` 占位成员，使 cbuffer 为 13 槽，与 `conv_bn_silu_operator.cpp` 打包的 13 个 uint 一一对应。少占位会让索引 12（N）错位读到 0，整个 batch 维静默失效。

## 4. 行为详解

### 4.1 内核流程（两语言逐字对应）

1. `ox`、`oy` 来自全局线程 x/y，`plane` 来自 z；`bidx = plane / OC`，`oc = plane % OC`。
2. 越界（`ox >= OW`、`oy >= OH`、`bidx >= N`）直接返回。
3. `sum = bias'[oc]`，对 `ic`、`ky`、`kx` 三层循环累加 `X[...] * W'[...]`；输入坐标 `oy*S+ky-P`、`ox*S+kx-P` 在 `[0, IH/IW)` 外按 0 处理（显式边界跳过，等效零填充）。
4. `sig = 1/(1+exp(-sum))`，写 `Y[...] = sum * sig`（SiLU）。
5. **fp16 变体（路线 A）**：语义与上四步逐字对应，仅存储层不同 —— binding 0/1/2/3 全部为 packed half，以 `uint` word 承载，逐半字 `unpackHalf2x16` 解包；输出相邻两元素共享一个 word ⇒ 半字掩码写（每元素仍单线程写）；push constant 槽位与 fp32 版**完全一致**（13 个 uint，含 9/10/11 三个占位），CPU 侧打包结构不变。fp32 累加/计算，只有存取是 half。依据：`include/AI/neural_network/gpu/shaders/cbs_shader.h:154-158`、`:241-244`。

### 4.2 边界与语义

| 场景 | 行为 |
|---|---|
| padding 越界 | 跳过该乘积项，等效零填充 |
| batch > 1 | `plane` 维为 `B*OC`，由 z 维承载 |
| 训练态 | 不用本核，走子链委托（见 [../../operators/conv_bn_silu_operator.md](../../operators/conv_bn_silu_operator.md)） |
| fp16 | 有 fp16 存储变体（路线 A，T6 起；GLSL/HLSL 半字打包，无 native 源） |

⇒ 本核在 fp16 档**计入 `fp16_nodes`、不计 native、不记 `fp16_unsupported_nodes`**；`test_gpu_parity_fp16` 的 `fp16_unsupported_keys` 期望为**空集**。依据：`src/AI/neural_network/v3/run/gpu_executor.cpp:654-665`、`tests/ai/neural_network/v3/test_gpu_parity_fp16.cpp:755-772`。

## 5. 完整示例

```cpp
#include <iostream>
#include <cstring>
#include "AI/neural_network/gpu/shaders/cbs_shader.h"

int main() {
    using namespace AI::neural_network::gpu::shaders;

    // ① GLSL 版含 SiLU 计算
    std::cout << (std::strstr(k_conv_bn_silu_forward_glsl, "sigmoid") ? "silu" : "no") << "\n";

    // ② HLSL 版含 13 槽 cbuffer 占位
    std::cout << (std::strstr(k_conv_bn_silu_forward_hlsl, "push_constant_1_11") ? "aligned" : "no") << "\n";

    // ③ 线程组 16x16
    std::cout << (std::strstr(k_conv_bn_silu_forward_glsl, "local_size_x = 16") ? "16x16" : "?") << "\n";
    return 0;
}
```

预期输出：

```text
silu
aligned
16x16
```

> 示例未在本环境编译，属源码推导。参数打包与下发见 [../../operators/conv_bn_silu_operator.md](../../operators/conv_bn_silu_operator.md)。

## 6. 常见问题

**为什么 HLSL 版要补占位 int？**
DX12 反射按 cbuffer 尺寸建根常量，索引跳跃必须补齐成员，槽位数与 CPU 打包数组对齐，否则 N 读到占位 0。

**训练为什么不用这个核？**
融合核没有配套 backward（BN 反向需要前向统计）。训练态走子链委托，保证参数梯度贯通。
