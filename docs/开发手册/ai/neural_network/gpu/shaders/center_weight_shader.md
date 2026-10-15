# center_weight_shader

> 模块文件：声明 `include/AI/neural_network/gpu/shaders/center_weight_shader.h`（header-only，着色器源码常量，无对应 `.cpp`）
> 职责：TAA 中心距离权重计算着色器（GLSL + HLSL），逐元素 `w = clamp(exp(-x), w_min, 1)`。
> 交叉链接：[README.md](../../README.md) ｜ 相邻模块：[../../core/cpu_dispatch.md](../../core/cpu_dispatch.md)、[../../training/cqglw_taa_assigner.md](../../training/cqglw_taa_assigner.md)

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. 行为详解](#4-行为详解)
- [5. 完整示例](#5-完整示例)
- [6. 常见问题](#6-常见问题)

## 1. 模块定位

GPU 常驻训练路径上，分配器需要逐元素中心权重 `w = clamp(exp(-x), w_min, 1)`，其中 `x = d²/2σ²`（anchor 中心到所分配 GT 中心的距离，σ 预先算好）。本核与 CPU 侧 `core::exp_neg_clamp`（[../../core/cpu_dispatch.md](../../core/cpu_dispatch.md) §4.2）语义一致，避免把 x 数组回传 CPU。

| 与相邻模块的关系 | 说明 |
|---|---|
| [../../core/cpu_dispatch.md](../../core/cpu_dispatch.md) | CPU 同语义实现 |
| [../../training/cqglw_taa_assigner.md](../../training/cqglw_taa_assigner.md) | 权重消费方（`geo_weight` 链路） |

> 头注释标注：尚无调度方，待 GPU 常驻分配路径接入。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/gpu/shaders/center_weight_shader.h"
```

| 依赖项 | 类型 | 用途 |
|---|---|---|
| `<string>` | 标准库 | 头文件引入 |
| 无链接依赖 |  | `inline const char*` 字面量 |

## 3. 类型定义

命名空间 `AI::neural_network::gpu::shaders`。

| 常量 | 语言 | 说明 |
|---|---|---|
| `k_center_weight_glsl` | GLSL 430 | `local_size_x = 256` |
| `k_center_weight_hlsl` | HLSL（DX12） | `numthreads(256, 1, 1)` |

### 3.1 资源绑定与常量约定

| 槽位 | GLSL | HLSL | 内容 |
|---|---|---|---|
| binding 0 / u0 | `buffer InX { float xin[]; }` | `RWStructuredBuffer<float> xbuf` | 输入 `x[]` |
| binding 1 / u1 | `buffer OutW { float wout[]; }` | `RWStructuredBuffer<float> wbuf` | 输出 `w[]` |
| push_constant_1_0 | uniform int | cbuffer int | `n`，元素总数 |
| push_constant_1_1 | uniform int | cbuffer int | `w_min` 的 IEEE-754 位模式 |

> ⚠️ 沿用旧框架硬约束：uniform 必须命名为 `push_constant_1_N` 且全部为 int。float 参数按位模式传入，着色器内 GLSL 用 `intBitsToFloat`、HLSL 用 `asfloat` 还原。HLSL cbuffer 声明 `push_constant_1_2`、`push_constant_1_3` 为 16 字节对齐占位。

## 4. 行为详解

### 4.1 内核流程（GLSL 与 HLSL 逐行同语义）

1. `i = 全局线程 x`，`i >= n` 直接返回。
2. `v = exp(-x[i])`。
3. `wmin = intBitsToFloat(push_constant_1_1)`。
4. `w[i] = clamp(v, wmin, 1.0)`。

### 4.2 语义对照

| 场景 | 行为 | 与 CPU `exp_neg_clamp` 差异 |
|---|---|---|
| 一般输入 | `clamp(exp(-x), w_min, 1)` | 一致 |
| `x` 较大 | GPU 直接 `exp(-x)` 下溢到 0 再 clamp | CPU 标量在 `x >= 87` 时短路置 0，结果同为 `w_min` |
| NaN/inf | 不做防护，结果未定义 | CPU 路径同样不处理 |

## 5. 完整示例

验证两个变体常量非空且命名约束成立：

```cpp
#include <iostream>
#include <cstring>
#include "AI/neural_network/gpu/shaders/center_weight_shader.h"

int main() {
    using namespace AI::neural_network::gpu::shaders;

    // ① GLSL 源含 push_constant 命名约束
    std::cout << (std::strstr(k_center_weight_glsl, "push_constant_1_0") ? "ok" : "bad")
              << "\n";

    // ② HLSL 源含 asfloat 还原
    std::cout << (std::strstr(k_center_weight_hlsl, "asfloat") ? "ok" : "bad") << "\n";

    // ③ 两份源的本地线程组都是 256
    std::cout << (std::strstr(k_center_weight_glsl, "local_size_x = 256") ? "256" : "?")
              << "\n";
    return 0;
}
```

预期输出：

```text
ok
ok
256
```

> 示例未在本环境编译，属源码推导。实际调度经 `compute_context::dispatcher()` 下发，参数填充方在分配器 GPU 路径。

## 6. 常见问题

**`w_min` 为什么走位模式？**
uniform/cbuffer 只允许 int（旧框架约束）。float 位模式按 uint32 语义传入，着色器内还原，精度无损。

**这个核现在有人调用吗？**
头注释说明尚无调度方，待 GPU 常驻分配路径接入。CPU 路径用 `core::exp_neg_clamp`。
