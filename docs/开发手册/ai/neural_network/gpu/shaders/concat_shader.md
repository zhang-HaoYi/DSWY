# concat_shader 开发手册

> 模块文件：include/AI/neural_network/gpu/shaders/concat_shader.h（header-only，内核以 `inline const char*` 字符串常量内联在头文件中，无对应 .cpp）
> 职责：提供 Concat 算子的 GPU 前向着色器，沿指定维度拼接最多 8 个输入张量，每线程写一个输出元素。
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

本模块提供 4 个前向内核常量（GLSL/HLSL × fp32/fp16），没有反向内核。宿主侧的形状解析、输入收集、常量打包与 dispatch 由 `src/AI/neural_network/operators/concat_operator.cpp` 完成。

| 边界对象 | 本模块负责 | 对方负责 |
|---|---|---|
| `concat_operator.cpp` | 定义 [p][c][s] 布局的取址公式与绑定语义 | 唯一打包点：算 total_dim、填 12 个常量槽位、绑 9 个缓冲 |
| CPU 版 concat | 保持 [p][c][s] 布局逐字对齐 | 参考实现；输入超过 8 个或混合 dtype 时的回退路径 |
| fp16 存储层 | 读端解包、写端原子打包 | dtype 选择与下载收口 |

设计要点：

1. 输出线性下标还原为三段 [p][c][s]，p 是 concat 维之前的前缀部分，c 是 concat 维上的位置，s 是后缀部分。c 跨输入连续，由累计大小定位所属输入。
2. total_dim 由宿主在唯一打包点算好放进槽位 [2]，核内不再逐线程求和。槽位 [2] 的历史前身是 prefix 死槽位，核内从未读取。
3. 每个线程恰好写一次输出。匹配循环尾部刻意不写兜底值，理由见 [§5.4](#54-不可达分支与兜底写)。
4. 最多 8 个输入，未用的输入槽位绑到输出缓冲，只为通过后端 validation。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/gpu/shaders/concat_shader.h"
```

头文件内部引入树：

```text
concat_shader.h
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

| 常量 | 后端 | 精度 | 缓冲元素类型 |
|---|---|---|---|
| `k_concat_forward_glsl` | OpenGL（GLSL 430） | fp32 | `float` |
| `k_concat_forward_hlsl` | DX12（HLSL） | fp32 | `float` |
| `k_concat_forward_fp16_glsl` | OpenGL（GLSL 430） | fp16 packed | `uint`（每字 2 个 half） |
| `k_concat_forward_fp16_hlsl` | DX12（HLSL） | fp16 packed | `uint` |

### 3.2 push_constants 槽位

12 个 int 槽位，GLSL 侧 `uniform int push_constant_1_N`，HLSL 侧 `cbuffer ConcatParams : register(b0)`，同名同序。

| 槽位 | 名称 | 含义 | 取值约束 |
|---|---|---|---|
| [0] | total_elems | 输出总长 = prefix * total_dim * suffix | < 2^31 |
| [1] | num_inputs | 输入个数 | 1..8 |
| [2] | total_dim | Σ dim_sizes，宿主在唯一打包点算好 | > 0 且 < 2^31 |
| [3] | suffix | concat 维之后所有维的乘积 | > 0 且 < 2^31 |
| [4..11] | dim_sizes[0..7] | 各输入在 concat 维上的大小 | 启用槽位 > 0，未用槽位 0，均 < 2^31 |

> ⚠️ uniform 命名与类型是全库约束（`push_constant_1_N`、全 int）。宿主以 uint32_t 打包、核内按 int 读取，任何槽位 ≥ 2^31 会被解析成负数，后果见 [§5.3](#53-int-槽位的-231-约束)。

### 3.3 缓冲绑定

| 槽位 | 内容 |
|---|---|
| 0..7 | 输入缓冲，输入 i 在槽位 i；未用槽位绑到输出缓冲 |
| 8 | 输出缓冲 |

全部按 `storage_buffer` 绑定。四个变体的绑定布局相同。

### 3.4 线程模型

| 项 | 取值 |
|---|---|
| 工作组大小 | 256（GLSL `local_size_x = 256`，HLSL `[numthreads(256, 1, 1)]`） |
| dispatch 长度 | `total_elems`，一维 |
| 线程到元素 | `gid` 一个线程写 `out[gid]` 一次 |

## 4. API 参考

### 4.1 k_concat_forward_glsl

```cpp
inline const char* k_concat_forward_glsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 入口 | `main`，`gl_GlobalInvocationID.x` |
| 输入 | 最多 8 个张量，各输入在 concat 维大小为 ds_i |
| 输出 | 拼接结果，长度 total_elems |
| 布局 | [p][c][s]，与 CPU 版 `concat_operator.cpp` 逐字对齐 |

处理流程（与实现一致）：

1. 越界守护：`gid >= total_elems` 的线程 return。
2. 参数守护：`num_inputs<=0` 或 `>8` 或 `suffix<=0` 或 `total_dim<=0` 时 return。
3. 把 8 个 dim_sizes 槽位装入局部数组 `ds`。
4. 布局还原：`p = gid / (total_dim*suffix)`、`c = (gid / suffix) % total_dim`、`s = gid % suffix`。
5. 输入定位：按 i = 0..num_inputs-1 累计 `cum`，命中 `c < cum + ds[i]` 的输入 i。
6. 源下标：`src = (p * ds_i + (c - cum_i)) * suffix + s`。
7. 写输出 `out[gid] = in_i[src]` 后 return。

### 4.2 k_concat_forward_hlsl

```cpp
inline const char* k_concat_forward_hlsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 入口 | `main(uint3 DTid : SV_DispatchThreadID)` |
| 缓冲 | `RWStructuredBuffer<float> : register(uN)`，u0..u8 |
| 常量 | `cbuffer ConcatParams : register(b0)`，12 个 int |
| 语义 | 与 GLSL 版逐字一致，取数经 `load_input(i, src)` 分派 |

处理流程与 [§4.1](#41-k_concat_forward_glsl) 相同。

### 4.3 k_concat_forward_fp16_glsl

```cpp
inline const char* k_concat_forward_fp16_glsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 读 | 8 个 `loadN(i)` 各自从 packed half 解出 float |
| 写 | `packHalf2x16` 后按 gid 奇偶原子写半字 |
| 布局逻辑 | 与 fp32 版逐 token 相同，纯搬运 |

### 4.4 k_concat_forward_fp16_hlsl

```cpp
inline const char* k_concat_forward_fp16_hlsl = R"( ... )";
```

| 项 | 说明 |
|---|---|
| 读 | `unpack1(w, idx)` 用 `f16tof32` 解半字 |
| 写 | `f32tof16` 后 `InterlockedAnd` / `InterlockedOr` |
| 语义 | 与 `k_concat_forward_fp16_glsl` 逐字一致 |

## 5. 行为详解

### 5.1 [p][c][s] 布局

设 concat 维之前的维度乘积为 prefix，concat 维之后为 suffix，各输入在 concat 维的大小为 ds_i，total_dim = Σ ds_i。

| 符号 | 计算 | 含义 |
|---|---|---|
| p | `gid / (total_dim * suffix)` | 前缀坐标，取值 0..prefix-1 |
| c | `(gid / suffix) % total_dim` | concat 维坐标，跨输入连续 |
| s | `gid % suffix` | 后缀坐标 |
| 输入 i | 第一个满足 `c < Σ_{j<=i} ds_j` 的 i | c 落入的输入 |
| src | `(p * ds_i + (c - cum_i)) * suffix + s` | 输入 i 内的线性下标 |

输入 i 的布局是 [p][c_i][s]，单个输入内 c_i 的范围是 0..ds_i-1，因此 p 与 c_i 组成 `(p * ds_i + (c - cum_i))` 这一行号。

> ⚠️ 早期版本按"每个输入占一段连续 gid（[i][p][c_i][s]）"枚举并用 `src = row * prefix + col` 取源，prefix 为 1 时不明显，prefix 大于 1 时写侧与读侧同时错位且不报错。现行实现的写侧枚举与读侧定位由同一条不变式约束，布局公式改动必须同步核对 CPU 版。

### 5.2 守护分支

| 失败点 | 条件 | 行为 |
|---|---|---|
| 越界守护 | `gid >= total_elems` | return |
| 输入个数非法 | `num_inputs <= 0` 或 `> 8` | 全线程 return |
| 几何非法 | `suffix <= 0` 或 `total_dim <= 0` | 全线程 return |

宿主侧另有两道回退：输入超过 8 个走 CPU；输入 dtype 不一致走 CPU（`concat forward_multi_device` 的 `cpu_fallback()`），错误消息示例见 [§6](#6-完整示例)。

### 5.3 int 槽位的 2^31 约束

total_elems、total_dim、suffix、dim_sizes 一律按 int 解析。某槽位达到 2^31 时解析为负数，守护分支判真，全线程提前 return，输出保留垃圾而算子仍返回 success，属于静默错值。源码注释给出的现状是：SSBO 上限与 16M 元素预算实际挡住了这种规模，因此不改成 uint（uniform 类型变更会牵动两个后端的 push constant 绑定路径）。

| 防线 | 作用 |
|---|---|
| 每元素预算 | 单缓冲元素数上限（见 [../../compute/compute_context.md](../../compute/compute_context.md) 的 max_tile_elements） |
| SSBO 上限 | 后端缓冲尺寸限制 |
| 宿主唯一打包点 | `concat_operator.cpp` 统一计算 total_dim，核内不重复求和 |

### 5.4 不可达分支与兜底写

匹配循环结束后没有写操作。宿主保证 `total_dim == Σ dim_sizes` 且 `num_inputs <= 8`，c 的范围与累计区间 [0, total_dim) 相同，因此每个线程恰好命中一次。源码刻意不追加 `out[gid] = 0.0` 兜底：打包若被改坏，写 0 会把打包错误伪装成一个看起来合法的全 0 输出。

### 5.5 fp16 语义

| 项 | 约定 |
|---|---|
| 字内排布 | 偶下标元素在低半字，奇下标在高半字，见 [../../core/fp16.md](../../core/fp16.md) |
| 数值 | 纯搬运，读端解包成 float 再原样打包，无运算 |
| 写回 | 相邻线程共享一个 `uint` 字，按半字原子 And/Or |
| 回归要求 | fp16 ON 轨必须复跑 `test_gpu_concat_layout` 的 14 个用例（前缀布局有静默错值史） |

## 6. 完整示例

宿主调用序列照 `src/AI/neural_network/operators/concat_operator.cpp` 的真实代码写。示例未在本环境编译，属源码推导。

```cpp
#include "AI/neural_network/gpu/shaders/concat_shader.h"
#include "AI/neural_network/gpu/shaders/fp16_select.h"

namespace sh = AI::neural_network::gpu::shaders;

// ① 唯一打包点：算 total_dim 与 total_elems
uint32_t total_dim = 0;
for (auto ds : dim_sizes) total_dim += ds;
uint32_t total_elems = static_cast<uint32_t>(prefix) * total_dim
                     * static_cast<uint32_t>(suffix);

// ② 选变体：DX12 走 HLSL，dtype 决定 fp32/fp16
const auto pick = sh::pick_shader(
    sh::k_concat_forward_glsl,
    sh::k_concat_forward_fp16_glsl,
    sh::k_concat_forward_hlsl,
    sh::k_concat_forward_fp16_hlsl,
    is_dx12 ? "concat_forward_hlsl" : "concat_forward_gl",
    is_dx12, dt0);

// ③ 填配置：12 个 int push_constants，[2] 放 total_dim
rhi::compute_shader_config cfg;
cfg.shader_source = pick.source;
cfg.name = pick.name;
cfg.entry_point = "main";
cfg.local_size_x = 256;
cfg.push_constants = {
    total_elems,                       // [0]
    static_cast<uint32_t>(inputs.size()),  // [1]
    total_dim,                         // [2]
    static_cast<uint32_t>(suffix),     // [3]
    dim_sizes[0],                      // [4]
    dim_sizes.size() > 1 ? dim_sizes[1] : 0,  // [5]
    dim_sizes.size() > 2 ? dim_sizes[2] : 0,  // [6]
    dim_sizes.size() > 3 ? dim_sizes[3] : 0,  // [7]
    dim_sizes.size() > 4 ? dim_sizes[4] : 0,  // [8]
    dim_sizes.size() > 5 ? dim_sizes[5] : 0,  // [9]
    dim_sizes.size() > 6 ? dim_sizes[6] : 0,  // [10]
    dim_sizes.size() > 7 ? dim_sizes[7] : 0   // [11]
};

// ④ 描述符集：0-7=输入，8=输出
std::vector<rhi::descriptor_binding> bindings;
for (int i = 0; i < 8; ++i)
    bindings.push_back({static_cast<uint32_t>(i),
                        rhi::descriptor_type::storage_buffer, 1, 0});
bindings.push_back({8, rhi::descriptor_type::storage_buffer, 1, 0});
disp->set_shader(cfg);
disp->create_and_bind_descriptor_set(bindings);

// ⑤ 绑缓冲：未用输入槽位绑输出缓冲
for (int i = 0; i < 8; ++i) {
    if (i < static_cast<int>(inputs.size()))
        disp->bind_buffer(i, &inputs[i].buffer(), rhi::descriptor_type::storage_buffer);
    else
        disp->bind_buffer(i, &gpu_out.buffer(), rhi::descriptor_type::storage_buffer);
}
disp->bind_buffer(8, &gpu_out.buffer(), rhi::descriptor_type::storage_buffer);

// ⑥ dispatch
auto dr = disp->dispatch_global(total_elems, 1, 1);
```

宿主侧失败包装（`concat_operator.cpp`）："concat forward_multi_device: 设置着色器失败"、"concat forward_multi_device: 创建描述符集失败"、"concat forward_multi_device: dispatch 失败: " 加后端消息，均为 `internal_error`。输入无数据、形状信息不足报 `invalid_argument`。

预期输出：无控制台输出。输出缓冲得到按 [p][c][s] 布局拼接的结果。

## 7. 常见问题

**Q：槽位 [2] 传 prefix 行不行？**

不行。核内读 [2] 作为 total_dim 使用。该槽位历史上是 prefix 死槽位，改成 total_dim 后核内不再逐线程求和，宿主必须在唯一打包点算好 Σ dim_sizes 写进去。

**Q：超过 8 个输入会发生什么？**

内核常量只支持 8 个输入槽位。宿主 `concat_operator.cpp` 在收集输入时对超限情况走 CPU 回退，不会 dispatch 本内核。

**Q：输出里出现没写的元素是为什么？**

先查三件事：dim_sizes 是否与真实输入的 concat 维大小一致、total_dim 是否等于 Σ dim_sizes、槽位数值是否小于 2^31。匹配循环找不到归属输入时线程不写也不报错，见 [§5.4](#54-不可达分支与兜底写)。

**Q：fp16 变体需要额外的布局参数吗？**

不需要。fp16 版的布局逻辑与 fp32 版逐 token 相同，只有读写函数不同。若 fp16 结果与 fp32 不一致，优先怀疑打包槽位而不是内核变体。
