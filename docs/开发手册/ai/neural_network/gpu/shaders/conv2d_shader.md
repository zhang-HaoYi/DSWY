# conv2d_shader 开发手册

> 模块文件：include/AI/neural_network/gpu/shaders/conv2d_shader.h（header-only，内核以 `inline const char*` 字符串常量内联在头文件中，无对应 .cpp）
> 职责：提供卷积的直卷（im2col-free）前向与三个反向计算着色器（grad_input 融合 col2im、grad_weights 融合 im2col、grad_bias），各配 GLSL/HLSL 与 fp32/fp16 变体；T2 起另含 DX12 专用 fp32 分块 GEMM 反向内核（dX col+GEMM、dW split-K 分块+reduce）。
> 交叉链接：[../../README.md](../../README.md)（分支总览）、[../../core/fp16.md](../../core/fp16.md)（fp16 packed 约定）、[./conv2d_gemm_shader.md](./conv2d_gemm_shader.md)（im2col+GEMM 路径）、[./fp16_select.md](./fp16_select.md)（内核变体选择）。

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

本模块提供 16 个内核常量：直卷前向与三个反向方向，各乘 GLSL/HLSL、fp32/fp16；另有 T2 新增的 4 个 DX12 专用 fp32 反向分块内核（`k_conv2d_backward_input_col_hlsl`、`k_conv2d_backward_input_gemm_hlsl`、`k_conv2d_backward_weight_gemm_hlsl`、`k_conv2d_backward_weight_reduce_hlsl`）。宿主侧 `src/AI/neural_network/operators/conv2d_operator.cpp` 负责权重上传、常量填充与 dispatch。

| 边界对象 | 本模块负责 | 对方负责 |
|---|---|---|
| `conv2d_operator.cpp` | 提供直卷与反向内核 | 路径选择（直卷或 im2col+GEMM）、缓存权重、填常量、dispatch |
| [./conv2d_gemm_shader.md](./conv2d_gemm_shader.md) | 不参与 | 大图走 im2col + tiled GEMM 路径 |
| CPU 卷积 | 保持卷积与梯度公式一致 | 参考实现与回退路径 |
| fp16 存储层 | 激活系 pack、dW/db 保持 fp32 plain | dtype 选择 |

设计要点：

1. 前向是直卷实现，每线程一个输出像素，三重循环 IC*K*K，padding 越界处跳过（等效补 0），不建 col 矩阵。
2. grad_input 用"反向映射"取贡献：对每个输入位置解出 `(oh, ow) = ((ih+P-ky)/S, (iw+P-kx)/S)`，只在整除命中 stride 栅格且落在输出范围内时累加，等效融合 col2im。
3. grad_weights 每线程一个权重元素，扫 batch 与输出空间累加；grad_bias 每线程一个通道，扫 batch 与输出空间求和。
4. fp16 变体中激活（X/Y/G/C）与权重缓存（W/b）为 packed half，参数梯度 dW/db 保持 fp32 plain（参数梯度 scratch 铁律），线程映射与 dispatch 与 fp32 版逐位一致。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/gpu/shaders/conv2d_shader.h"
```

头文件内部引入树：

```text
conv2d_shader.h
└── #include <string>  → 标准库（内核常量为 `inline const char*`）
```

| 项 | 说明 |
|---|---|
| 命名空间 | `AI::neural_network::gpu::shaders` |
| 编译要求 | C++17（`inline` 变量） |
| 链接目标 | 无。纯常量头 |
| 运行时依赖 | 内核由 compute/rhi 层编译执行，见 [../../compute/compute_context.md](../../compute/compute_context.md) |
| 平台头 | 无 |
| 历史参考 | 旧框架 `conv2d_forward_gl.h` / `conv2d_backward_gl.h` |

## 3. 类型定义

### 3.1 内核常量

| 计算方向 | fp32 GLSL | fp32 HLSL | fp16 GLSL | fp16 HLSL |
|---|---|---|---|---|
| 前向直卷 | `k_conv2d_forward_glsl` | `k_conv2d_forward_hlsl` | `k_conv2d_forward_fp16_glsl` | `k_conv2d_forward_fp16_hlsl` |
| grad_input | `k_conv2d_backward_input_glsl` | `k_conv2d_backward_input_hlsl` | `k_conv2d_backward_input_fp16_glsl` | `k_conv2d_backward_input_fp16_hlsl` |
| grad_weights | `k_conv2d_backward_weight_glsl` | `k_conv2d_backward_weight_hlsl` | `k_conv2d_backward_weight_fp16_glsl` | `k_conv2d_backward_weight_fp16_hlsl` |
| grad_bias | `k_conv2d_backward_bias_glsl` | `k_conv2d_backward_bias_hlsl` | `k_conv2d_backward_bias_fp16_glsl` | `k_conv2d_backward_bias_fp16_hlsl` |

T2 新增（仅 DX12 HLSL、仅 fp32；由 `MYLIB_V3_CONV_BWD_GEMM` 缺省开启，`0` 回退旧内核）：

| 方向 | 内核 | 说明 |
|---|---|---|
| dX | `k_conv2d_backward_input_col_hlsl` | 构造 `col_dy[OC*K*K, B*IH*IW]`（dy 按输出位置展开，1/S 取样与边界置 0），按 SSBO 预算切 tile |
| dX | `k_conv2d_backward_input_gemm_hlsl` | 32x32 分块 GEMM：`dx = W^T * col_dy`；权重按原生 `[OC][IC][K][K]` 转置读取，写 NCHW dX；IC>=32 用新路径 |
| dW | `k_conv2d_backward_weight_gemm_hlsl` | 32x32 分块 GEMM + 空间 split-K（partial 写 `[split][OC][KK]`），K 截断到 split 段；OC*KK>=1024 用新路径 |
| dW | `k_conv2d_backward_weight_reduce_hlsl` | 按 split 升序合并 partial 写回 dW；split=1 时跳过 |

数值口径：K 方向累加序与旧内核一致，但分方向不同：dX 为 `oc->ky->kx` 升序（col 行序 OC*K*K，GEMM 沿 K 维），dW 为 `b->oh->ow` 升序（空间 split 后由 reduce 按 split 升序合并）；split-K 的分段合并与 32x32 分块内部次序改变的是浮点结合序（既有容差内）。GL 与 fp16 不选新内核，行为与改前一致。

### 3.2 push_constants 槽位

前向用 13 个有效槽位，宿主传 13 个元素：

| 槽位 | 前向 | grad_input | grad_weights | grad_bias |
|---|---|---|---|---|
| [0] | OC | IC | OC | OC |
| [1] | IC | OC | IC | OH |
| [2] | K | K | K | OW |
| [3] | OH | OH | OH | B |
| [4] | OW | OW | OW | 无 |
| [5] | IH | OC*K*K | IC*K*K | 无 |
| [6] | IW | S | S | 无 |
| [7] | S | P | P | 无 |
| [8] | P | IH | IH | 无 |
| [9] | 0（占位） | IW | IW | 无 |
| [10] | 0（占位） | B | B | 无 |
| [11] | 0（占位） | 无 | 无 | 无 |
| [12] | N（batch） | 无 | 无 | 无 |

> ⚠️ 前向的 batch 放在槽位 [12]，反向的 batch 放在 [10]（grad_bias 在 [3]）。三套布局互不通用，宿主 `conv2d_operator.cpp` 按方向分别打包，槽位错位不报错但结果全错。

HLSL cbuffer 名：`Conv2dForwardParams`（16 int）、`Conv2dBackwardInputParams`、`Conv2dBackwardWeightParams`（12 int）、`Conv2dBackwardBiasParams`（8 int），尾部对齐占位。

### 3.3 缓冲绑定

| 方向 | [0] | [1] | [2] | [3] |
|---|---|---|---|---|
| 前向 | weight (OC,IC,K,K) | input (N,IC,IH,IW) | bias (OC) | output (N,OC,OH,OW) |
| grad_input | W (OC,IC,K,K) | G (OC,OH,OW) | dX (IC,IH*IW) | 无 |
| grad_weights | G (OC,OH,OW) | X (IC,IH,IW) | dW (OC,IC*K*K) | 无 |
| grad_bias | G (B,OC,OH,OW) | db (OC) | 无 | 无 |

fp16 变体中激活与权重缓存为 packed half，grad_weights 的 [2] 与 grad_bias 的 [1] 恒为 fp32 plain。

### 3.4 线程模型

| 方向 | 工作组 | 每线程负责 | dispatch |
|---|---|---|---|
| 前向 | 16×16 | 一个输出像素 (ox, oy, plane)，plane = b*OC+oc | (OW, OH, B*OC) |
| grad_input | 256 | 一个输入元素 | B*IC*IH*IW |
| grad_weights | 256 | 一个权重元素 | OC*IC*K*K |
| grad_bias | 256 | 一个输出通道 | OC |

## 4. API 参考

### 4.1 k_conv2d_forward（4 个变体）

```cpp
inline const char* k_conv2d_forward_glsl = R"( ... )";
inline const char* k_conv2d_forward_hlsl = R"( ... )";
inline const char* k_conv2d_forward_fp16_glsl = R"( ... )";
inline const char* k_conv2d_forward_fp16_hlsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 公式 | `Y = bias[oc] + Σ_{ic,ky,kx} X[...] * W[...]`，三重循环 IC*K*K |
| 线程坐标 | `ox`、`oy` 为输出像素，`plane` 解出 `bidx = plane/OC`、`oc = plane%OC` |
| 源坐标 | `in_y = oy*S + ky - P`，`in_x = ox*S + kx - P` |
| padding | 坐标越界跳过（等效补 0） |
| 守护 | `ox>=OW` 或 `oy>=OH` 或 `bidx>=N` 时 return |

处理流程（与实现一致）：

1. 从三维全局线程号解出 ox、oy、plane，再得 bidx 与 oc。
2. 越界守护后 `sum = bias[oc]`（fp16 版 `load_b(oc)`）。
3. 三重循环扫 ic、ky、kx，源坐标在界内时乘加。
4. 写 `Y[((bidx*OC+oc)*OH + oy)*OW + ox]`。

### 4.2 k_conv2d_backward_input（4 个变体）

```cpp
inline const char* k_conv2d_backward_input_glsl = R"( ... )";
inline const char* k_conv2d_backward_input_hlsl = R"( ... )";
inline const char* k_conv2d_backward_input_fp16_glsl = R"( ... )";
inline const char* k_conv2d_backward_input_fp16_hlsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 公式 | `dX[b,ic,ih,iw] = Σ_{oc,ky,kx} G[...] * W[...]`，融合 col2im |
| 反向映射 | `oh = (ih+P-ky)/S`、`ow = (iw+P-kx)/S` |
| 命中条件 | `(ih+P-ky)%S == 0` 且 `(iw+P-kx)%S == 0` 且 (oh, ow) 在输出范围内 |
| 线程下标 | `idx` 解出 (b, ic, ih, iw) |
| 守护 | `idx >= B*IC*IH*IW` 时 return |

处理流程：越界守护后解出输入坐标，扫 oc、ky、kx，仅在整除命中 stride 栅格时累加 `G * W`，写 dX。

### 4.3 k_conv2d_backward_weight（4 个变体）

```cpp
inline const char* k_conv2d_backward_weight_glsl = R"( ... )";
inline const char* k_conv2d_backward_weight_hlsl = R"( ... )";
inline const char* k_conv2d_backward_weight_fp16_glsl = R"( ... )";
inline const char* k_conv2d_backward_weight_fp16_hlsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 公式 | `dW[oc,ic,ky,kx] = Σ_{b,oh,ow} G[...] * X[...]`，融合 im2col |
| 线程下标 | `idx` 解出 (oc, ic, ky, kx)，KK = IC*K*K |
| 源坐标 | `ih = oh*S + ky - P`，`iw = ow*S + kx - P`，越界跳过 |
| 守护 | `idx >= OC*KK` 时 return |
| 输出 | fp16 变体仍写 fp32 plain |

处理流程：越界守护后解出权重坐标，扫 b、oh、ow 三重循环累加，写 dW。

### 4.4 k_conv2d_backward_bias（4 个变体）

```cpp
inline const char* k_conv2d_backward_bias_glsl = R"( ... )";
inline const char* k_conv2d_backward_bias_hlsl = R"( ... )";
inline const char* k_conv2d_backward_bias_fp16_glsl = R"( ... )";
inline const char* k_conv2d_backward_bias_fp16_hlsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 公式 | `db[oc] = Σ_{b,oh,ow} G[(b*OC+oc)*OH*OW + oh*OW + ow]` |
| 线程下标 | `oc` 直接是通道号 |
| 守护 | `oc >= OC` 时 return |
| 输出 | fp16 变体仍写 fp32 plain |

## 5. 行为详解

### 5.1 布局与索引

| 张量 | 布局 | 索引 |
|---|---|---|
| X / dX | N,IC,IH,IW | `((b*IC+ic)*IH + ih)*IW + iw` |
| W | OC,IC,K,K | `((oc*IC+ic)*K + ky)*K + kx` |
| G / Y | N,OC,OH,OW | `((b*OC+oc)*OH + oh)*OW + ow` |
| dW | OC,IC*K*K | `idx = oc*KK + (ic*K+ky)*K + kx` |

### 5.2 反向的 stride 栅格

grad_input 的命中条件要求 `ih+P-ky` 与 `iw+P-kx` 都被 S 整除。stride 大于 1 时多数 (ky, kx) 组合被跳过，这是 stride 卷积反向的正确语义，与 CPU 版逐项一致。

### 5.3 守护分支

| 失败点 | 条件 | 行为 |
|---|---|---|
| 前向越界 | `ox>=OW` 或 `oy>=OH` 或 `bidx>=N` | 线程 return |
| grad_input 越界 | `idx >= B*IC*IH*IW` | return |
| grad_weights 越界 | `idx >= OC*IC*K*K` | return |
| grad_bias 越界 | `oc >= OC` | return |

宿主侧失败包装（`conv2d_operator.cpp`，均 `internal_error`）："设置 Conv2d 着色器失败"、"创建 Conv2d 描述符集失败"、"Conv2d GPU 调度失败: "；反向对应 "backward grad_input 着色器设置失败"、"backward grad_input 调度失败: "、"backward grad_weights ... "、"backward grad_bias ... "。

### 5.4 fp16 语义

| 项 | 约定 |
|---|---|
| packed 缓冲 | X、Y、G、dX、W、b |
| plain fp32 | dW、db（参数梯度 scratch 铁律） |
| 计算域 | 读入转 float，累加器恒 float |
| 写回 | 激活系输出按半字原子 And/Or；dW/db 直接 float 写 |
| 线程映射 | 与 fp32 版逐位一致 |
| 缓存命名 | `cfg.name` 带 `_fp16` 后缀，OFF 轨不选中 |

> ⚠️ grad_weights 与 grad_bias 的 fp16 变体输出是 fp32 plain。消费方按 packed half 解读 dW/db 会得到错误值，正确做法见 [§4.3](#43-k_conv2d_backward_weight-4-个变体)。

GLSL 约束：buffer block 成员不能作函数实参，fp16 GLSL 版为每个绑定写独立的 load 函数；HLSL 版用 `load1/store1` 收拢。

### 5.5 平台差异

| 项 | GLSL | HLSL |
|---|---|---|
| 前向线程坐标 | `gl_GlobalInvocationID` 三维 | `SV_DispatchThreadID` 三维 |
| 前向工作组 | `local_size_x = 16, local_size_y = 16` | `[numthreads(16, 16, 1)]` |
| 反向工作组 | 256 | `[numthreads(256, 1, 1)]` |
| 循环标注 | 无 | `[loop]` 提示 |
| half 函数 | `unpackHalf2x16` / `packHalf2x16` | `f16tof32` / `f32tof16` |
| 数值 | 两后端算式逐 token 对应 | 同左 |

## 6. 完整示例

直卷前向照 `src/AI/neural_network/operators/conv2d_operator.cpp` 的真实代码写。示例未在本环境编译，属源码推导。

```cpp
#include "AI/neural_network/gpu/shaders/conv2d_shader.h"
#include "AI/neural_network/gpu/shaders/fp16_select.h"

namespace sh = AI::neural_network::gpu::shaders;

// ① 选变体
const auto pick = sh::pick_shader(
    sh::k_conv2d_forward_glsl, sh::k_conv2d_forward_fp16_glsl,
    sh::k_conv2d_forward_hlsl, sh::k_conv2d_forward_fp16_hlsl,
    "conv2d_forward", is_dx12, input.dtype());

// ② 填配置：前向 13 个槽位，batch 在 [12]
rhi::compute_shader_config cfg;
cfg.shader_source = pick.source;
cfg.name = pick.name;
cfg.entry_point = "main";
cfg.local_size_x = 16;
cfg.local_size_y = 16;
cfg.push_constants = {
    OC, IC, k, OH, OW, H, W, s, p,
    0, 0, 0,   // [9],[10],[11] 占位
    B           // [12]
};

// ③ 绑定：[0]=weight，[1]=input，[2]=bias，[3]=out
std::vector<rhi::descriptor_binding> bindings = {
    {0, rhi::descriptor_type::storage_buffer, 1, 0},
    {1, rhi::descriptor_type::storage_buffer, 1, 0},
    {2, rhi::descriptor_type::storage_buffer, 1, 0},
    {3, rhi::descriptor_type::storage_buffer, 1, 0}
};
disp->set_shader(cfg);
disp->create_and_bind_descriptor_set(bindings);
disp->bind_buffer(0, &gpu_weight.buffer(), rhi::descriptor_type::storage_buffer);
disp->bind_buffer(1, &input.buffer(), rhi::descriptor_type::storage_buffer);
disp->bind_buffer(2, &gpu_bias.buffer(), rhi::descriptor_type::storage_buffer);
disp->bind_buffer(3, &out.buffer(), rhi::descriptor_type::storage_buffer);

// ④ dispatch 三维：(OW, OH, B*OC)
auto dr = disp->dispatch_global(OW, OH, B * OC);
```

反向分三次 dispatch，长度依次为 `B*IC*IH*IW`（grad_input）、`OC*IC*K*K`（grad_weights）、`OC`（grad_bias），常量布局见 [§3.2](#32-push_constants-槽位)。

预期输出：无控制台输出。输出缓冲为 (N, OC, OH, OW) 的卷积结果。

## 7. 常见问题

**Q：什么时候用直卷，什么时候用 im2col+GEMM？**

两条路径都在 `conv2d_operator.cpp` 里，直卷路径（本模块）小算子开销低，im2col+GEMM 路径（[./conv2d_gemm_shader.md](./conv2d_gemm_shader.md)）对大图有切分预算保护。路径选择属于宿主策略，内核本身不感知。

**Q：fp16 变体的 dW/db 是 half 吗？**

不是，是 fp32 plain。只有激活系缓冲 pack，参数梯度按 scratch 铁律保持 float，见 [§5.4](#54-fp16-语义)。

**Q：stride 大于 1 时 grad_input 会漏算吗？**

不会。反向映射只在 `ih+P-ky` 与 `iw+P-kx` 被 stride 整除时累加，这正是前向 stride 采样位置的集合，其余位置对 dX 无贡献，见 [§5.2](#52-反向的-stride-栅格)。

**Q：前向 push 常量里 [9][10][11] 填什么？**

填 0。内核只读 [0..8] 与 [12]，中间三个槽位是布局占位，宿主固定传 0，见 [§3.2](#32-push_constants-槽位)。

## T14：反向 GEMM 快路的 native half 变体（2026-12-22 修复轮）

新增 3 个 DX12 HLSL（name 含 `_fp16_native` ⇒ DXC cs_6_2 `-enable-16bit-types`）与 1 个打包核：
- `k_conv2d_backward_input_gemm_fp16_native_hlsl`（dX 32×32）、
  `k_conv2d_backward_input_gemm_1x1_fp16_native_hlsl`（1×1 dX 直达）、
  `k_conv2d_backward_weight_gemm_fp16_native_hlsl`（dW split-K + db 融合）；
- `k_conv2d_backward_input_col_fp16_hlsl`（col_dy 打包/重排，纯搬运无算术；**name 不含**
  `_fp16_native`，走既有 HLSL 编译路径，不是 native half 计算）。

**数值语义（真实 half 乘）**：三个 GEMM 内核的乘积在 half 域完成——源码用 `half2` 对两个输出列
一组做 `w2 * c01` / `w2 * c23`（DXC `-enable-16bit-types` 下为 half 乘法），再 widen 到
float 累加；K 维累加器恒 float。dW/db 输出仍是 fp32 scratch（C4）。DXC 1.8.2502.11 的 DXIL IR 会把
`half2` 拆成逐 lane 的 `fmul fast half` → `fpext float`（见 %TEMP%/t14_fix_20261222/*.asm.txt），
最终是否合并成 `HMUL2/HFMA2` 由驱动后端决定，本机无 SASS 反汇编工具无法静态确认；但乘积指令确实
是 16-bit half 乘，不再是 fp32 乘。

**溢出保护（GradScaler 安全回退）**：每个 K-tile（8 列）载入共享内存时，线程先求自己 4 个元素的
`max|v|`，用 `WaveActiveMax` 在 wave 内归约、写入 `groupshared float sTileMaxA[2]/sTileMaxB[2]`
（64 线程 = 2 waves，用**组内**线程号 `ly*8+lx` 索引），复用载入后的既有 barrier；随后每个线程
读两 wave 最大值得到 `maxA/maxB`。若 `maxA*maxB <= 60000` 走 half2 乘积快路，否则**该 tile**
整块回退 fp32 乘积（`(float)a * (float)b`）。这是对任意有限 half 输入的保守界：`65504*65504/65504`
内不会溢出 half，故 loss-scaled 梯度（S=65536）下不再产生 inf/NaN/丢步；NaN/Inf 输入仍按原语义
传播。注意保护是 tile 级（不改变累加序/不丢精度项），不是全局关闭 half。

**门控**：`conv2d_operator` 仅在 `grad_output.dtype()==fp16 && DX12 && fp16_native_route(true)`（非 LEGACY
且 DXC native 可用）且 `MYLIB_V3_FP16_CONV_BWD_GEMM != "0"` 时选中；路线 A、LEGACY、native 不可用或
开关关 ⇒ 保持 T13 的旧 fp16 反向内核。回退：`MYLIB_V3_FP16_CONV_BWD_GEMM=0`，或进程 env
`RHI_FP16_LEGACY_FP32=1` / `MYLIB_V3_FP16_NATIVE=0`。

**内存访问 / 同步诊断（T14 修复轮，只登记不改）**：
- 载入：packed half 逐元素用一次 32-bit `uint` 读再 `f16tof32` 取半字（相邻两个 half 共享一个字但
  未做 half2/half4 向量化载入）；共享内存 tile 为 `sW[32][8]/sCol[8][32]`（各 512B）、dW 另加
  `sDb[32][8]`（1KB float），总 shared 约 1.1–2.1KB；64 线程/组、每线程 `acc[4][4]`（16 个 fp32）
  + dW `db_acc[4]`，shared 不构成占用率限制，寄存器压力由 16 个 fp32 累加器主导；驱动侧物理
  寄存器/SASS 占用率不可观测（DXC 1.8 只到 DXIL IR）。
- 写回：半字用 `InterlockedAnd + InterlockedOr` 两次原子写一个 half；这是 packed half 输出的
  既有方式（forward/backward 一致），每元素 2 次原子操作是明确的内存访问开销，后续可评估同一线程
  相邻偶奇列合并成 32-bit 直写（需处理 batch 边界/对齐，本轮不动）。
- 同步/归约：每个 K-tile 2 次 `GroupMemoryBarrierWithGroupSync`（溢出保护复用第 1 次，不新增
  barrier）；`WaveActiveMax` 是 wave 内建，不占 barrier；dW 的 db 行和用 float shared `sDb` +
  `lx==0` 串行 8 项合并（无原子）；split-K 写 fp32 partial 后由 reduce 合并（无原子）。
- 中间张量：col 缓冲每调用重新分配（forward 与 dX 反向各一处），dX 输出、dW partial 同理；1×1 dX
  直达已避免 col 物化；权重/偏置为 `gpu_weight_cache_/gpu_bias_cache_` GPU 常驻。跨调用复用 col
  缓冲属于更广的分配/会话层优化，本轮未做（登记为后续方向）。
