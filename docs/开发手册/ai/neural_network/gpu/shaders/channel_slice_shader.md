# channel_slice_shader 开发手册

> 模块文件：include/AI/neural_network/gpu/shaders/channel_slice_shader.h（header-only，内核以 `inline const char*` 字符串常量内联在头文件中，无对应 .cpp）
> 职责：提供通道区间拷贝的 GPU 计算着色器，把 src 的 [src_off, src_off+count) 通道区间拷到 dst 的 [dst_off, dst_off+count)，分整缓冲覆盖与部分写两对语义相反的内核。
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

本模块提供 8 个内核常量，分两对：

| 内核对 | 覆盖范围 | 场景 |
|---|---|---|
| `k_channel_slice_*` | 整个目标缓冲，区间外显式写 0 | 前向 chunk 拆分、反向梯度拆分与回填 |
| `k_channel_slice_into_*` | 只写切片区间，区间外一个字节不碰 | C2f 组装 cat 输出的逐段填充 |

宿主侧的几何解析与 dispatch 由 `src/AI/neural_network/operators/channel_slice_operator.cpp` 完成，整缓冲路径是 `forward_device`，部分写路径是 `copy_into_gpu`。

| 边界对象 | 本模块负责 | 对方负责 |
|---|---|---|
| `channel_slice_operator.cpp` | 提供两对内核与索引公式 | 填 8 个常量槽位、绑 2 个缓冲、dispatch、错误包装 |
| C2f 等调用方 | 提供部分写内核 | 一次性分配目标缓冲后逐段调用 `copy_into_gpu` |
| CPU 版通道切片 | 保持显式零填充语义一致 | 参考实现 |
| fp16 存储层 | 读端解包、写端原子打包 | dtype 选择与下载收口 |

设计要点：

1. 整缓冲内核的线程数是 B*C_dst*HW，目标缓冲每个元素都被写入：切片区间拷贝，区间外写 0。GPU 新分配缓冲内容未定义（GL `glBufferData(..., nullptr, ...)`、DX12 DEFAULT-heap UAV 都不清零），训练里缓冲反复释放重分配会拿到脏块，显式写 0 才与 CPU 路径的零填充语义等价。
2. 部分写内核的线程数是 B*count*HW，只扫要写的目标区域。目标缓冲比 src 宽，C_dst 参与 dst 步长计算但不参与线程分解。
3. 两对内核语义相反、互不替代，源码刻意不合并成模式位。
4. 每线程一次读写，无共享内存与原子累加（fp16 半字写回除外）。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/gpu/shaders/channel_slice_shader.h"
```

头文件内部引入树：

```text
channel_slice_shader.h
└── （无 #include，直接声明 `inline const char*` 常量）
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

| 常量 | 覆盖语义 | 后端 | 精度 |
|---|---|---|---|
| `k_channel_slice_glsl` | 整缓冲 | GLSL 430 | fp32 |
| `k_channel_slice_hlsl` | 整缓冲 | HLSL | fp32 |
| `k_channel_slice_fp16_glsl` | 整缓冲 | GLSL 430 | fp16 packed |
| `k_channel_slice_fp16_hlsl` | 整缓冲 | HLSL | fp16 packed |
| `k_channel_slice_into_glsl` | 部分写 | GLSL 430 | fp32 |
| `k_channel_slice_into_hlsl` | 部分写 | HLSL | fp32 |
| `k_channel_slice_into_fp16_glsl` | 部分写 | GLSL 430 | fp16 packed |
| `k_channel_slice_into_fp16_hlsl` | 部分写 | HLSL | fp16 packed |

### 3.2 push_constants 槽位

两对内核共用 8 个 int 槽位布局，GLSL 侧 `uniform int push_constant_1_N`，HLSL 侧 cbuffer（整缓冲对名 `ChannelSliceParams`，部分写对名 `ChannelSliceIntoParams`）。

| 槽位 | 名称 | 含义 | 取值约束 |
|---|---|---|---|
| [0] | B | batch | ≥ 0 |
| [1] | C_src | 源缓冲通道数 | ≥ src_off + count |
| [2] | C_dst | 目标缓冲通道数 | 整缓冲对参与线程分解；部分写对只用于 dst 步长 |
| [3] | HW | 每通道空间元素数 H*W | > 0 |
| [4] | src_off | 源区间起始通道 | ≥ 0 |
| [5] | dst_off | 目标区间起始通道 | ≥ 0 |
| [6] | count | 拷贝通道数 | ≥ 0 |
| [7] | total | 线程总数 | 整缓冲对 = B*C_dst*HW；部分写对 = B*count*HW |

> ⚠️ 槽位 [7] 在两对内核里的含义不同。整缓冲对传 B*C_dst*HW，部分写对传 B*count*HW。传错会线程不足或越界（越界靠守护 return 兜住），表现为输出残缺。

### 3.3 缓冲绑定

| 槽位 | 内容 |
|---|---|
| [0] | src（源缓冲） |
| [1] | dst（目标缓冲） |

全部按 `storage_buffer` 绑定。fp16 变体中两个缓冲都是 packed half 存储。

### 3.4 线程模型

| 内核对 | 每线程负责 | dispatch 长度 |
|---|---|---|
| `k_channel_slice_*` | 一个目标元素（含清零） | B * C_dst * HW |
| `k_channel_slice_into_*` | 一个切片元素 | B * count * HW |

工作组大小统一 256（GLSL `local_size_x = 256`，HLSL `[numthreads(256, 1, 1)]`）。

## 4. API 参考

### 4.1 k_channel_slice_glsl / k_channel_slice_hlsl

```cpp
inline const char* k_channel_slice_glsl = R"( ... )";
inline const char* k_channel_slice_hlsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 入口 | GLSL `main` + `gl_GlobalInvocationID.x`；HLSL `main(uint3 DTid : SV_DispatchThreadID)` |
| 目标索引分解 | `s = idx % HW`、`c_dst = (idx / HW) % C_dst`、`b = idx / (C_dst*HW)` |
| 区间判定 | `c_lo = dst_off`，`c_hi = c_lo + count`；`c_dst` 在 [c_lo, c_hi) 内拷贝，之外写 0 |
| 源下标 | `b * C_src * HW + (src_off + c) * HW + s`，其中 `c = c_dst - dst_off` |

处理流程（与实现一致）：

1. 越界守护：`gid >= total` 的线程 return。
2. 把目标线性下标 idx 分解为 (b, c_dst, s)。
3. 判定 c_dst 是否落在切片区间 [dst_off, dst_off+count)。
4. 区间外：`dst[idx] = 0.0` 后 return。
5. 区间内：算源下标 `src_idx = b*C_src*HW + (src_off + c)*HW + s`，`dst[idx] = src[src_idx]`。

### 4.2 k_channel_slice_into_glsl / k_channel_slice_into_hlsl

```cpp
inline const char* k_channel_slice_into_glsl = R"( ... )";
inline const char* k_channel_slice_into_hlsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 写入区索引分解 | `s = idx % HW`、`c = (idx / HW) % count`（相对通道）、`b = idx / (count*HW)` |
| 源下标 | `b * C_src * HW + (src_off + c) * HW + s` |
| 目标下标 | `b * C_dst * HW + (dst_off + c) * HW + s` |
| 区间外 | 不参与、不置零、保留 dst 原值 |

处理流程：

1. 越界守护：`gid >= total`（total = B*count*HW）的线程 return。
2. 把写入区下标分解为 (b, c, s)，c 是相对切片通道。
3. 算 src_idx 与 dst_idx。
4. `dst[dst_idx] = src[src_idx]`，只写这一段。

### 4.3 fp16 变体

```cpp
inline const char* k_channel_slice_fp16_glsl = R"( ... )";
inline const char* k_channel_slice_fp16_hlsl = R"( ... )";
inline const char* k_channel_slice_into_fp16_glsl = R"( ... )";
inline const char* k_channel_slice_into_fp16_hlsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 语义 | 索引与区间判定与 fp32 版逐 token 相同，纯搬运半字 |
| 读 | `load_src(i)` 按奇偶解 half（GLSL `unpackHalf2x16`，HLSL `f16tof32`） |
| 写 | `store_dst(i, v)` 按半字原子写回（GLSL `atomicAnd/Or`，HLSL `InterlockedAnd/Or`） |
| 清零 | 整缓冲变体的区间外写 0，等价于打包 +0 的 half |

## 5. 行为详解

### 5.1 两对内核的语义对照

| 项 | `k_channel_slice_*` | `k_channel_slice_into_*` |
|---|---|---|
| 目标缓冲归属 | 内核独占，输出即目标 | 调用方持有，目标更宽 |
| 区间外通道 | 显式写 0.0 | 不写，保留原值 |
| total 含义 | B * C_dst * HW | B * count * HW |
| C_dst 作用 | 参与线程分解 | 只参与 dst 步长 |
| 典型调用 | `forward_device` | `copy_into_gpu`（C2f 组装） |

> ⚠️ 用整缓冲内核做部分写会把相邻分块清零，用部分写内核开新缓冲会留下未定义区间。选错内核不报错，结果直接错位，选型对照见上表。

### 5.2 守护分支

| 失败点 | 条件 | 行为 |
|---|---|---|
| 越界守护 | `gid >= total` | return，其余元素不写 |

内核不校验 count、offset 与 C_src 的一致性。宿主 `channel_slice_operator.cpp` 在 total 为 0 时提前报 `invalid_argument` "ChannelSlice: 元素总数为 0"，其余几何错误未逐项拦截，见 [../../README.md](../../README.md) 的待确认清单。

### 5.3 整缓冲清零语义

| 风险 | 现状 |
|---|---|
| GL 新缓冲 | `glBufferData(..., nullptr, ...)` 不保证清零 |
| DX12 新缓冲 | DEFAULT-heap UAV 不保证清零 |
| 训练循环 | 缓冲反复释放/重分配，驱动复用脏块 |
| CPU 对照 | CPU 路径显式零填充 |

区间外写 0 让 GPU 结果与 CPU 路径逐元素等价。fp16 变体写 +0 的 half，数值同为 0。

### 5.4 fp16 语义

| 项 | 约定 |
|---|---|
| 字内排布 | 偶下标元素在低半字，奇下标在高半字，见 [../../core/fp16.md](../../core/fp16.md) |
| 数值 | 纯搬运，读端解包、写端打包，无运算 |
| 写回 | 相邻元素共享 `uint` 字，按半字原子 And/Or |

### 5.5 平台差异

| 项 | GLSL | HLSL |
|---|---|---|
| 入口 | `main`，`gl_GlobalInvocationID.x` | `[numthreads(256,1,1)]`，`SV_DispatchThreadID.x` |
| 缓冲声明 | `layout(std430, binding=N) buffer` | `RWStructuredBuffer : register(uN)` |
| 常量传递 | `uniform int push_constant_1_N` | cbuffer `register(b0)` |
| cbuffer 名 | 无 | 整缓冲 `ChannelSliceParams`，部分写 `ChannelSliceIntoParams` |
| half 函数 | `unpackHalf2x16` / `packHalf2x16` | `f16tof32` / `f32tof16` |

## 6. 完整示例

整缓冲路径照 `channel_slice_operator.cpp` 的 `forward_device` 真实代码写。示例未在本环境编译，属源码推导。

```cpp
#include "AI/neural_network/gpu/shaders/channel_slice_shader.h"
#include "AI/neural_network/gpu/shaders/fp16_select.h"

namespace sh = AI::neural_network::gpu::shaders;

// ① 线程总数 = B * C_dst * HW（整缓冲覆盖）
const size_t total = B * C_dst * HW;

// ② 选变体
const auto pick = sh::pick_shader(
    sh::k_channel_slice_glsl,
    sh::k_channel_slice_fp16_glsl,
    sh::k_channel_slice_hlsl,
    sh::k_channel_slice_fp16_hlsl,
    "channel_slice",
    is_dx12, gpu_in.dtype());

// ③ 填配置：8 个 int push_constants
rhi::compute_shader_config cfg;
cfg.shader_source = pick.source;
cfg.name = pick.name;
cfg.entry_point = "main";
cfg.local_size_x = 256;
cfg.push_constants = {
    B, C_src, C_dst, HW,
    src_off, dst_off, count,
    total   // 整缓冲对 = B*C_dst*HW
};

// ④ 绑定：[0]=src，[1]=dst
std::vector<rhi::descriptor_binding> bindings = {
    {0, rhi::descriptor_type::storage_buffer, 1, 0},
    {1, rhi::descriptor_type::storage_buffer, 1, 0}
};
disp->set_shader(cfg);
disp->create_and_bind_descriptor_set(bindings);
disp->bind_buffer(0, &gpu_in.buffer(), rhi::descriptor_type::storage_buffer);
disp->bind_buffer(1, &out.buffer(), rhi::descriptor_type::storage_buffer);

// ⑤ dispatch
auto dr = disp->dispatch_global(total, 1, 1);
```

部分写路径（`copy_into_gpu`）只改三处：内核常量换成 `k_channel_slice_into_*`、缓存名换 "channel_slice_into"、`total` 换成 `B * count * HW`。

宿主侧失败包装："ChannelSlice 着色器设置失败"、"ChannelSlice 调度失败: "（整缓冲路径）与 "ChannelSlice::copy_into_gpu 着色器设置失败"、"ChannelSlice::copy_into_gpu 调度失败: "（部分写路径），均为 `internal_error`。

预期输出：无控制台输出。目标缓冲切片区间为源数据，其余位置为 0（整缓冲路径）或保持原值（部分写路径）。

## 7. 常见问题

**Q：给 C2f 的 cat 输出做逐段填充该用哪对内核？**

用 `k_channel_slice_into_*`。目标缓冲由调用方一次性分配、逐段写入，区间外必须保留原值。用整缓冲内核会把已填好的相邻分块清零，见 [§5.1](#51-两对内核的语义对照)。

**Q：为什么开新输出缓冲时区间外必须写 0？**

GPU 新分配的缓冲内容未定义，训练里反复重分配还会拿到脏块。显式写 0 保证与 CPU 路径的零填充逐元素等价，见 [§5.3](#53-整缓冲清零语义)。

**Q：部分写内核的 C_dst 从哪来？**

由调用方按目标缓冲的真实布局给。它不参与线程分解，只参与 `dst_idx` 的步长计算；传错会让写入位置漂移，内核不校验。

**Q：fp16 变体的清零值是什么？**

打包后的 +0 half，数值上是 0。区间判定与索引逻辑与 fp32 版逐 token 相同。

## T14：融合拆分的 packed half 变体

`k_channel_split_fused_fp16_hlsl` 与 `k_channel_split_fused_hlsl` 同一映射、同一 push_constants：
只把 src/dst0..dst7 从 float 换成 packed half（半字原子写回）。half→float→half 往返精确，
故与 fp32/路线 A 的逐段拆分逐位一致（纯搬运，无算术）。name 不含 `_fp16_native`（无 float16_t，
无需 DXC）。由 `c2f_operator` 在 `DX12 && dtype==fp16` 时直接选源；门控需同时满足
`MYLIB_V3_C2F_BWD_SLICE_FIXED != "0"`、`MYLIB_V3_FP16_C2F_SLICE_FUSED != "0"`（T14 修复轮新增的
fp16 独立开关，缺省开（3 次 13-epoch 同窗配对中位 −1.7%、2/3 on 更快）；见 train.md §13.24.1）；GL fp16 仍走回退逐段路径；
任一校验/调度失败回退逐段 `copy_into_gpu`。**本变体是纯搬运，不是 native half 计算**；命名与
文档口径一致。
