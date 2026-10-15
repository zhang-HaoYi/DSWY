# pooling_shader 开发手册

> 模块文件：include/AI/neural_network/gpu/shaders/pooling_shader.h（header-only，内核以 `inline const char*` 字符串常量内联在头文件中，无对应 .cpp）
> 职责：提供 MaxPool/AvgPool 的 GPU 前向快路径（2x2 快核与通用核）与反向快路径（gather 式 maxpool/avgpool，无原子）。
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

| 内核族 | 语义 | 适用 |
|---|---|---|
| `k_pooling_2x2_*` | 固定 2x2 窗口、stride 2、无 padding | 快路径 |
| `k_pooling_general_*` | 任意 K×K 窗口、任意 stride/padding | 通用前向，Max/Avg 共用 |
| `k_maxpool_backward_*` | gather 式 MaxPool 反向 | 每输入一线程判 first-max |
| `k_avgpool_backward_*` | gather 式 AvgPool 反向 | 每输入一线程累加 dy/count |

宿主侧 `src/AI/neural_network/operators/pooling_operator.cpp` 按配置分流：2x2/s=2/p=0 走快核，其余配置走通用核（mode=0 为 MaxPool，mode=1 为 AvgPool）。输入按 [B,C,H,W] 展平，输出 [B,C,OH,OW]。

| 边界对象 | 本模块负责 | 对方负责 |
|---|---|---|
| `pooling_operator.cpp` | 提供四族内核与窗口映射公式 | 分流快核/通用核、缓存前向输入、填常量、dispatch |
| CPU 池化 | 保持零有效元素窗口、first-max 语义一致 | 参考实现 |
| fp16 存储层 | 读端解包、写端原子打包、归约 float | dtype 选择 |

设计要点：

1. 前向每输出元素一线程，反向每输入元素一线程 gather，全程无原子、无 CAS。
2. 零有效元素窗口有明确语义：Max 输出 0.0，Avg 输出 0.0（不是 NaN），与 CPU 参考逐项对齐。
3. MaxPool 反向按 first-max 归属梯度：严格 `>` 比较、首个命中位置获胜（ties 归扫描到的第一个位置），与 CPU `val > max_val` 的扫描语义逐位一致。
4. 反向输出每线程独写，无需预置零；fp16 变体的 dx 写端才落 half，累加全程 float。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/gpu/shaders/pooling_shader.h"
```

头文件内部引入树：

```text
pooling_shader.h
└── #include <string>  → 标准库（内核常量为 `inline const char*`）
```

| 项 | 说明 |
|---|---|
| 命名空间 | `AI::neural_network::gpu::shaders` |
| 编译要求 | C++17（`inline` 变量） |
| 链接目标 | 无。纯常量头 |
| 运行时依赖 | 内核由 compute/rhi 层编译执行，见 [../../compute/compute_context.md](../../compute/compute_context.md) |
| 平台头 | 无。独立成文件，不写入弃用文件 `rhi/compute_shader.h`（GPU spec 1.5） |

## 3. 类型定义

### 3.1 内核常量

| 内核族 | fp32 GLSL | fp32 HLSL | fp16 GLSL | fp16 HLSL |
|---|---|---|---|---|
| 2x2 前向 | `k_pooling_2x2_glsl` | `k_pooling_2x2_hlsl` | `k_pooling_2x2_fp16_glsl` | `k_pooling_2x2_fp16_hlsl` |
| 通用前向 | `k_pooling_general_glsl` | `k_pooling_general_hlsl` | `k_pooling_general_fp16_glsl` | `k_pooling_general_fp16_hlsl` |
| MaxPool 反向 | `k_maxpool_backward_glsl` | `k_maxpool_backward_hlsl` | `k_maxpool_backward_fp16_glsl` | `k_maxpool_backward_fp16_hlsl` |
| AvgPool 反向 | `k_avgpool_backward_glsl` | `k_avgpool_backward_hlsl` | `k_avgpool_backward_fp16_glsl` | `k_avgpool_backward_fp16_hlsl` |

### 3.2 push_constants 槽位

| 槽位 | 2x2 前向 | 通用前向 | 反向（两族相同） |
|---|---|---|---|
| [0] | in_h | in_h | in_h |
| [1] | in_w | in_w | in_w |
| [2] | out_c（B*C） | out_c | out_c |
| [3] | mode（0=Max 1=Avg） | mode | kernel_size |
| [4] | 无 | kernel_size | stride |
| [5] | 无 | stride | padding |
| [6] | 无 | padding | out_h |
| [7] | 无 | out_h | out_w |
| [8] | 无 | out_w | 无 |

> ⚠️ 2x2 核的 [3] 是 mode，反向核的 [3] 是 kernel_size。槽位同名不同义，按内核族打包，混用不报错但结果错。

HLSL cbuffer 名：`Pooling2x2Params`、`PoolingGeneralParams`（12 int，尾部占位）、`MaxPoolBackwardParams`、`AvgPoolBackwardParams`。

### 3.3 缓冲绑定

| 内核族 | [0] | [1] | [2] | [3] |
|---|---|---|---|---|
| 2x2 / 通用前向 | input x | output y | 无 | 无 |
| MaxPool 反向 | grad_output dy | input x（原始输入） | forward_output y | grad_input dx |
| AvgPool 反向 | grad_output dy | grad_input dx | 无 | 无 |

MaxPool 反向的 [2] 保留宿主绑定布局兼容，核内 first-max 由 x 扫描得出，不读 y。dx 每线程独写，无需预置零。

### 3.4 线程模型

| 内核族 | 每线程负责 | dispatch 长度 |
|---|---|---|
| 前向（两族） | 一个输出元素 | out_c * OH * OW |
| 反向（两族） | 一个输入元素 | out_c * in_h * in_w |

工作组大小统一 256（GLSL `local_size_x = 256`，HLSL `[numthreads(256, 1, 1)]`）。

## 4. API 参考

### 4.1 k_pooling_2x2（4 个变体）

```cpp
inline const char* k_pooling_2x2_glsl = R"( ... )";
inline const char* k_pooling_2x2_hlsl = R"( ... )";
inline const char* k_pooling_2x2_fp16_glsl = R"( ... )";
inline const char* k_pooling_2x2_fp16_hlsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 适用 | kernel=2、stride=2、无 padding，H/W 为偶数 |
| 输出几何 | out_h = H/2，out_w = W/2 |
| 窗口 | 输出 (oh, ow) 对应输入 (2oh, 2ow) 起的 2x2 邻域 |
| Max | 四者取最大 |
| Avg | 四者和乘 0.25（窗口恒 4 个有效元素） |
| 守护 | `total >= out_c*out_h*out_w` 时 return |

处理流程（与实现一致）：

1. 越界守护后把输出展平索引解为 (ic, oh, ow)。
2. 算窗口左上角基址 `base = ic*h*w + (oh*2)*w + ow*2`。
3. 读 v00、v01、v10、v11 四个元素。
4. mode=0 取最大，否则取均值，写 `y[total]`。

### 4.2 k_pooling_general（4 个变体）

```cpp
inline const char* k_pooling_general_glsl = R"( ... )";
inline const char* k_pooling_general_hlsl = R"( ... )";
inline const char* k_pooling_general_fp16_glsl = R"( ... )";
inline const char* k_pooling_general_fp16_hlsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 适用 | 任意 K×K 窗口、stride S、padding P（零填充） |
| 窗口坐标 | `in_row = oh*S - P + kh`，`in_col = ow*S - P + kw`，越界跳过 |
| Max | 严格 `>` 更新，初值 -FLT_MAX；零有效元素输出 0.0 |
| Avg | 只累加有效元素，count 为 0 时输出 0.0 |
| 守护 | `total >= out_c*out_h*out_w` 时 return |

处理流程：

1. 越界守护后解出 (ic, oh, ow)，算通道基址。
2. Max 分支：扫 K×K 窗口，越界跳过，`val > max_val` 时更新；写 `found ? max_val : 0.0`。
3. Avg 分支：同法扫窗口累加 sum 与 count，写 `count > 0 ? sum/count : 0.0`。

> ⚠️ 源码注释里有一句"2D dispatch（OW, OH）"是历史遗留，代码按一维展平索引 dispatch（`dispatch_global(out_elements, 1, 1)`），以代码为准。

### 4.3 k_maxpool_backward（4 个变体）

```cpp
inline const char* k_maxpool_backward_glsl = R"( ... )";
inline const char* k_maxpool_backward_hlsl = R"( ... )";
inline const char* k_maxpool_backward_fp16_glsl = R"( ... )";
inline const char* k_maxpool_backward_fp16_hlsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 模式 | gather，每输入一线程，无原子 |
| 覆盖窗口 | `oh ∈ [floor((ih+P-K)/S)+1, floor((ih+P)/S)]` 夹到 [0, OH)，ow 同理 |
| first-max | 对每个覆盖窗口重扫 K×K 找最大值位置，仅当 (best_r, best_c) 等于本输入位置时累加 dy |
| ties | 严格 `>`，首个扫描到的命中位置获胜 |
| 零有效元素窗口 | 跳过（CPU 不写 argmax） |
| 守护 | `total >= out_c*in_h*in_w` 时 return |

处理流程：

1. 越界守护后解出 (ic, in_row, in_col)。
2. 按公式算覆盖窗口范围 [oh_lo, oh_hi]×[ow_lo, ow_hi]。
3. 对每个窗口做 first-max 扫描，命中本输入位置时 `sum += dy[out_idx]`。
4. 写 `dx[total] = sum`（每线程独写，无需预置零）。

### 4.4 k_avgpool_backward（4 个变体）

```cpp
inline const char* k_avgpool_backward_glsl = R"( ... )";
inline const char* k_avgpool_backward_hlsl = R"( ... )";
inline const char* k_avgpool_backward_fp16_glsl = R"( ... )";
inline const char* k_avgpool_backward_fp16_hlsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 模式 | gather，每输入一线程，`sum += dy[out] / count[out]` |
| count | 每个窗口的有效元素数（越界不计） |
| count=0 | 跳过该窗口 |
| 守护 | `total >= out_c*in_h*in_w` 时 return |

处理流程：越界守护后算覆盖窗口范围，对每个窗口统计有效元素数 count，count>0 时累加 `dy[out_idx]/count`，写 dx。

## 5. 行为详解

### 5.1 零有效元素窗口语义

| 场景 | 行为 | 依据 |
|---|---|---|
| Max 前向，窗口无有效元素 | 输出 0.0 | CPU `MaxPoolOperator::forward` 的 `max_idx == SIZE_MAX` 分支 |
| Avg 前向，窗口无有效元素 | 输出 0.0 | CPU 的 `(count > 0) ? ... : 0.0`；原式 `sum/count` 是 0/0 = NaN |
| Max 反向，窗口无有效元素 | 跳过 | CPU 不写 argmax（SIZE_MAX） |

> ⚠️ padding ≥ kernel_size 时会出现零有效元素窗口。Avg 的 0/0 分支在生产链可达（AvgPool 走通用核），Max 分支自 P4 起也可达（MaxPool 非 2x2 配置走通用核，SPPF 池化为 (k, 1, k/2)），GL/DX12 均有用例覆盖。

### 5.2 first-max 与 ties

| 项 | 约定 |
|---|---|
| 比较 | 严格 `>`，等于不更新 |
| 扫描序 | kh 外层、kw 内层 |
| ties | 归扫描到的第一个位置，后续并列值不改 best |
| 对齐 | 与 CPU forward 的 `val > max_val`（初值 -FLT_MAX）逐位同语义 |

### 5.3 守护分支

| 失败点 | 条件 | 行为 |
|---|---|---|
| 2x2/通用前向越界 | `total >= out_c*out_h*out_w` | 线程 return |
| 反向越界 | `total >= out_c*in_h*in_w` | 线程 return |

宿主侧失败包装（`pooling_operator.cpp`）：GPU 上下文缺失报 `unavailable` "GPU 上下文不可用"；形状与元素数不符报 `internal_error` "输入元素数与形状不匹配"；着色器与调度失败报 `internal_error`，消息形如 "<op_name>: 设置池化着色器失败"、"设置通用池化着色器失败"、"MaxPool backward GPU 调度失败"。

### 5.4 反向 gather 化的来历（存史）

反向核最初是"散射 + CAS 原子加"（每输出线程找 first-match 后原子加 dy）。真机 RTX 5060 + fxc/cs_5_1 上 CAS 重试环出现精确 2× 的梯度翻倍（缺陷代号 D5，根因收窄为 `out original` 首次成功误判）。现行实现是方向 A：改成 gather、彻底去掉原子，累加顺序为窗口 (oh, ow) 字典序，与 CPU 反向的双层循环同序。门禁 `pooling_gpu_backward_trusted_on_active_backend` 已改恒真。文件内的历史取证只解释改法由来，不代表现役缺陷。

### 5.5 fp16 语义

| 项 | 约定 |
|---|---|
| 存储 | packed half，见 [../../core/fp16.md](../../core/fp16.md) |
| Avg 归约 | 窗口求和与除法全程 float |
| Max 比较 | 读入即转 float，严格 `>` 在 float 域做 |
| 反向累加 | sum 恒 float，dx 写端才落 half（原子半字写） |
| 线程映射 | 与 fp32 版逐位一致，push_constants 相同 |
| 缓存命名 | `cfg.name` 带 `_fp16` 后缀，OFF 轨不选中 |

### 5.6 平台差异

| 项 | GLSL | HLSL |
|---|---|---|
| 入口 | `main`，`gl_GlobalInvocationID.x` | `[numthreads(256,1,1)]`，`SV_DispatchThreadID.x` |
| 缓冲声明 | `layout(std430, binding=N) buffer` | `RWStructuredBuffer : register(uN)` |
| cbuffer | 无 | 按族命名，尾部对齐占位 |
| half 函数 | `unpackHalf2x16` / `packHalf2x16` | `f16tof32` / `f32tof16` |
| 数值 | 两后端算式逐 token 对应 | 同左 |

## 6. 完整示例

2x2 前向照 `src/AI/neural_network/operators/pooling_operator.cpp` 的真实代码写。示例未在本环境编译，属源码推导。

```cpp
#include "AI/neural_network/gpu/shaders/pooling_shader.h"
#include "AI/neural_network/gpu/shaders/fp16_select.h"

namespace sh = AI::neural_network::gpu::shaders;

// ① 选变体：缓存名按 mode 区分
const auto pick = sh::pick_shader(
    sh::k_pooling_2x2_glsl, sh::k_pooling_2x2_fp16_glsl,
    sh::k_pooling_2x2_hlsl, sh::k_pooling_2x2_fp16_hlsl,
    (mode == 0u) ? "max_pool_2x2" : "avg_pool_2x2",
    is_dx12, input.dtype());

// ② 填配置：2x2 快核 4 个槽位
rhi::compute_shader_config cfg;
cfg.shader_source = pick.source;
cfg.name = pick.name;
cfg.entry_point = "main";
cfg.local_size_x = 256;
cfg.push_constants = {
    in_h,   // [0]
    in_w,   // [1]
    out_c,  // [2] B*C
    mode    // [3] 0=Max 1=Avg
};

// ③ 绑定：[0]=x，[1]=y
std::vector<rhi::descriptor_binding> bindings = {
    {0, rhi::descriptor_type::storage_buffer, 1, 0},
    {1, rhi::descriptor_type::storage_buffer, 1, 0}
};
disp->set_shader(cfg);
disp->create_and_bind_descriptor_set(bindings);
disp->bind_buffer(0, &input.buffer(), rhi::descriptor_type::storage_buffer);
disp->bind_buffer(1, &out.buffer(), rhi::descriptor_type::storage_buffer);

// ④ dispatch
auto dr = disp->dispatch_global(out_elements, 1, 1);
```

通用前向换成 `k_pooling_general_*` 并补 5 个槽位（kernel_size、stride、padding、out_h、out_w）。反向换成 `k_maxpool_backward_*` 或 `k_avgpool_backward_*`，8 个槽位按 [§3.2](#32-push_constants-槽位)，dispatch 长度为 `out_c * in_h * in_w`。

预期输出：无控制台输出。输出缓冲为池化结果，形状 (B, C, OH, OW)。

## 7. 常见问题

**Q：反向为什么不用原子加？**

每输入元素固定一个线程，主动 gather 所有覆盖窗口的贡献后独写一次 dx，没有两个线程写同一位置。这也修掉了旧散射+CAS 路径在 DX12 上的梯度翻倍问题，见 [§5.4](#54-反向-gather-化的来历存史)。

**Q：MaxPool 反向的 dy 怎么归属？**

归 first-max 位置：每个覆盖窗口内重新扫描找最大值，只有 (best_r, best_c) 等于本输入位置才累加该窗口的 dy。并列最大值归扫描到的第一个位置，与 CPU 一致，见 [§5.2](#52-first-max-与-ties)。

**Q：padding 调到比 kernel 还大会怎样？**

窗口内没有有效元素。Avg 前向输出 0.0（不是 NaN），Max 前向输出 0.0，反向跳过该窗口，见 [§5.1](#51-零有效元素窗口语义)。

**Q：MaxPool 反向绑定里的 forward_output 用到了吗？**

没用到，保留它只为兼容宿主绑定布局。first-max 由原始输入扫描得出，绑错 [2] 不影响结果，但 [1] 必须是前向的原始输入。
