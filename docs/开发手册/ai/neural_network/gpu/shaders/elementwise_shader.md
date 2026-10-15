# elementwise_shader 开发手册

> 模块文件：include/AI/neural_network/gpu/shaders/elementwise_shader.h（header-only，内核以 `inline const char*` 字符串常量内联在头文件中，无对应 .cpp）
> 职责：提供逐元素运算的 GPU 计算着色器，覆盖四选一激活（ReLU/Sigmoid/Tanh/LeakyReLU）与 SiLU 的前向和反向，各配 GLSL/HLSL 与 fp32/fp16 变体。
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

本模块提供 16 个内核常量：激活前向/反向与 SiLU 前向/反向，各乘 GLSL/HLSL、fp32/fp16。消费方为 `src/AI/neural_network/operators/silu_operator.cpp`、`activation_operator.cpp` 与 `elementwise_add_operator.cpp`。

| 边界对象 | 本模块负责 | 对方负责 |
|---|---|---|
| `silu_operator.cpp` / `activation_operator.cpp` | 提供内核源码与激活类型编码 | 缓存前向输入、填常量、绑缓冲、dispatch |
| fp16 存储层 | 读端解包、写端原子打包 | dtype 选择与下载收口 |
| [./fp16_select.md](./fp16_select.md) | 暴露 16 个常量供 `pick_shader` 选取 | 按后端与 dtype 选变体 |

设计要点：

1. 每元素一线程，前向读一个元素写一个元素，反向读两个元素写一个元素。逐点算子没有归约，fp16 变体读入转 float 做点算，写端落一次 half。
2. 反向需要前向输入 x 做导数项，绑定里固定放 cached_input，调用方负责保留。
3. SiLU 独立成组，不走激活类型编码。激活组用 push[1] 选 0..3，SiLU 组只读 push[0]。
4. 内核独立于弃用文件 `rhi/compute_shader.h`（GPU spec 1.5），HLSL 后补以按后端最优实现。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/gpu/shaders/elementwise_shader.h"
```

头文件内部引入树：

```text
elementwise_shader.h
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

| 计算组 | 前向常量 | 反向常量 |
|---|---|---|
| 激活 fp32 GLSL | `k_elementwise_activation_glsl` | `k_elementwise_activation_backward_glsl` |
| 激活 fp32 HLSL | `k_elementwise_activation_hlsl` | `k_elementwise_activation_backward_hlsl` |
| 激活 fp16 GLSL | `k_elementwise_activation_fp16_glsl` | `k_elementwise_activation_backward_fp16_glsl` |
| 激活 fp16 HLSL | `k_elementwise_activation_fp16_hlsl` | `k_elementwise_activation_backward_fp16_hlsl` |
| SiLU fp32 GLSL | `k_elementwise_silu_forward_glsl` | `k_elementwise_silu_backward_glsl` |
| SiLU fp32 HLSL | `k_elementwise_silu_forward_hlsl` | `k_elementwise_silu_backward_hlsl` |
| SiLU fp16 GLSL | `k_elementwise_silu_forward_fp16_glsl` | `k_elementwise_silu_backward_fp16_glsl` |
| SiLU fp16 HLSL | `k_elementwise_silu_forward_fp16_hlsl` | `k_elementwise_silu_backward_fp16_hlsl` |

### 3.2 激活类型编码

push_constants 槽位 [1] 的取值，四个激活内核共用。

| 取值 | 激活 | 前向公式 | 反向导数 |
|---|---|---|---|
| 0 | ReLU | `v > 0 ? v : 0` | `v > 0 ? 1 : 0` |
| 1 | Sigmoid | `1 / (1 + exp(-v))` | `s * (1 - s)`，s 为 sigmoid(v) |
| 2 | Tanh | `tanh(v)` | `1 - t*t`，t 为 tanh(v) |
| 3 | LeakyReLU | `v > 0 ? v : 0.01*v` | `v > 0 ? 1 : 0.01` |
| 其他 | 落入 else 分支 | 同 LeakyReLU | 同 LeakyReLU |

> ⚠️ 内核用 if/else 链分派，0、1、2 之外的所有取值都落到 LeakyReLU 分支，包括负数。传错 act 不报错，得到的是一张 LeakyReLU 结果。

### 3.3 push_constants 槽位

| 槽位 | 激活组 | SiLU 组 | 取值约束 |
|---|---|---|---|
| [0] | n，元素总数 | n，元素总数 | ≥ 0 |
| [1] | act，激活类型 | 不读 | 语义见 [§3.2](#32-激活类型编码) |

HLSL 侧 cbuffer 统一声明 4 个 int，槽位 [1..3] 是对齐占位（SiLU 组连 [1] 也是占位），核内不读。GLSL 侧只声明用到的 uniform。宿主可以只传实际用到的槽位，SiLU 前向的 `cfg.push_constants` 就只有一个元素。

| cbuffer 名（HLSL） | 使用内核 |
|---|---|
| `ActivationForwardParams` | 激活前向 |
| `ActivationBackwardParams` | 激活反向 |
| `SiLUForwardParams` | SiLU 前向 |
| `SiLUBackwardParams` | SiLU 反向 |

### 3.4 缓冲绑定

| 内核组 | [0] | [1] | [2] |
|---|---|---|---|
| 前向（激活 / SiLU） | 输入 x | 输出 y | 无 |
| 反向（激活 / SiLU） | cached_input（前向输入 x） | grad_output（dy） | grad_input（dx） |

全部按 `storage_buffer` 绑定。fp16 变体中缓冲为 packed half 存储。

### 3.5 线程模型

| 项 | 取值 |
|---|---|
| 工作组大小 | 256（GLSL `local_size_x = 256`，HLSL `[numthreads(256, 1, 1)]`） |
| dispatch 长度 | 元素总数 n，一维 |
| 线程到元素 | 每线程处理一个元素下标 i |

## 4. API 参考

### 4.1 激活前向（4 个变体）

```cpp
inline const char* k_elementwise_activation_glsl = R"( ... )";
inline const char* k_elementwise_activation_hlsl = R"( ... )";
inline const char* k_elementwise_activation_fp16_glsl = R"( ... )";
inline const char* k_elementwise_activation_fp16_hlsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 公式 | `y[i] = f(x[i])`，f 由 push[1] 决定，见 [§3.2](#32-激活类型编码) |
| 守护 | `i >= n` 的线程 return |
| fp16 差异 | `load_x(i)` 解包、`store_y(i, v)` 原子半字写 |

处理流程（与实现一致）：

1. 越界守护：`i >= n` 的线程 return。
2. 读 `v = x[i]`。
3. 按 push[1] 分派：0 走 ReLU，1 走 Sigmoid，2 走 Tanh，其余走 LeakyReLU。
4. 写 `y[i]`。

### 4.2 激活反向（4 个变体）

```cpp
inline const char* k_elementwise_activation_backward_glsl = R"( ... )";
inline const char* k_elementwise_activation_backward_hlsl = R"( ... )";
inline const char* k_elementwise_activation_backward_fp16_glsl = R"( ... )";
inline const char* k_elementwise_activation_backward_fp16_hlsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 公式 | `dx[i] = dy[i] * f'(x[i])`，导数用前向输入 x 计算 |
| 守护 | `i >= n` 的线程 return |
| 依赖 | 内核读 cached_input，调用方必须提供前向输入 |
| fp16 差异 | 读端解包 x 与 dy，`store_dx` 原子半字写 |

处理流程：越界守护后读 `v = x[i]`、`g = dy[i]`，按 push[1] 算导数 d，写 `dx[i] = g * d`。

### 4.3 SiLU 前向（4 个变体）

```cpp
inline const char* k_elementwise_silu_forward_glsl = R"( ... )";
inline const char* k_elementwise_silu_forward_hlsl = R"( ... )";
inline const char* k_elementwise_silu_forward_fp16_glsl = R"( ... )";
inline const char* k_elementwise_silu_forward_fp16_hlsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 公式 | `y[i] = x[i] * sigmoid(x[i])` |
| push_constants | 只用 [0] = n |
| 守护 | `i >= n` 的线程 return |

处理流程：越界守护后读 v，`sig = 1/(1+exp(-v))`，写 `y[i] = v * sig`。

### 4.4 SiLU 反向（4 个变体）

```cpp
inline const char* k_elementwise_silu_backward_glsl = R"( ... )";
inline const char* k_elementwise_silu_backward_hlsl = R"( ... )";
inline const char* k_elementwise_silu_backward_fp16_glsl = R"( ... )";
inline const char* k_elementwise_silu_backward_fp16_hlsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 公式 | `dx[i] = dy[i] * (sig + v*sig*(1-sig))`，sig 为 sigmoid(v) |
| push_constants | 只用 [0] = n |
| 依赖 | 读 cached_input 算导数 |

处理流程：越界守护后读 v 与 dy[i]，算 `d = sig + v*sig*(1-sig)`，写 `dx[i]`。

## 5. 行为详解

### 5.1 守护分支

| 失败点 | 条件 | 行为 |
|---|---|---|
| 越界守护 | `i >= n` | return，输出不写 |

内核不校验 n 与缓冲真实长度是否一致，也不校验 act 取值。几何与参数合法性由宿主负责。

### 5.2 反向对前向输入的依赖

| 项 | 说明 |
|---|---|
| 为什么需要 x | 激活与 SiLU 的导数都是关于前向输入的函数 |
| 缓冲来源 | 调用方缓存的前向输入（cached_input） |
| 缺失后果 | 绑错缓冲时数值直接错，内核无从检测 |

### 5.3 fp16 语义

| 项 | 约定 |
|---|---|
| 字内排布 | 偶下标元素在低半字，奇下标在高半字，见 [../../core/fp16.md](../../core/fp16.md) |
| 计算域 | 读入转 float 做点算，无归约无累加误差 |
| 写回 | `store_y` / `store_dx` 按半字原子 And/Or |
| 缓存命名 | fp16 变体的 `cfg.name` 带独立 `_fp16` 后缀，OFF 轨不选中 |

### 5.4 平台差异

| 项 | GLSL | HLSL |
|---|---|---|
| 入口 | `main`，`gl_GlobalInvocationID.x` | `[numthreads(256,1,1)]`，`SV_DispatchThreadID.x` |
| 缓冲声明 | `layout(std430, binding=N) buffer` | `RWStructuredBuffer : register(uN)` |
| 常量声明 | 只声明用到的 uniform | cbuffer 固定 4 个 int，多余槽位为对齐占位 |
| half 函数 | `unpackHalf2x16` / `packHalf2x16` | `f16tof32` / `f32tof16`（SM4+ 内建） |
| 数值 | 两后端算式逐字对应 | 同左 |

## 6. 完整示例

SiLU 前向调用序列照 `src/AI/neural_network/operators/silu_operator.cpp` 的真实代码写。示例未在本环境编译，属源码推导。

```cpp
#include "AI/neural_network/gpu/shaders/elementwise_shader.h"
#include "AI/neural_network/gpu/shaders/fp16_select.h"

namespace sh = AI::neural_network::gpu::shaders;

// ① 选变体：DX12 走 HLSL，dtype 决定 fp32/fp16
const auto pick = sh::pick_shader(
    sh::k_elementwise_silu_forward_glsl,
    sh::k_elementwise_silu_forward_fp16_glsl,
    sh::k_elementwise_silu_forward_hlsl,
    sh::k_elementwise_silu_forward_fp16_hlsl,
    "silu_forward",
    is_dx12, input.dtype());

// ② 填配置：SiLU 只用 [0] = n
rhi::compute_shader_config cfg;
cfg.shader_source = pick.source;
cfg.name = pick.name;
cfg.entry_point = "main";
cfg.local_size_x = 256;
cfg.push_constants = { static_cast<uint32_t>(input.element_count()) };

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
auto dr = disp->dispatch_global(input.element_count(), 1, 1);
```

激活前向只改三处：内核常量换 `k_elementwise_activation_*`，`cfg.push_constants` 加第二个元素放 act 类型，缓存名换 "activation_forward"。反向路径绑定三个缓冲（cached_input、dy、dx），dispatch 长度不变。

宿主侧失败包装（`silu_operator.cpp`）："设置 SiLU 前向着色器失败"、"创建 SiLU 前向描述符集失败"、"SiLU GPU 调度失败: " 加后端消息，均为 `internal_error`。

预期输出：无控制台输出。输出缓冲得到逐元素结果，形状与输入一致。

## 7. 常见问题

**Q：act 传了未定义的值会报错吗？**

不会。if/else 链只识别 0、1、2，其余值都落 LeakyReLU 分支，见 [§3.2](#32-激活类型编码)。要 ReLU 之外的行为先核对 act 编码。

**Q：SiLU 可以用激活内核加 act=某个值来跑吗？**

不能。激活类型编码里没有 SiLU，SiLU 有独立公式 `x * sigmoid(x)` 与独立内核组。用错内核得到的是一张别的激活结果。

**Q：反向为什么要绑三个缓冲？**

导数项是前向输入的函数，[0] 必须是缓存的前向输入，[1] 是上游梯度，[2] 是输出。把 dy 绑到 [0] 会得到数值错误的结果，内核无法检测。

**Q：HLSL cbuffer 里的 placeholder 槽位要填吗？**

不用。宿主按实际用到的槽位传 push_constants 即可，SiLU 前向只传一个元素。占位声明是 cbuffer 对齐需要，核内不读。
