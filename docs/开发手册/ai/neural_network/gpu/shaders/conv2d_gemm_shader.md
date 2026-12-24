# conv2d_gemm_shader 开发手册

> 模块文件：include/AI/neural_network/gpu/shaders/conv2d_gemm_shader.h（header-only，内核以 `inline const char*` 字符串常量内联在头文件中，无对应 .cpp）
> 职责：提供 Conv2d 的 im2col + tiled GEMM 两阶段 GPU 着色器，把输入展开成 col 矩阵后用共享内存分块 GEMM 算出 NCHW 输出。
> 交叉链接：[../../README.md](../../README.md)（分支总览）、[../../core/fp16.md](../../core/fp16.md)（fp16 packed 约定）、[./fp16_select.md](./fp16_select.md)（内核变体选择）、[../../compute/compute_context.md](../../compute/compute_context.md)（max_tile_elements）。

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

本模块提供 8 个内核常量，分两阶段：

| 阶段 | 内核 | 计算 |
|---|---|---|
| Stage A（im2col） | `k_conv2d_im2col_*` | 输入 X[N,IC,IH,IW] 展开为 col 矩阵 [R, S_total]，R = IC*K*K，S_total = N*OH*OW |
| Stage B（GEMM） | `k_conv2d_gemm_tiled_*` | C[OC,S] = W[OC,R] × col[R,S]，BM=BN=BK=8 共享内存分块 |

宿主侧的切分预算、组数保护、两阶段循环 dispatch 由 `src/AI/neural_network/operators/conv2d_operator.cpp` 完成。

| 边界对象 | 本模块负责 | 对方负责 |
|---|---|---|
| `conv2d_operator.cpp` | 提供两阶段内核与索引公式 | 算切分预算、保护组数上限、逐块循环 dispatch、错误包装 |
| 直接卷积内核 | 不参与 | 小算子路径见 [./conv2d_shader.md](./conv2d_shader.md)（另行成册） |
| CPU 卷积 | 保持数值语义一致 | 参考实现与回退路径 |
| fp16 存储层 | 读端解包、写端原子打包、共享内存与累加保持 float | dtype 选择，两阶段同批切换 |

设计要点：

1. col 缓冲显存放大 K² 倍，宿主按设备预算切分空间维（batch 维保留整块），col 只分配单块大小并在各块间复用。
2. Stage A 每线程写一个 col 元素，可以提前退出（该内核无 barrier）。Stage B 每线程算一个输出元素，用 row_ok/col_ok 标志代替提前退出，保证 `barrier()` 在工作组内一致执行。
3. fp16 变体的线程映射与 dispatch 与 fp32 版逐位一致，只换读写格式。
4. 本组约定源自旧框架 `conv2d_gemm_tiled_gl.h`（CONV2D_IM2COL_GL / CONV2D_GEMM_TILED_GL）。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/gpu/shaders/conv2d_gemm_shader.h"
```

头文件内部引入树：

```text
conv2d_gemm_shader.h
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

| 常量 | 阶段 | 后端 | 精度 |
|---|---|---|---|
| `k_conv2d_im2col_glsl` | A | GLSL 430 | fp32 |
| `k_conv2d_im2col_hlsl` | A | HLSL | fp32 |
| `k_conv2d_im2col_fp16_glsl` | A | GLSL 430 | fp16 packed |
| `k_conv2d_im2col_fp16_hlsl` | A | HLSL | fp16 packed |
| `k_conv2d_gemm_tiled_glsl` | B | GLSL 430 | fp32 |
| `k_conv2d_gemm_tiled_hlsl` | B | HLSL | fp32 |
| `k_conv2d_gemm_tiled_fp16_glsl` | B | GLSL 430 | fp16 packed |
| `k_conv2d_gemm_tiled_fp16_hlsl` | B | HLSL | fp16 packed |

### 3.2 push_constants 槽位

Stage A 用 13 个 int 槽位（GLSL `uniform int push_constant_1_N`，HLSL cbuffer `Im2colParams` 含 3 个对齐占位）。

| 槽位 | 名称 | 含义 |
|---|---|---|
| [0] | IC | 输入通道数 |
| [1] | K | 卷积核边长 |
| [2] | IH | 输入高 |
| [3] | IW | 输入宽 |
| [4] | OH | 输出高 |
| [5] | OW | 输出宽 |
| [6] | S | stride |
| [7] | P | padding |
| [8] | OH*OW | 单张图空间元素数 |
| [9] | S_total | N*OH*OW，总空间列数（语义参考） |
| [10] | tile_offset | 本块空间列起始偏移 |
| [11] | tile_count | 本块空间列数，兼作 col 行 stride |
| [12] | col_rows | R = IC*K*K，展开行数 |

Stage B 用 7 个 int 槽位（HLSL cbuffer `GEMMTiledParams` 含 1 个对齐占位）。

| 槽位 | 名称 | 含义 |
|---|---|---|
| [0] | M | OC，输出通道数（GEMM 行数） |
| [1] | N | S_total，总空间列数（语义参考） |
| [2] | Kdim | IC*K*K，GEMM K 维 |
| [3] | n_offset | 本块空间列起始偏移 |
| [4] | n_count | 本块空间列数，兼作 col 行 stride |
| [5] | has_bias | 0/1，是否加 bias |
| [6] | OH*OW | 单张图空间元素数，NCHW 写回用 |

> ⚠️ Stage A 的 [11] 与 Stage B 的 [4] 是同一个 tile_count。col 的行 stride 是本块列数而不是 S_total，两阶段必须传同一个值，否则 Stage B 读 col 会错位。

### 3.3 缓冲绑定

| 阶段 | [0] | [1] | [2] | [3] |
|---|---|---|---|---|
| A（im2col） | input (N,IC,IH,IW) | col (R, tile_count) | 无 | 无 |
| B（GEMM） | weight (OC,R) | col (R, tile_count) | bias (OC) | output (N,OC,OH,OW) |

全部按 `storage_buffer` 绑定。col 与输入同 dtype，fp16 时 col 显存减半。

### 3.4 线程模型

| 项 | Stage A | Stage B |
|---|---|---|
| 工作组大小 | 8×8 | 8×8 |
| dispatch | `(tile_count, R, 1)` | `(OC, tile_count, 1)` |
| 每线程 | 一个 col 元素 | 一个输出元素 |
| 分块 | 无共享内存 | BM=BN=BK=8，sW[8][8] 与 sCol[8][8] |

## 4. API 参考

### 4.1 k_conv2d_im2col_glsl / k_conv2d_im2col_hlsl

```cpp
inline const char* k_conv2d_im2col_glsl = R"( ... )";
inline const char* k_conv2d_im2col_hlsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 线程坐标 | 全局空间列 `c = 组x*8 + 线程x + offset`，展开行 `row = 组y*8 + 线程y` |
| 空间列分解 | `c = b*OH*OW + oy*OW + ox` |
| 展开行分解 | `row = (ic*K + ky)*K + kx` |
| 源坐标 | `in_y = oy*S + ky - P`，`in_x = ox*S + kx - P` |
| padding | 坐标越界时取 0 |
| 写入 | `col[row * tile_count + (c - offset)] = v` |

处理流程（与实现一致）：

1. 解出本块内的 c 与 row。
2. 越界守护：`c >= offset+count` 或 `row >= col_rows` 时 return（该内核无 barrier，可提前退出）。
3. 把 c 分解为 (b, oy, ox)，把 row 分解为 (ic, ky, kx)。
4. 算源坐标 (in_y, in_x)，落在 [0,IH)×[0,IW) 内读 X，越界取 0。
5. 写 `col[row * count + (c - offset)]`。

### 4.2 k_conv2d_gemm_tiled_glsl / k_conv2d_gemm_tiled_hlsl

```cpp
inline const char* k_conv2d_gemm_tiled_glsl = R"( ... )";
inline const char* k_conv2d_gemm_tiled_hlsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 线程坐标 | `row = 组x*8 + lx`（OC 维），`col_idx = 组y*8 + ly + offset`（全局空间列） |
| 有效标志 | `row_ok = row < M`，`col_ok = col_idx < offset + count` |
| 分块循环 | `kk` 从 0 到 Kdim 步长 8：装 tile → barrier → 内积 8 项 → barrier |
| tile 装载 | 越界填 0：`sW[lx][ly] = W[row][kk+ly]`，`sCol[lx][ly] = col[kk+lx][col_idx-offset]` |
| 写回 | `Y[(b*M + row)*OH_OW + hw] = acc + (has_bias ? bias[row] : 0)`，NCHW 布局 |

处理流程：

1. 解出 row、col_idx 与有效性标志。
2. `acc` 清 0，进入 K 维分块循环。
3. 每块把 W 与 col 的 8×8 tile 装进共享内存，越界位置填 0，`barrier()` 同步。
4. 内层 8 次乘加累进 acc，再 `barrier()`。
5. 循环结束后 row_ok 且 col_ok 的线程把 col_idx 分解为 (b, hw)，按 NCHW 写回输出并加 bias。

> ⚠️ Stage B 不做提前退出，所有线程必须走到两个 barrier。无效线程跳过写回但不跳过循环，这是共享内存分块正确性的前提。

### 4.3 fp16 变体（4 个）

```cpp
inline const char* k_conv2d_im2col_fp16_glsl = R"( ... )";
inline const char* k_conv2d_im2col_fp16_hlsl = R"( ... )";
inline const char* k_conv2d_gemm_tiled_fp16_glsl = R"( ... )";
inline const char* k_conv2d_gemm_tiled_fp16_hlsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 线程映射 | 与 fp32 版逐位一致，dispatch 与 push_constants 不变 |
| 读 | `load_x/load_w/load_col/load_bias` 解包 half 为 float |
| 共享内存 | sW/sCol 保持 float（解包后分块） |
| 累加 | acc 恒 float |
| 写 | `store_col/store_y` 按 16 位半字原子写回 |

fp16 组的统一约定（源码 P2 块原文要点）：

| 约定 | 内容 |
|---|---|
| 存储 | packed 2×half/uint32，元素 i 在字 `i>>1`，偶下标低半字、奇下标高半字，奇数长度末字高半字空 |
| 原子写的原因 | 同字两半分属两个线程，读-改-写会丢更新；改"每线程独占 2 输出"又破坏与 fp32 版一致的线程映射。先 `atomicAnd` 清己半再 `atomicOr` 置值，掩码不相交，任意交错都正确 |
| 缓存命名 | `cfg.name` 一律带独立 `_fp16` 后缀。`set_shader` 缓存键按 name 优先，共名会错命中（compute_shader.h:430-432 / R6） |
| OFF 轨 | autocast=0 时永不选中本组变体，选择点按张量 dtype 分支隔离 |

## 5. 行为详解

### 5.1 切分与大图保护

col 缓冲占用 `R * tile_count` 个元素。宿主 `conv2d_operator.cpp` 的预算逻辑：

| 步骤 | 计算 | 说明 |
|---|---|---|
| 1 | `budget = min(k_fallback_tile_elements, ctx.max_tile_elements())` | 单块元素预算 |
| 2 | `tile_max = budget / R`（R>0），0 则取 1 | col 单块占用不超过预算 |
| 3 | `tile_max = min(tile_max, S_total)` | 不超过总列数 |
| 4 | 组数保护 | `(R+7)/8 > max_groups_y` 报错；`(OC+7)/8 > max_groups_x` 报错 |
| 5 | `tile_max = min(tile_max, min(max_groups_x, max_groups_y)*8)` | tile_count 同时是两阶段的组源 |

col 只分配 `R * tile_max` 大小，各 tile 循环复用。batch 维不切分，保留整块。

### 5.2 守护分支

| 失败点 | 条件 | 返回 | 附带消息 |
|---|---|---|---|
| Stage A 越界 | `c >= offset+count` 或 `row >= col_rows` | 线程 return | 无 |
| Stage B 无效线程 | 非 row_ok 或非 col_ok | 跳过写回 | 无 |
| 宿主：R 超组数 | `(R+7)/8 > max_groups_y` | `internal_error` | "im2col 展开行数 R 超出设备调度组上限，无法在 GPU 执行" |
| 宿主：OC 超组数 | `(OC+7)/8 > max_groups_x` | `internal_error` | "输出通道数 OC 超出设备调度组上限，无法在 GPU 执行" |
| 宿主：着色器设置 | `set_shader` 或描述符集失败 | `internal_error` | "im2col 着色器设置失败" / "GEMM 着色器设置失败" |
| 宿主：dispatch | 后端调度失败 | `internal_error` | "im2col 调度失败: " / "GEMM 调度失败: " 加后端消息 |

### 5.3 布局与索引

| 张量 | 布局 | 索引 |
|---|---|---|
| X | N,IC,IH,IW | `((b*IC+ic)*IH + in_y)*IW + in_x` |
| col | [R][tile_count] | `row * tile_count + (c - offset)` |
| W | OC,R | `row * Kdim + k` |
| Y | N,OC,OH,OW | `(b*OC + oc)*OH_OW + hw` |

col 的行 stride 是 tile_count（本块列数），这是切分方案的核心约定。

### 5.4 平台差异

| 项 | GLSL | HLSL |
|---|---|---|
| 线程坐标 | `gl_WorkGroupID` + `gl_LocalInvocationID` | `SV_DispatchThreadID` 与 `SV_GroupID`，局部坐标用 `DTid & 7` |
| 同步 | `barrier()` | `GroupMemoryBarrierWithGroupSync()` |
| 共享内存 | `shared float sW[8][8]` | `groupshared float sW[8][8]` |
| cbuffer | 无 | `Im2colParams`（16 int）/ `GEMMTiledParams`（8 int），尾部对齐占位 |
| half 函数 | `unpackHalf2x16` / `packHalf2x16` | `f16tof32` / `f32tof16` |
| 数值 | 两后端算式逐 token 对应 | 同左 |

## 6. 完整示例

两阶段循环照 `src/AI/neural_network/operators/conv2d_operator.cpp` 的真实代码写。示例未在本环境编译，属源码推导。

```cpp
#include "AI/neural_network/gpu/shaders/conv2d_gemm_shader.h"
#include "AI/neural_network/gpu/shaders/fp16_select.h"

namespace sh = AI::neural_network::gpu::shaders;

// ① 切分预算：col 单块占用 R*tile_max 个元素
size_t tile_max = (R > 0) ? budget / R : S_total;
if (tile_max == 0) tile_max = 1;
if (tile_max > S_total) tile_max = S_total;

// ② col 只分配单块并复用，dtype 与输入一致
gpu::GpuTensor gpu_col;
ctx.allocate_gpu_tensor(gpu_col, R * tile_max, input.layout(), input.dtype());

// ③ 逐块循环：Stage A + Stage B
size_t remaining = S_total, tile_offset = 0;
while (remaining > 0) {
    size_t tile_count = std::min(remaining, tile_max);

    // Stage A: im2col
    const auto pick_a = sh::pick_shader(
        sh::k_conv2d_im2col_glsl, sh::k_conv2d_im2col_fp16_glsl,
        sh::k_conv2d_im2col_hlsl, sh::k_conv2d_im2col_fp16_hlsl,
        "conv2d_im2col", is_dx12, input.dtype());
    rhi::compute_shader_config cfg_a;
    cfg_a.shader_source = pick_a.source;
    cfg_a.name = pick_a.name;
    cfg_a.entry_point = "main";
    cfg_a.local_size_x = 8; cfg_a.local_size_y = 8;
    cfg_a.push_constants = {
        IC, K, H, W, OH, OW, S, P,
        OH_OW, S_total,
        tile_offset, tile_count, R
    };
    disp->set_shader(cfg_a);
    disp->create_and_bind_descriptor_set(bindings2);
    disp->bind_buffer(0, &input.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &gpu_col.buffer(), rhi::descriptor_type::storage_buffer);
    disp->dispatch_global(tile_count, R, 1);   // 每线程一个 col 元素

    // Stage B: tiled GEMM
    const auto pick_b = sh::pick_shader(
        sh::k_conv2d_gemm_tiled_glsl, sh::k_conv2d_gemm_tiled_fp16_glsl,
        sh::k_conv2d_gemm_tiled_hlsl, sh::k_conv2d_gemm_tiled_fp16_hlsl,
        "conv2d_gemm_tiled", is_dx12, input.dtype());
    rhi::compute_shader_config cfg_b;
    cfg_b.shader_source = pick_b.source;
    cfg_b.name = pick_b.name;
    cfg_b.entry_point = "main";
    cfg_b.local_size_x = 8; cfg_b.local_size_y = 8;
    cfg_b.push_constants = {
        OC, S_total, R,
        tile_offset, tile_count,
        1,      // has_bias
        OH_OW
    };
    disp->set_shader(cfg_b);
    disp->create_and_bind_descriptor_set(bindings4);
    disp->bind_buffer(0, &gpu_weight.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &gpu_col.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(2, &gpu_bias.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(3, &out.buffer(), rhi::descriptor_type::storage_buffer);
    disp->dispatch_global(OC, tile_count, 1);  // 每线程一个输出元素

    tile_offset += tile_count;
    remaining -= tile_count;
}
```

预期输出：无控制台输出。输出缓冲为 NCHW 布局的卷积结果，形状 (N, OC, OH, OW)。

## 7. 常见问题

**Q：col 的行 stride 是什么？**

本块空间列数 tile_count，不是 S_total。col 只存当前块，`col[row * tile_count + 局部列]` 才能取对位置。Stage A 的 [11] 与 Stage B 的 [4] 必须传同一个 tile_count。

**Q：为什么 Stage B 不允许提前退出？**

工作组里有两次 `barrier()`，部分线程提前 return 会让其余线程卡在同步点。无效线程用 row_ok/col_ok 跳过写回但照走循环，见 [§4.2](#42-k_conv2d_gemm_tiled_glsl--k_conv2d_gemm_tiled_hlsl)。

**Q：fp16 变体的输出缓冲要预清零吗？**

半字原子写会先清自己那半字再置值，每个有效输出元素都被完整写入，不需要预清零。但 `cfg.name` 必须带 `_fp16` 后缀，否则 shader 缓存会错命中 fp32 内核。

**Q：tile_count 可以任意大吗？**

受三重限制：col 单块元素预算（budget/R）、总列数 S_total、设备工作组数上限的 8 倍。R 或 OC 超出设备调度组上限时宿主直接报错不跑 GPU，见 [§5.2](#52-守护分支)。

## T14：native half 32×32 分块 GEMM

`k_conv2d_gemm_tiled32_fp16_native_hlsl`（name 含 `_fp16_native` ⇒ DXC cs_6_2）把 fp32 已验证的
32×32 寄存器分块（每线程 4×4 输出、W/col 共享内存复用 4 倍、K 累加序不变）搬到 fp16：
packed half 的 W/col 半字读取、`groupshared float16_t sW[32][8]/sCol[8][32]`、
内层 half×half 乘 → widen float → float 累加（与既有 native 8×8 前向同一乘积口径），
输出仍半字原子写回、按 NCHW 写回。T13 的 fp16 前向 GEMM 每线程 1 输出、每 K=8 仅 8 次 FMA
2 次 barrier，是 fp16 慢于 fp32 的主因之一；本变体把算术/同步比提高 16×。

门控：`conv2d_operator` 仅在 `input.dtype()==fp16 && DX12 && fp16_native_route(true)` 且
`MYLIB_V3_FP16_CONV_GEMM32 != "0"` 时选中并改用 `ceil(OC/32)/ceil(tile_count/32)` 的 dispatch；
否则保持 8×8 fp16（路线 A / LEGACY / native 不可用 / 开关关）。回退：
`MYLIB_V3_FP16_CONV_GEMM32=0`，或 `RHI_FP16_LEGACY_FP32=1` / `MYLIB_V3_FP16_NATIVE=0`。
该 32×32 是对 fp16 8×8 的评估，不是 T2 已回滚的 fp32 64×64/64×32 尝试（D3 禁区未重试）。

**T14 修复轮诊断（前向，未改实现）**：内层 `acc += (float)(wv * sCol[...])` 中 `wv/sCol` 为
`float16_t`，DXC cs_6_2 `-enable-16bit-types` 的 DXIL IR 为 `fmul fast half` + `fpext float`（真实
half 乘 + fp32 累加）；前向激活/权重不参与 GradScaler 缩放，未加反向 GEMM 的 tile 溢出保护。
每线程 16 个 fp32 累加器、64 线程/组、shared 1KB（不构成占用率限制）；载入为逐元素 32-bit uint
半字读（未向量化），Ybuf 写回为每 half 两次 `InterlockedAnd/Or`（packed half 输出既有方式，明确
的内存访问开销，后续可评估相邻偶奇列 32-bit 直写）；每 K-tile 2 次组 barrier，无原子归约。
驱动侧物理寄存器/SASS 占用率不可观测（仅 DXC DXIL IR 静态证据）。
