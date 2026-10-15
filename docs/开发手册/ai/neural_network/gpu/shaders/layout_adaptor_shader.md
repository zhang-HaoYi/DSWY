# layout_adaptor_shader

> 模块文件：声明 `include/AI/neural_network/gpu/shaders/layout_adaptor_shader.h`（header-only，着色器源码常量，无对应 `.cpp`）
> 职责：布局适配 GPU 核（GLSL + DX12 原生 HLSL），image 与 sequence 两种布局互转。
> 交叉链接：[README.md](../../README.md) ｜ 相邻模块：[../../operators/layout_adaptor_operator.md](../../operators/layout_adaptor_operator.md)、[../../core/layout.md](../../core/layout.md)

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. 行为详解](#4-行为详解)
- [5. 完整示例](#5-完整示例)
- [6. 常见问题](#6-常见问题)

## 1. 模块定位

`LayoutKind::image`（`[B,C,H,W]`）与 `LayoutKind::sequence`（`[B,T,C]`）不能直接连边，需要布局转换算子桥接。本模块提供两个方向的 GPU 实现，每线程一个输出元素，坐标映射找输入位置。

| 与相邻模块的关系 | 说明 |
|---|---|
| [../../operators/layout_adaptor_operator.md](../../operators/layout_adaptor_operator.md) | 调用方 |
| [../../core/layout.md](../../core/layout.md) | 布局枚举与兼容性规则 |

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/gpu/shaders/layout_adaptor_shader.h"
```

| 依赖项 | 类型 | 用途 |
|---|---|---|
| `<string>` | 标准库 | 头文件引入 |
| 无链接依赖 |  | `inline const char*` 字面量 |

## 3. 类型定义

命名空间 `AI::neural_network::gpu::shaders`。

| 常量 | 方向 | 语言 | 线程组 |
|---|---|---|---|
| `k_layout_image_to_seq_glsl` | `[B,C,H,W]` → `[B, H*W, C]` | GLSL 430 | `local_size_x = 256` |
| `k_layout_seq_to_image_glsl` | `[B,T,C]` → `[B,C,H,W]` | GLSL 430 | `local_size_x = 256` |
| `k_layout_image_to_seq_hlsl` | 同上 | HLSL（DX12 原生） | `numthreads(256, 1, 1)` |
| `k_layout_seq_to_image_hlsl` | 同上 | HLSL（DX12 原生） | `numthreads(256, 1, 1)` |

### 3.1 资源绑定与常量约定

四个核绑定一致：binding 0 / u0 为输入，binding 1 / u1 为输出。push 常量（全 int，命名 `push_constant_1_N`）：

| 槽位 | 含义 |
|---|---|
| `push_constant_1_0` | B |
| `push_constant_1_1` | C |
| `push_constant_1_2` / `1_3` | H / W |
| `push_constant_1_4` | `total_elems`，image→seq 为 `B*H*W*C`，seq→image 为 `B*C*H*W` |

HLSL cbuffer 补 `push_constant_1_5` 到 `1_7` 占位对齐。

## 4. 行为详解

### 4.1 image→sequence 坐标映射

1. `gid` 解出输出坐标：`c = gid % C`，`t = (gid / C) % T`，`b = gid / (T*C)`，其中 `T = H*W`。
2. `t` 还原空间坐标：`h = t / W`，`w = t % W`。
3. 读 `input[b, c, h, w]`（索引 `b*C*HW + c*HW + h*W + w`），写 `output[gid]`。

### 4.2 sequence→image 坐标映射

1. `gid` 解出输出坐标：`w = gid % W`，`h = (gid / W) % H`，`c = (gid / (W*H)) % C`，`b = gid / (W*H*C)`。
2. `t = h*W + w`，读 `input[b, t, c]`（索引 `b*T*C + t*C + c`），写 `output[gid]`。

### 4.3 边界行为

| 场景 | 行为 |
|---|---|
| `gid >= total_elems` | 直接返回（线程组按 256 上取整产生的余量） |
| `T != H*W` | 无校验，按 `T = H*W` 推导；调用方保证形状自洽 |
| 元素总数不一致 | 无校验，越界读写由调用方形状保证 |

> ⚠️ 两个方向的 `total_elems` 语义不同（image→seq 为 `B*H*W*C`，seq→image 为 `B*C*H*W`），打包参数时按各自注释取值。

## 5. 完整示例

```cpp
#include <iostream>
#include <cstring>
#include "AI/neural_network/gpu/shaders/layout_adaptor_shader.h"

int main() {
    using namespace AI::neural_network::gpu::shaders;

    // ① 两个方向各有 GLSL/HLSL 四份源
    std::cout << (k_layout_image_to_seq_glsl && k_layout_seq_to_image_glsl
                  && k_layout_image_to_seq_hlsl && k_layout_seq_to_image_hlsl) << "\n";

    // ② HLSL 版是 DX12 原生入口
    std::cout << (std::strstr(k_layout_seq_to_image_hlsl, "SV_DispatchThreadID") ? "dx12" : "-") << "\n";

    // ③ 线程组 256
    std::cout << (std::strstr(k_layout_image_to_seq_glsl, "local_size_x = 256") ? "256" : "?") << "\n";
    return 0;
}
```

预期输出：

```text
1
dx12
256
```

> 示例未在本环境编译，属源码推导。调用方为 [../../operators/layout_adaptor_operator.md](../../operators/layout_adaptor_operator.md)。

## 6. 常见问题

**转换是数据复制还是重排引用？**
GPU 核是实打实的元素搬运，输出是新缓冲。CPU 侧同语义实现在算子手册。

**为什么两个方向都用 `T = H*W`？**
sequence 张量的 T 维由 image 的空间维展平而来，转换不丢元素也不改元素值，只改坐标解释。
