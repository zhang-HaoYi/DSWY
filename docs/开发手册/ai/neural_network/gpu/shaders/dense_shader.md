# dense_shader 开发手册

> 模块文件：include/AI/neural_network/gpu/shaders/dense_shader.h（header-only，内核以 `inline const char*` 字符串常量内联在头文件中，无对应 .cpp）
> 职责：提供全连接层的 GPU 前向与三个反向计算着色器（grad_input、grad_weights、grad_bias），fp32 与 fp16 packed 各一套。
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

本模块提供 8 个 GLSL 内核常量，覆盖 4 个计算方向 × fp32/fp16。宿主侧的权重上传、输出分配、常量填充与 dispatch 由 `src/AI/neural_network/operators/dense_operator.cpp` 完成。

| 边界对象 | 本模块负责 | 对方负责 |
|---|---|---|
| `dense_operator.cpp` | 提供内核源码与绑定语义 | 缓存输入、上传权重与偏置、填常量、dispatch、失败回退 CPU |
| CPU Dense 前向/反向 | 保持 Y = X*W^T + bias 等四个公式的数值语义 | 参考实现与回退路径 |
| 参数梯度消费方 | grad_weights/grad_bias 输出保持 fp32 plain | 按 fp32 plain 读取 dW/db |
| [./fp16_select.md](./fp16_select.md) | 暴露 fp32/fp16 常量供 `pick_shader` 选取 | 按 dtype 选变体 |

设计要点：

1. 权重布局是 (out_f, in_f) 行主序，前向按 `W[col*IF + k]` 取值，对应 Y = X * W^T + bias。
2. 四个方向都是每输出元素一线程的朴素映射，循环维度分别是 IF（前向、grad_input）、B（grad_weights、grad_bias）。
3. 内核只做越界守护，不做 batch/特征数合法性校验，参数错误由宿主拦截。
4. 本模块只有 GLSL 源码。DX12 后端经既有 GLSL→HLSL 翻译路径执行，翻译不支持半精度内建时响亮失败并回退 CPU，不静默产生错误值。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/gpu/shaders/dense_shader.h"
```

头文件内部引入树：

```text
dense_shader.h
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

| 常量 | 计算方向 | 精度 | 输出存储 |
|---|---|---|---|
| `k_dense_forward_glsl` | Y = X*W^T + bias | fp32 | fp32 |
| `k_dense_backward_input_glsl` | dX = dY * W | fp32 | fp32 |
| `k_dense_backward_weight_glsl` | dW = dY^T * X | fp32 | fp32 |
| `k_dense_backward_bias_glsl` | db = Σ_batch dY | fp32 | fp32 |
| `k_dense_forward_fp16_glsl` | 同前向 | fp16 读写 | packed half |
| `k_dense_backward_input_fp16_glsl` | 同 grad_input | fp16 读写 | packed half |
| `k_dense_backward_weight_fp16_glsl` | 同 grad_weights | fp16 读入 | fp32 plain |
| `k_dense_backward_bias_fp16_glsl` | 同 grad_bias | fp16 读入 | fp32 plain |

> ⚠️ grad_weights 与 grad_bias 的 fp16 变体只在读端解包 half，dW/db 输出是 fp32 plain（参数梯度 scratch 铁律）。消费方必须按 fp32 读取这两个输出，按 packed half 解读会得到错误值。

### 3.2 push_constants 槽位

全套内核共用 `int[3]` 布局，GLSL 侧声明为 `uniform int push_constant_1_N`。

| 槽位 | 名称 | 含义 | 使用方 |
|---|---|---|---|
| [0] | batch | 批大小 B | 全部 8 个内核 |
| [1] | out_features | 输出特征数 OF | 全部 8 个内核 |
| [2] | in_features | 输入特征数 IF | 除 grad_bias 外的 6 个内核 |

`k_dense_backward_bias_glsl` 与 `k_dense_backward_bias_fp16_glsl` 只读 [0] 和 [1]。宿主按统一的三槽位填充，多余槽位被忽略。

### 3.3 缓冲绑定

| 内核 | [0] | [1] | [2] | [3] |
|---|---|---|---|---|
| forward | input (B, IF) | weight (OF, IF) | bias (OF) | output (B, OF) |
| backward_input | grad_out (B, OF) | weight (OF, IF) | grad_in (B, IF) | 无 |
| backward_weight | grad_out (B, OF) | input (B, IF) | dW (OF, IF) | 无 |
| backward_bias | grad_out (B, OF) | db (OF) | 无 | 无 |

全部槽位按 `storage_buffer` 绑定。fp16 变体中 input/weight/bias/grad_out/grad_in/dX/Y 为 packed half 存储，dW/db 恒为 fp32 plain。

### 3.4 线程映射

| 内核 | 每线程负责 | dispatch 长度 | 循环维度 |
|---|---|---|---|
| forward | 一个 Y 元素 | B * OF | k = 0..IF-1 |
| backward_input | 一个 dX 元素 | B * IF | j = 0..OF-1 |
| backward_weight | 一个 dW 元素 | OF * IF | b = 0..B-1 |
| backward_bias | 一个 db 元素 | OF | b = 0..B-1 |

工作组大小统一 256（`local_size_x = 256`）。

## 4. API 参考

四个小节按计算方向分组，fp16 变体与同组 fp32 版索引逻辑逐 token 相同，差异只在读写函数。

### 4.1 k_dense_forward_glsl / k_dense_forward_fp16_glsl

```cpp
inline const char* k_dense_forward_glsl = R"( ... )";
inline const char* k_dense_forward_fp16_glsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 公式 | `Y[row][col] = b[col] + Σ_k X[row][k] * W[col][k]` |
| 线程下标 | `idx`，`row = idx / OF`（batch 号）、`col = idx % OF`（输出特征号） |
| 权重取址 | `W[col * IF + k]`，与 (OF, IF) 行主序一致 |
| fp16 差异 | `load_x/load_w/load_b` 解包读，`store_y` 原子半字写 |

处理流程（与实现一致）：

1. 越界守护：`idx >= B * OF` 的线程 return。
2. 拆出 row、col。
3. 以 `b[col]` 为初值累加（fp16 版初值 `load_b(col)`）。
4. 循环 k = 0..IF-1，累加 `X[row*IF+k] * W[col*IF+k]`。
5. 写 `Y[idx]`。

### 4.2 k_dense_backward_input_glsl / k_dense_backward_input_fp16_glsl

```cpp
inline const char* k_dense_backward_input_glsl = R"( ... )";
inline const char* k_dense_backward_input_fp16_glsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 公式 | `dX[row][col] = Σ_j dY[row][j] * W[j][col]` |
| 线程下标 | `idx`，`row = idx / IF`、`col = idx % IF` |
| 循环 | j = 0..OF-1 |
| fp16 差异 | 读 `load_dy/load_w` 解包，`store_dx` 原子半字写 |

处理流程：越界守护（`idx >= B * IF`）后拆 row/col，累加 `dY[row*OF+j] * W[j*IF+col]`，写 `dX[idx]`。

### 4.3 k_dense_backward_weight_glsl / k_dense_backward_weight_fp16_glsl

```cpp
inline const char* k_dense_backward_weight_glsl = R"( ... )";
inline const char* k_dense_backward_weight_fp16_glsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 公式 | `dW[oc][ic] = Σ_b dY[b][oc] * X[b][ic]` |
| 线程下标 | `idx`，`oc = idx / IF`、`ic = idx % IF` |
| 循环 | b = 0..B-1 |
| fp16 差异 | 读端解包 dY/X；`dW[idx]` 为 fp32 plain，不打包 |

处理流程：越界守护（`idx >= OF * IF`）后拆 oc/ic，循环批维累加，写 dW。

### 4.4 k_dense_backward_bias_glsl / k_dense_backward_bias_fp16_glsl

```cpp
inline const char* k_dense_backward_bias_glsl = R"( ... )";
inline const char* k_dense_backward_bias_fp16_glsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 公式 | `db[oc] = Σ_b dY[b][oc]` |
| 线程下标 | `oc = gl_GlobalInvocationID.x`，直接就是输出特征号 |
| push_constants | 只读 [0] batch、[1] out_features |
| fp16 差异 | 读端解包 dY；`db[oc]` 为 fp32 plain |

处理流程：越界守护（`oc >= OF`）后循环 b = 0..B-1 累加 `dY[b*OF+oc]`，写 db。

## 5. 行为详解

### 5.1 布局与索引

| 张量 | 形状 | 展平索引 |
|---|---|---|
| X / dX | (B, IF) | `b * IF + i` |
| W / dW | (OF, IF) | `o * IF + i` |
| Y / dY | (B, OF) | `b * OF + o` |
| bias / db | (OF) | `o` |

权重是 (OF, IF) 布局，前向取 `W[col*IF+k]` 等价于用 W 的第 col 行点乘 X 的第 row 行，输出矩阵为 X * W^T。

### 5.2 守护分支

| 失败点 | 条件 | 行为 |
|---|---|---|
| forward 越界 | `idx >= B * OF` | return，输出不写 |
| backward_input 越界 | `idx >= B * IF` | return |
| backward_weight 越界 | `idx >= OF * IF` | return |
| backward_bias 越界 | `oc >= OF` | return |

> ⚠️ 内核不校验 batch、out_features、in_features 是否为正。参数传 0 时循环不执行：前向会输出纯 bias，grad_bias 输出 0。参数合法性由宿主负责。

### 5.3 fp16 语义

| 项 | 约定 |
|---|---|
| 字内排布 | 偶下标元素在低半字，奇下标在高半字，与 `pack_half2x16` 约定一致，见 [../../core/fp16.md](../../core/fp16.md) |
| 累加域 | `sum` 恒 float，逐项解包后相乘累加 |
| packed 输出 | forward 的 Y、backward_input 的 dX，按半字原子写回 |
| plain 输出 | backward_weight 的 dW、backward_bias 的 db，fp32 直写 |
| 后端 | fp16 变体同样只有 GLSL；DX12 靠 GLSL→HLSL 翻译，翻译失败回退 CPU |

### 5.4 平台差异

| 项 | 说明 |
|---|---|
| GLSL | `#version 430`，`gl_GlobalInvocationID.x` |
| HLSL | 本模块无原生 HLSL 源码 |
| DX12 行为 | 宿主 `pick_shader` 把 GLSL 源同时填进 gl/hlsl 槽位并传 `dx12=false`，DX12 走 GLSL→HLSL 翻译路径 |
| 翻译失败 | 半精度内建不被翻译支持时响亮失败并回退 CPU，不静默错值 |

## 6. 完整示例

宿主前向调用序列照 `src/AI/neural_network/operators/dense_operator.cpp` 的真实代码写。示例未在本环境编译，属源码推导。

```cpp
#include "AI/neural_network/gpu/shaders/dense_shader.h"
#include "AI/neural_network/gpu/shaders/fp16_select.h"

namespace sh = AI::neural_network::gpu::shaders;

// ① 选变体：不分后端，GLSL 恒选；hlsl 槽位沿用 glsl 源
const auto pick = sh::pick_shader(
    sh::k_dense_forward_glsl,
    sh::k_dense_forward_fp16_glsl,
    sh::k_dense_forward_glsl,        // hlsl 槽位沿用 glsl 源
    sh::k_dense_forward_fp16_glsl,
    "dense_forward",
    /*dx12=*/false, input.dtype());

// ② 填配置：3 个 int push_constants
rhi::compute_shader_config cfg;
cfg.shader_source = pick.source;
cfg.name = pick.name;
cfg.entry_point = "main";
cfg.local_size_x = 256;
cfg.push_constants = {
    batch,        // [0]
    out_features, // [1]
    in_features   // [2]
};

// ③ 建描述符集：4 个 storage_buffer 槽位
std::vector<rhi::descriptor_binding> bindings = {
    {0, rhi::descriptor_type::storage_buffer, 1, 0},
    {1, rhi::descriptor_type::storage_buffer, 1, 0},
    {2, rhi::descriptor_type::storage_buffer, 1, 0},
    {3, rhi::descriptor_type::storage_buffer, 1, 0}
};
disp->set_shader(cfg);
disp->create_and_bind_descriptor_set(bindings);
disp->bind_buffer(0, &input_buf, rhi::descriptor_type::storage_buffer);
disp->bind_buffer(1, &weight_buf, rhi::descriptor_type::storage_buffer);
disp->bind_buffer(2, &bias_buf, rhi::descriptor_type::storage_buffer);
disp->bind_buffer(3, &out_buf, rhi::descriptor_type::storage_buffer);

// ④ dispatch：前向长度 = B * OF
auto dr = disp->dispatch_global(batch * out_features, 1, 1);
```

宿主侧失败包装（`dense_operator.cpp`）：`set_shader` 失败报 `internal_error` "设置 Dense 着色器失败"，描述符集失败报 "创建 Dense 描述符集失败"，dispatch 失败报 "Dense GPU 调度失败: " 加后端消息。反向分三次 dispatch，长度依次为 `B*IF`（grad_input）、`OF*IF`（grad_weights）、`OF`（grad_bias）。

预期输出：无控制台输出。输出缓冲得到 `(B, OF)` 的前向结果。

## 7. 常见问题

**Q：dW 和 db 的 fp16 变体输出到底是什么格式？**

fp32 plain。这两个变体只在读端解包 dY/X，写端 `dW[idx] = sum` 和 `db[oc] = sum` 直接写 float。这是参数梯度 scratch 的约定，见 [§5.3](#53-fp16-语义)。

**Q：为什么没有 HLSL 版本？**

dense 的宿主调用点不按后端分支，GLSL 源恒选，DX12 依赖 GLSL→HLSL 翻译路径。源码注释明确：翻译不支持半精度内建时响亮失败回退 CPU，不静默错值。

**Q：bias 槽位不绑会怎样？**

前向每线程以 `b[col]` 起算，不绑 bias 槽位属于宿主绑定错误，内核无法检测。四个槽位都必须绑真实缓冲，见 [§6](#6-完整示例) 第 ③ 步。

**Q：batch 传 0 时前向输出什么？**

`idx >= 0 * OF` 恒成立，所有线程直接 return，输出缓冲不写。grad_bias 在 B=0 时写出全 0 的 db（循环不执行但 `db[oc] = 0.0` 照写），两者行为不对称，宿主不应把 B=0 传进来。
