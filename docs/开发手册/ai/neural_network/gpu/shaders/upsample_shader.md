# upsample_shader 开发手册

> 模块文件：include/AI/neural_network/gpu/shaders/upsample_shader.h（header-only，内核以 `inline const char*` 字符串常量内联在头文件中，无对应 .cpp）
> 职责：提供 nearest 上采样的 GPU 前向与反向计算着色器，前向按输出线程做最近邻拷贝，反向按输入线程 gather 求和。
> 交叉链接：[../../README.md](../../README.md)（分支总览）、[../../core/fp16.md](../../core/fp16.md)（fp16 packed 约定）、[./fp16_select.md](./fp16_select.md)（内核变体选择）、[./detect_assemble_shader.md](./detect_assemble_shader.md)（同类 fp16 写回约定）。

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

本模块提供 8 个计算着色器源码字符串，覆盖前向/反向 × GLSL/HLSL × fp32/fp16。宿主侧的输出分配、常量填充、缓冲绑定与 dispatch 由 `src/AI/neural_network/operators/upsample_operator.cpp` 完成。

| 边界对象 | 本模块负责 | 对方负责 |
|---|---|---|
| `upsample_operator.cpp` | 提供内核源码，定义绑定与常量槽位语义 | 选变体、推导输出尺寸、填常量、绑缓冲、dispatch |
| CPU upsample 前向/反向 | 保持数值与累加顺序同构 | 定义 nearest 拷贝与 (sh, sw) 双层循环的参考语义 |
| fp16 存储层 | 只在读写两端做 half 打包解包 | dtype 选择与下载收口见 [../../compute/compute_context.md](../../compute/compute_context.md) |
| 其他算子 | 不参与 | GPU 链上几何靠宿主写入输出 shape |

设计要点：

1. nearest 映射用整除完成，源坐标计算全程在 int 域，与 half 精度无关，因此 fp16 变体与 fp32 版逐 token 相同。
2. 反向采用 gather 式：每个输入元素一个线程，主动汇总 sf×sf 输出块，不写共享位置，全程无原子操作（fp16 半字写回除外）。
3. 前向与反向共用同一套 4 槽位 push_constants，取值都是 in_h、in_w、out_c、scale。
4. 布局按 image 展平 [B,C,H,W]，rank-3 [C,H,W] 等价 B=1，外层总数 out_c = B*C。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/gpu/shaders/upsample_shader.h"
```

头文件内部引入树：

```text
upsample_shader.h
└── #include <string>  → 标准库（内核常量为 `inline const char*`）
```

| 项 | 说明 |
|---|---|
| 命名空间 | `AI::neural_network::gpu::shaders` |
| 编译要求 | C++17（`inline` 变量） |
| 链接目标 | 无。纯常量头 |
| 运行时依赖 | 内核由 compute/rhi 层编译执行，见 [../../compute/compute_context.md](../../compute/compute_context.md) |
| 平台头 | 无。GLSL/HLSL 源码均为字符串 |

## 3. 类型定义

### 3.1 内核常量

| 常量 | 方向 | 后端 | 精度 | 缓冲元素类型 |
|---|---|---|---|---|
| `k_upsample_forward_glsl` | 前向 | OpenGL（GLSL 430） | fp32 | `float` |
| `k_upsample_backward_glsl` | 反向 | OpenGL（GLSL 430） | fp32 | `float` |
| `k_upsample_forward_hlsl` | 前向 | DX12（HLSL） | fp32 | `float` |
| `k_upsample_backward_hlsl` | 反向 | DX12（HLSL） | fp32 | `float` |
| `k_upsample_forward_fp16_glsl` | 前向 | OpenGL（GLSL 430） | fp16 packed | `uint`（每字 2 个 half） |
| `k_upsample_backward_fp16_glsl` | 反向 | OpenGL（GLSL 430） | fp16 packed | `uint` |
| `k_upsample_forward_fp16_hlsl` | 前向 | DX12（HLSL） | fp16 packed | `uint` |
| `k_upsample_backward_fp16_hlsl` | 反向 | DX12（HLSL） | fp16 packed | `uint` |

### 3.2 push_constants 槽位

前向与反向共用 4 个 int 槽位。GLSL 侧为 `uniform int push_constant_1_N`（源码注释标注"旧框架约束"），HLSL 侧位于 cbuffer，同名同序。

| 槽位 | 名称 | 含义 | 取值约束 |
|---|---|---|---|
| [0] | in_h | 输入单图高 H | > 0 |
| [1] | in_w | 输入单图宽 W | > 0 |
| [2] | out_c | 外层总数 B*C（按 image 展平） | 前向 > 0 |
| [3] | scale | 上采样倍数 sf | > 0 |

### 3.3 缓冲绑定

| 槽位 | 前向 | 反向 |
|---|---|---|
| [0] | 输入 x | 梯度输出 dy（形状同前向输出） |
| [1] | 输出 y | 梯度输入 dx（形状同前向输入） |

两个方向都只有 2 个 `storage_buffer` 槽位。HLSL 侧 cbuffer 名称按方向区分：前向 `UpsampleParams : register(b0)`，反向 `UpsampleBackwardParams : register(b0)`。

### 3.4 线程映射

| 方向 | 每线程负责 | dispatch 长度 |
|---|---|---|
| 前向 | 一个输出元素 | `out_c * (H*sf) * (W*sf)` |
| 反向 | 一个输入元素 | `out_c * H * W` |

工作组大小统一 256（GLSL `local_size_x = 256`，HLSL `[numthreads(256, 1, 1)]`）。

## 4. API 变体参考

四个小节按方向与精度分组。每个组内 GLSL 与 HLSL 语义逐字一致，差异只在缓冲声明、常量传递与 half 函数。

### 4.1 k_upsample_forward_glsl / k_upsample_forward_hlsl

```cpp
inline const char* k_upsample_forward_glsl = R"( ... )";
inline const char* k_upsample_forward_hlsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 入口 | GLSL `main` + `gl_GlobalInvocationID.x`；HLSL `main(uint3 DTid : SV_DispatchThreadID)` |
| 输入 | x，长度 `out_c * H * W`，布局 [B,C,H,W] 展平 |
| 输出 | y，长度 `out_c * (H*sf) * (W*sf)` |
| 数值语义 | nearest 复制：每个输入元素复制到 sf×sf 输出块 |

处理流程（与实现一致）：

1. 参数守护：`sf<=0` 或 `h<=0` 或 `w<=0` 时 return，输出不写。
2. 越界守护：`total >= oc * out_h * out_w` 的线程 return。
3. 输出索引拆解：`ow = total % out_w`、`oh = (total / out_w) % out_h`、`oc_i = (total / out_w) / out_h`。
4. nearest 源坐标：`ih = oh / sf`、`iw = ow / sf`，整除即最近邻，与 CPU 的 `h*sf+sh` 到源 `h` 的映射一一对应。
5. 源下标：`src = oc_i * (h*w) + ih*w + iw`。
6. 写输出：`y[total] = x[src]`。

### 4.2 k_upsample_backward_glsl / k_upsample_backward_hlsl

```cpp
inline const char* k_upsample_backward_glsl = R"( ... )";
inline const char* k_upsample_backward_hlsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 输入 | dy，长度 `out_c * out_h * out_w` |
| 输出 | dx，长度 `out_c * H * W` |
| 数值语义 | `dx[i] = Σ_{sh,sw} dy[ih*sf+sh, iw*sf+sw]`，累加顺序 (sh, sw) 与 CPU 反向的双层循环同序 |
| 同步 | gather 式，每输入元素一个线程，无 CAS、无原子加 |

处理流程（与实现一致）：

1. 参数守护：`sf<=0` 或 `h<=0` 或 `w<=0` 时 return。
2. 越界守护：`total >= oc * h * w` 的线程 return。
3. 输入索引拆解：`iw = total % w`、`ih = (total / w) % h`、`oc_i = (total / w) / h`。
4. 计算平面基址：`ch_in = oc_i * (h*w)`、`ch_out = oc_i * (out_h*out_w)`。
5. 双层循环求和：外层 `sh` 从 0 到 sf-1，内层 `sw` 从 0 到 sf-1，累加 `dy[ch_out + (ih*sf+sh)*out_w + (iw*sf+sw)]`。
6. 写输出：`dx[ch_in + ih*w + iw] = sum`。

### 4.3 k_upsample_forward_fp16_glsl / k_upsample_forward_fp16_hlsl

```cpp
inline const char* k_upsample_forward_fp16_glsl = R"( ... )";
inline const char* k_upsample_forward_fp16_hlsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 读 | `load_x(i)`：字下标 `i >> 1`，偶下标取低半字，奇下标取高半字 |
| 写 | `store_y(i, v)`：打包 v 后按半字原子写回，保留同字另一半 |
| half 范围 | half 只出现在读写两端，源坐标计算恒在 int 域 |
| 索引逻辑 | 与 fp32 前向逐 token 相同 |

### 4.4 k_upsample_backward_fp16_glsl / k_upsample_backward_fp16_hlsl

```cpp
inline const char* k_upsample_backward_fp16_glsl = R"( ... )";
inline const char* k_upsample_backward_fp16_hlsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 读 | `load_dy(i)`：与 [§4.3](#43-k_upsample_forward_fp16_glsl--k_upsample_forward_fp16_hlsl) 的取半字方式相同 |
| 写 | `store_dx(i, v)`：原子半字写回 |
| 累加 | `sum` 恒为 float，逐个解包 dy 后累加，避免 half 累加误差 |
| 索引逻辑 | 与 fp32 反向逐 token 相同 |

## 5. 行为详解

### 5.1 布局与索引

| 概念 | 约定 |
|---|---|
| 张量布局 | image，[B,C,H,W] 展平；rank-3 [C,H,W] 按 B=1 处理 |
| 外层下标 oc_i | 取值 0..B*C-1，对应展平后的平面号（样本内按通道排） |
| 前向平面基址 | `oc_i * (h*w)`（输入）、`oc_i * (out_h*out_w)`（输出） |
| 输出几何 | out_h = H*sf，out_w = W*sf |

前向换算链：

| 步骤 | 计算 | 含义 |
|---|---|---|
| 1 | `ow = total % out_w` | 输出列 |
| 2 | `oh = (total / out_w) % out_h` | 输出行 |
| 3 | `oc_i = (total / out_w) / out_h` | 平面号 |
| 4 | `ih = oh / sf`，`iw = ow / sf` | nearest 源坐标 |
| 5 | `y[total] = x[oc_i*h*w + ih*w + iw]` | 拷贝 |

反向换算链：

| 步骤 | 计算 | 含义 |
|---|---|---|
| 1 | `iw = total % w` | 输入列 |
| 2 | `ih = (total / w) % h` | 输入行 |
| 3 | `oc_i = (total / w) / h` | 平面号 |
| 4 | `sum = Σ_{sh<sf, sw<sf} dy[...]` | 汇总 sf×sf 输出块 |
| 5 | `dx[total] = sum` | 写梯度 |

### 5.2 守护分支

| 失败点 | 条件 | 行为 |
|---|---|---|
| 参数守护 | `sf<=0` 或 `h<=0` 或 `w<=0` | 直接 return，输出不写 |
| 前向越界 | `total >= oc * out_h * out_w` | return，多余线程不写 |
| 反向越界 | `total >= oc * h * w` | return |

> ⚠️ 守护分支只让线程退出，不写错误标记。dispatch 长度必须按 [§3.4](#34-线程映射) 给足，短了会缺元素，长了靠越界守护兜住。

### 5.3 fp16 packed 语义

| 项 | 约定 |
|---|---|
| 字内排布 | 偶下标元素在低半字，奇下标元素在高半字，与 `pack_half2x16` 约定一致，见 [../../core/fp16.md](../../core/fp16.md) |
| 写回 | 相邻两个线程共享一个 `uint` 字，各用原子 And/Or 改自己那半字 |
| 累加域 | 反向 `sum` 恒 float，坐标恒 int，half 只在读写两端 |
| dtype 选择 | 宿主按输入 dtype 选变体，输出存储随输入；下载经转换收口展开 fp32 |

### 5.4 平台差异

| 项 | GLSL | HLSL |
|---|---|---|
| 入口与线程号 | `main`，`gl_GlobalInvocationID.x` | `[numthreads(256,1,1)]`，`SV_DispatchThreadID.x` |
| 缓冲声明 | `layout(std430, binding=N) buffer` | `RWStructuredBuffer : register(uN)` |
| 常量传递 | `uniform int push_constant_1_N` | cbuffer `register(b0)`，前向名 `UpsampleParams`，反向名 `UpsampleBackwardParams` |
| half 解包 | `unpackHalf2x16` | `f16tof32` |
| half 打包 | `packHalf2x16` | `f32tof16` |
| 原子写 | `atomicAnd` / `atomicOr` | `InterlockedAnd` / `InterlockedOr` |
| 数值语义 | 两后端逐 token 相同 | 同左 |

## 6. 完整示例

宿主前向调用序列照 `src/AI/neural_network/operators/upsample_operator.cpp` 的真实代码写，反向序列同构（换 4 个 backward 内核常量、缓存名 `upsample_backward`、dispatch 长度为 `in_elements`）。示例未在本环境编译，属源码推导。`rhi::compute_shader_config` 等宿主类型定义在 compute/rhi 层。

```cpp
#include "AI/neural_network/gpu/shaders/upsample_shader.h"
#include "AI/neural_network/gpu/shaders/fp16_select.h"

namespace sh = AI::neural_network::gpu::shaders;

// ① 选变体：DX12 走 HLSL，dtype 决定 fp32/fp16
const auto pick = sh::pick_shader(
    sh::k_upsample_forward_glsl,
    sh::k_upsample_forward_fp16_glsl,
    sh::k_upsample_forward_hlsl,
    sh::k_upsample_forward_fp16_hlsl,
    "upsample_forward",
    ctx.backend() == rhi::backend_type::directx12,
    input.dtype());

// ② 填配置：4 个 int push_constants
rhi::compute_shader_config cfg;
cfg.shader_source = pick.source;
cfg.name = pick.name;
cfg.entry_point = "main";
cfg.local_size_x = 256;
cfg.push_constants = {
    in_h,       // [0] 输入单图高
    in_w,       // [1] 输入单图宽
    out_c,      // [2] B*C
    scale_factor  // [3] 上采样倍数
};

// ③ 建描述符集并绑定：[0]=输入 x，[1]=输出 y
std::vector<rhi::descriptor_binding> bindings = {
    {0, rhi::descriptor_type::storage_buffer, 1, 0},
    {1, rhi::descriptor_type::storage_buffer, 1, 0}
};
disp->set_shader(cfg);
disp->create_and_bind_descriptor_set(bindings);
disp->bind_buffer(0, &input_buf, rhi::descriptor_type::storage_buffer);
disp->bind_buffer(1, &out_buf, rhi::descriptor_type::storage_buffer);

// ④ dispatch：前向长度 = out_c * (in_h*scale) * (in_w*scale)
auto dr = disp->dispatch_global(out_elements, 1, 1);
```

宿主侧 dispatch 失败时包装为 `mylib::error_code::internal_error`，消息前缀 "Upsample GPU 调度失败: "（前向）或 "Upsample backward 调度失败: "（反向），见 `upsample_operator.cpp`。

预期输出：无控制台输出。输出缓冲得到长度 `out_c * out_h * out_w` 的 nearest 上采样结果，反向时 `dx[i]` 为对应 sf×sf 输出块的和。

## 7. 常见问题

**Q：为什么反向不需要原子加？**

每个输入元素固定由一个线程写一次。该线程自己遍历 sf×sf 个输出梯度求和后写入 `dx[i]`，没有两个线程写同一位置，原子操作只出现在 fp16 半字写回（相邻元素共享存储字）。

**Q：scale 传 0 或负数会怎样？**

线程在参数守护处直接 return，输出缓冲不写任何值，也没有错误上报。宿主必须保证 `scale_factor_ > 0`。

**Q：fp16 变体的累加精度有损失吗？**

坐标与累加都在 int/float 域完成，half 只出现在缓冲读写两端。反向的 `sum` 用 float 逐项累加，误差只来自 dy 元素本身的 half 量化，没有 half 累加误差。

**Q：rank-3 的 [C,H,W] 输入怎么算 out_c？**

按 B=1 处理，out_c = C。索引换算只依赖平面数，不区分 batch 与 channel，见 [§5.1](#51-布局与索引)。
