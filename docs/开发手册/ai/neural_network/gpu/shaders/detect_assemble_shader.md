# detect_assemble_shader 开发手册

> 模块文件：include/AI/neural_network/gpu/shaders/detect_assemble_shader.h（header-only，内核以 `inline const char*` 字符串常量内联在头文件中，无对应 .cpp）
> 职责：提供 Detect 头多尺度 logits 组装计算着色器，把各尺度 cls/reg 头输出重排为与 CPU `forward_multi` 一致的 1D flat logits。
> 交叉链接：[../../README.md](../../README.md)（分支总览）、[../../core/fp16.md](../../core/fp16.md)（fp16 packed 约定）、[./fp16_select.md](./fp16_select.md)（内核变体选择）、[../../compute/compute_context.md](../../compute/compute_context.md)（下载与 dtype 收口）。

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

本模块只产出 4 个计算着色器源码字符串。宿主侧的输出分配、push_constants 填充、缓冲绑定与 dispatch 由消费方 `src/AI/neural_network/operators/detect_head_operator.cpp` 完成，本头文件不含任何宿主逻辑。

| 边界对象 | 本模块负责 | 对方负责 |
|---|---|---|
| `detect_head_operator.cpp` | 提供内核源码、定义绑定与常量槽位语义 | 选变体、填常量、绑缓冲、dispatch、错误包装 |
| CPU `forward_multi` 组装循环 | 保持输出布局逐元素同构 | 定义"样本外层 + 尺度内层 + [reg\|cls] 块序"的参考语义 |
| NMS / DFL 解码 | 不参与 | 后处理模块消费 raw logits |
| [./fp16_select.md](./fp16_select.md) | 暴露 4 个变体常量供 `pick_shader` 选取 | 按后端与 dtype 选择变体并命名缓存键 |

设计要点：

1. 每个输出元素对应一个线程，索引换算全部是整数算术，不含共享内存；只有 fp16 写回涉及原子操作。
2. 4 个内核覆盖 GLSL/HLSL 与 fp32/fp16 的组合，索引、块序、守护分支逐 token 相同，差异只在缓冲声明、常量传递与 half 打包函数。
3. uniform 命名遵守全库约束，一律为 `push_constant_1_N` 且全部为 int 类型，GLSL 与 HLSL 同名。
4. 最多支持 4 个尺度、8 个头缓冲；未用槽位由宿主绑到输出缓冲，避免后端 validation error。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/gpu/shaders/detect_assemble_shader.h"
```

头文件内部引入树：

```text
detect_assemble_shader.h
└── #include <string>  → 标准库（内核常量为 `inline const char*`，实际未用到 std::string）
```

| 项 | 说明 |
|---|---|
| 命名空间 | `AI::neural_network::gpu::shaders` |
| 编译要求 | C++17（`inline` 变量） |
| 链接目标 | 无。纯常量头，不产生符号依赖 |
| 运行时依赖 | 内核由 compute/rhi 层编译执行，见 [../../compute/compute_context.md](../../compute/compute_context.md) |
| 平台头 | 无。GLSL/HLSL 源码均为字符串，不在 C++ 侧包含图形 API 头 |

## 3. 类型定义

### 3.1 内核常量

四个常量都是 `inline const char*`，值为完整着色器源码（GLSL 430 或 DX12 HLSL）。

| 常量 | 后端 | 精度 | 缓冲元素类型 |
|---|---|---|---|
| `k_detect_assemble_glsl` | OpenGL（GLSL 430） | fp32 | `float` |
| `k_detect_assemble_hlsl` | DX12（HLSL） | fp32 | `float` |
| `k_detect_assemble_fp16_glsl` | OpenGL（GLSL 430） | fp16 packed | `uint`（每字 2 个 half） |
| `k_detect_assemble_fp16_hlsl` | DX12（HLSL） | fp16 packed | `uint`（每字 2 个 half） |

### 3.2 push_constants 槽位

GLSL 侧声明为 `uniform int push_constant_1_N`，HLSL 侧位于 `cbuffer DetectAssembleParams : register(b0)`，同名同序。

| 槽位 | 名称 | 含义 | 取值约束 |
|---|---|---|---|
| [0] | total_out | 输出总长 N * Σ(cls+reg)*sp | > 0 且宿主校验 ≤ 0x7fffffff |
| [1] | N | batch | > 0 |
| [2] | cls_out | 每尺度分类通道数 | > 0 |
| [3] | reg_out | 每尺度回归通道数（reg_max*4） | > 0 |
| [4] | reg_first | 块序开关 | 1 = 块序 reg 在前，0 = cls 在前 |
| [5] | num_scales | 尺度数 | 1..4，超出直接 return |
| [6] | total_per_sample | 单样本总长 | > 0，须与 Σ(co+ro)*sp 自洽 |
| [7] | sp0 | 尺度 0 的空间 H*W | > 0（该尺度启用时） |
| [8] | sp1 | 尺度 1 的空间 H*W | 未启用槽位填 0 |
| [9] | sp2 | 尺度 2 的空间 H*W | 未启用槽位填 0 |
| [10] | sp3 | 尺度 3 的空间 H*W | 未启用槽位填 0 |

> ⚠️ 槽位顺序由宿主 `cfg.push_constants` 的初始化列表决定，内核按下标读取，调换顺序不报错但输出错位。正确写法见 [§6](#6-完整示例)。

### 3.3 缓冲绑定

| 槽位 | 内容 | 布局 |
|---|---|---|
| u0 | cls0（尺度 0 分类头） | NCHW 展平，fp16 变体为 packed half |
| u1 | reg0（尺度 0 回归头） | 同上 |
| u2 | cls1 | 同上 |
| u3 | reg1 | 同上 |
| u4 | cls2 | 同上 |
| u5 | reg2 | 同上 |
| u6 | cls3 | 同上 |
| u7 | reg3 | 同上 |
| u8 | 输出 y | 1D flat logits，长度 total_out |

9 个槽位全部按 `storage_buffer` 绑定。头缓冲按"尺度交错 cls,reg"排列，尺度 s 的 cls 在槽位 2s、reg 在槽位 2s+1。未用槽位（尺度数不足 4 时）绑到输出缓冲，只为了通过后端 validation，内核不会读它们。

### 3.4 线程模型

| 项 | 取值 |
|---|---|
| 工作组大小 | 256（GLSL `local_size_x = 256`，HLSL `[numthreads(256, 1, 1)]`） |
| dispatch 维度 | 一维，`dispatch_global(total_out, 1, 1)` |
| 线程到元素 | `gid = 全局线程号.x`，每线程写 `y[gid]` 一个元素 |

## 4. API 参考

本模块的"API"是 4 个内核常量。宿主按下表语义填参后 dispatch，处理流程对四个变体一致。

### 4.1 k_detect_assemble_glsl

```cpp
inline const char* k_detect_assemble_glsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 源码语言 | GLSL 430，入口 `main`，`gl_GlobalInvocationID.x` 取线程号 |
| 缓冲声明 | `layout(std430, binding = N) buffer` |
| 常量传递 | `uniform int push_constant_1_0 .. push_constant_1_10` |
| 精度 | fp32，直接 `float` 读写 |
| 附加代码 | 含一个未使用的占位变量 `int block = (co + ro);`，对结果无影响 |

处理流程（与实现一致，四个变体相同）：

1. 参数守护：total/N/co/ro/ns/tps 任一不满足 [§3.2](#32-push_constants-槽位) 约束时直接 return，输出不写。
2. 越界守护：`gid >= total` 的线程 return。
3. 样本定位：`n = gid / tps`，`rem = gid % tps`。
4. 尺度定位：按 s = 0..ns-1 依次减去 `b = (co + ro) * sp[s]`，命中 `local < b` 时记 `scale = s` 退出；某尺度 `b <= 0` 判为几何不自洽，return。
5. 块定位：在命中尺度内按 `reg_first` 拆出 `is_reg` 与 `head_local`，见 [§5.2](#52-块序与索引映射)。
6. 源下标：`src = n * (ch * sps) + head_local`，其中 `ch` 取 reg 通道数或 cls 通道数。
7. 写输出：`y[gid] = load_head(scale, is_reg, src)`。

返回值：内核无返回值。所有失败分支都是提前 return，输出缓冲对应位置保持原值，宿主侧只有 dispatch 本身的失败会变成错误码（见 [../../compute/compute_context.md](../../compute/compute_context.md)）。

### 4.2 k_detect_assemble_hlsl

```cpp
inline const char* k_detect_assemble_hlsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 源码语言 | DX12 HLSL，入口 `main(uint3 DTid : SV_DispatchThreadID)` |
| 缓冲声明 | `RWStructuredBuffer<float> : register(uN)`，u0..u8 |
| 常量传递 | `cbuffer DetectAssembleParams : register(b0)` 内 11 个 int，命名与 GLSL 相同 |
| 精度 | fp32 |
| 语义 | 与 GLSL 版逐字一致；无占位变量 block |

处理流程、守护分支与 [§4.1](#41-k_detect_assemble_glsl) 相同。

### 4.3 k_detect_assemble_fp16_glsl

```cpp
inline const char* k_detect_assemble_fp16_glsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 缓冲元素 | `uint`，每字打包 2 个 half |
| 读路径 | `uh(w, idx)`：偶下标取 `unpackHalf2x16(w).x`（低半字），奇下标取 `unpackHalf2x16(w >> 16).x` |
| 写路径 | `val` 经 `packHalf2x16(vec2(val, 0.0))` 取低 16 位，按 `gid` 奇偶写对应半字 |
| 写回方式 | `atomicAnd` 清目标半字 + `atomicOr` 写入，保留同字另一半 |
| 索引逻辑 | 与 fp32 版逐 token 相同 |

处理流程的第 1 至 6 步与 [§4.1](#41-k_detect_assemble_glsl) 相同，第 7 步改为读取 packed half、打包后原子写回。

### 4.4 k_detect_assemble_fp16_hlsl

```cpp
inline const char* k_detect_assemble_fp16_hlsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 读路径 | `uh(w, idx)`：`f16tof32` 解半字，取法与 GLSL fp16 版相同 |
| 写路径 | `f32tof16(val) & 0xFFFF` 后按 `gid` 奇偶写半字 |
| 写回方式 | `InterlockedAnd` + `InterlockedOr` |
| 语义 | 与 `k_detect_assemble_fp16_glsl` 逐字一致 |

## 5. 行为详解

### 5.1 输出布局

输出是 1D flat logits，排列顺序为：

```text
样本 0 | 尺度 0 [块A 块B] | 尺度 1 [块A 块B] | ... | 样本 1 | ...
```

每个尺度占 `(co + ro) * sp[s]` 个元素，块A/块B 的顺序由 `reg_first` 决定。该布局与 CPU `forward_multi` 的组装循环逐元素同构，loss 直接消费，中间不做 NMS 或 DFL 解码。

### 5.2 块序与索引映射

以命中尺度的空间元素数 `sps` 为基准：

| reg_first | 前块 | 后块 | is_reg 判定 |
|---|---|---|---|
| 1 | reg（长度 `reg_span = ro * sps`） | cls（长度 `cls_span = co * sps`） | `local < reg_span` 时 is_reg=1，否则 head_local = local - reg_span |
| 0 | cls（长度 `cls_span`） | reg（长度 `reg_span`） | `local < cls_span` 时 is_reg=0，否则 is_reg=1，head_local = local - cls_span |

完整换算链：

| 步骤 | 计算 | 含义 |
|---|---|---|
| 1 | `n = gid / tps` | 样本号 |
| 2 | `rem = gid % tps` | 样本内偏移 |
| 3 | 逐尺度减 `b = (co + ro) * sp[s]` | 得到 scale 与块内偏移 local |
| 4 | 按上表拆块 | 得到 is_reg 与 head_local |
| 5 | `src = n * (ch * sps) + head_local`，`ch = is_reg ? ro : co` | 头缓冲内下标 |
| 6 | `y[gid] = load_head(scale, is_reg, src)` | 写输出 |

头缓冲是 NCHW 展平，单样本内 `ch * sps` 个元素连续，因此样本偏移是 `n * ch * sps`。

### 5.3 守护分支

| 失败点 | 条件 | 行为 |
|---|---|---|
| 参数守护 | `total<=0` 或 `N<=0` 或 `co<=0` 或 `ro<=0` 或 `ns<=0` 或 `ns>4` 或 `tps<=0` | 直接 return，输出不写 |
| 越界守护 | `gid >= total` | return，多余线程不写 |
| 几何不自洽 | 命中前某尺度 `b = (co+ro)*sp[s] <= 0` | return；宿主保证启用尺度 sp>0 |
| 尾部未命中 | 循环到 `s == ns-1` 仍未定位 | return；源码注释标注该分支不可达 |

> ⚠️ 守护分支只让线程安静退出，不写任何错误标记。若输出出现未写位置，优先核对 total_per_sample 与 Σ(co+ro)*sp 的自洽性和 num_scales 是否超过 4。

### 5.4 fp16 packed 语义

| 项 | 约定 |
|---|---|
| 字内排布 | 偶下标元素在低半字，奇下标元素在高半字，与 `pack_half2x16` 约定一致，见 [../../core/fp16.md](../../core/fp16.md) |
| 读 | 逻辑元素下标 idx 对应字下标 `idx >> 1`，再按 idx 奇偶取半字 |
| 写 | 同一字的偶、奇元素由两个线程写，各用原子 And/Or 改自己那半字，互不覆盖 |
| 下载收口 | 终端输出经 get_as_cpu 的转换收口展开成 fp32 再进 loss，见 [../../compute/compute_context.md](../../compute/compute_context.md) |

本内核是纯重排搬运，fp16 版不改变数值语义，只改变存储格式。

### 5.5 平台差异

| 项 | GLSL（fp32 / fp16） | HLSL（fp32 / fp16） |
|---|---|---|
| 版本与入口 | `#version 430`，`main` | `[numthreads(256,1,1)]`，`main` |
| 线程号 | `gl_GlobalInvocationID.x` | `SV_DispatchThreadID.x` |
| 缓冲声明 | `layout(std430, binding=N) buffer` | `RWStructuredBuffer : register(uN)` |
| 常量传递 | `uniform int push_constant_1_N` | `cbuffer DetectAssembleParams : register(b0)` |
| half 解包 | `unpackHalf2x16` | `f16tof32` |
| half 打包 | `packHalf2x16` | `f32tof16` |
| 原子写 | `atomicAnd` / `atomicOr` | `InterlockedAnd` / `InterlockedOr` |
| 占位变量 | fp32 版有未使用的 `int block = (co + ro);` | 无 |

## 6. 完整示例

宿主调用序列照 `src/AI/neural_network/operators/detect_head_operator.cpp` 的真实代码写。示例未在本环境编译，属源码推导。`rhi::compute_shader_config`、`descriptor_binding` 等宿主类型定义在 compute/rhi 层。

```cpp
#include "AI/neural_network/gpu/shaders/detect_assemble_shader.h"
#include "AI/neural_network/gpu/shaders/fp16_select.h"

// ① 选变体：DX12 走 HLSL，dtype 决定 fp32/fp16；缓存键只认 name，fp16 变体再加后缀
namespace sh = AI::neural_network::gpu::shaders;
const auto pick = sh::pick_shader(
    sh::k_detect_assemble_glsl,
    sh::k_detect_assemble_fp16_glsl,
    sh::k_detect_assemble_hlsl,
    sh::k_detect_assemble_fp16_hlsl,
    is_dx12 ? "detect_assemble_hlsl" : "detect_assemble_gl",
    is_dx12, input_dtype);

// ② 填配置：11 个 int push_constants，顺序按 [§3.2] 的槽位表
rhi::compute_shader_config cfg;
cfg.shader_source = pick.source;
cfg.name = pick.name;
cfg.entry_point = "main";
cfg.local_size_x = 256;
cfg.push_constants = {
    total_out,          // [0]
    batch,              // [1]
    cls_out,            // [2]
    reg_out,            // [3]
    reg_first ? 1u : 0u,  // [4]
    n_scales,           // [5]
    total_per_sample,   // [6]
    sp[0], sp[1], sp[2], sp[3]  // [7..10]，未启用槽位为 0
};

// ③ 建描述符集：9 个 storage_buffer 槽位
std::vector<rhi::descriptor_binding> bindings;
for (int i = 0; i < 9; ++i) {
    bindings.push_back({static_cast<uint32_t>(i),
                        rhi::descriptor_type::storage_buffer, 1, 0});
}
disp->set_shader(cfg);
disp->create_and_bind_descriptor_set(bindings);

// ④ 绑缓冲：u0..u7 = cls0,reg0,cls1,reg1,...；未用槽位绑输出避免 validation error
for (int slot = 0; slot < 8; ++slot) {
    const size_t scale = static_cast<size_t>(slot) / 2;
    const bool is_reg = (slot % 2) == 1;
    // 尺度未启用或无 GPU 缓冲时绑 out.buffer()
    disp->bind_buffer(static_cast<uint32_t>(slot), /* cls/reg 或 &out.buffer() */,
                      rhi::descriptor_type::storage_buffer);
}
disp->bind_buffer(8, &out.buffer(), rhi::descriptor_type::storage_buffer);

// ⑤ 一维 dispatch，每输出元素一线程
disp->dispatch_global(total_out, 1, 1);
```

预期输出：无控制台输出。输出缓冲 `out` 中得到长度 total_out 的 1D flat logits，布局见 [§5.1](#51-输出布局)。

## 7. 常见问题

**Q：尺度数少于 4 时，多出来的绑定槽位怎么办？**

绑到输出缓冲即可。内核按 `num_scales` 访问头缓冲，不会读未启用槽位，绑输出只为通过 DX12/GL 的描述符 validation。正确写法见 [§6](#6-完整示例) 第 ④ 步。

**Q：`sp` 槽位填错会报错吗？**

不会报错。`b = (co+ro)*sp[s] <= 0` 时线程直接 return，输出对应位置不写，表现为输出残缺或未初始化值。启用的尺度必须填真实的 H*W，未启用槽位填 0。

**Q：fp16 变体为什么要用原子操作写回？**

偶下标和奇下标元素共享一个 `uint` 字。普通写会覆盖整字、丢掉邻居元素，所以按半字做"清目标位 + 或入新值"的原子组合。这也是 fp16 变体与 fp32 变体唯一的行为差异。

**Q：内核输出经过 NMS 或 DFL 解码吗？**

没有。输出就是与 CPU `forward_multi` 同布局的 raw logits，解码在后处理链路做。loss 训练时同样直接吃这个布局。

## T14：阶段 C 融合加的 packed half 变体

`k_detect_bwd_add_fused_fp16_hlsl` 与 fp32 版同一映射/push_constants（u0..u7 = cls0,reg0,...,cls3,reg3，
输出就地写回 cls 槽），只把缓冲改为 packed half 的半字原子读写。cls += reg 在 float 域求和后
舍入 half：两个 half 操作数之和可精确表示于 float，再舍入 half 与路线 A「float 相加写 half」
逐位一致。name 不含 `_fp16_native`。**本变体是 fp16 存储 + fp32 加法**，不是 native half 计算
（文档不再称其为 native half；命名与实现一致）。`detect_head_operator` 在 `DX12 && fp16` 时选本变体，
仍受 `MYLIB_DH_BWD_ADD_FUSED` 门控（T9 结论未变：缺省 **0**，需显式 `=1` 才启用；fp16 变体
不改变缺省）。回退：开关关 ⇒ 逐尺度 `add_gpu` 新分配路径（元素加走 fp16 路线 A 变体）。
